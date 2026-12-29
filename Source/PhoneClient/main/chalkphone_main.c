/*
 * ChalkPhone firmware.
 *
 * F1: Wi-Fi + SIP registration. F2: incoming calls with G.722 / G.711 audio.
 * Redial: a long press when idle calls back the last party (incoming or outgoing).
 *
 * Phone button (or the board's BOOT button), and the keypad's * and # (holding * is the long press too):
 *   ringing             press: answer
 *   in a call / calling press: hang up
 *   idle, digits typed  press: dial them (one digit is a speed dial; the server decides what they mean)
 *   idle                hold the phone button or * 1 s: call back a missed call (light blinking), else
 *                       redial the last party (busy tone if nobody yet)
 *   After any of these, presses are ignored for 0.75 s (no accidental answer-then-hang-up).
 * Keypad digits, when idle: typed into the number (each plays its tone; forgotten after 30 s).
 * + / -: earpiece volume. While ringing, they also set the ring to that volume until the ringing stops.
 *
 * LED:
 *   dim red         no Wi-Fi
 *   amber           Wi-Fi up, registering
 *   green           registered with the server
 *   green, short gaps registered, with a missed call (1.8 s on, 0.2 s off); the long press calls back
 *   magenta         server refused the registration (check the SIP account)
 *   white, blinking no settings: waiting for setup over USB serial (setup.h)
 *   flashing blue   incoming call (the ring also plays in the earpiece)
 *   flashing cyan   calling out
 *   blue            in a call
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "audio.h"
#include "buttons.h"
#include "keypad.h"
#include "led.h"
#include "setup.h"
#include "identity.h"
#include "esp_netif_sntp.h"
#include "spike.h"
#include "sip.h"
#include "usb_audio.h"
#include "wifi.h"

static const char *TAG = "chalkphone";

#if CHALKPHONE_HAVE_SECRETS     // set by main/CMakeLists.txt when secrets.h exists
#include "secrets.h"            // test handsets: settings compiled in, used until a phone is set up
#define HAVE_SECRETS 1
#endif

#define VOLUME_START    80
#define VOLUME_STEP     5
#define NVS_NAMESPACE   "kidphone"   // pinned (ADR-010): existing phones keep their redial number under this name
#define NVS_REDIAL      "redial"
#define MAX_DIGITS      15
#define DIGITS_FORGET_MS 30000          // typed digits are dropped this long after the last key (kids type slowly)
#define ACTION_GUARD_MS 750             // after answer / hang up / dial, ignore the next press for this long
#define WIFI_TX_DBM_MIN 2               // the range Kconfig allows for CONFIG_CHALKPHONE_WIFI_TX_DBM
#define WIFI_TX_DBM_MAX 20
#define DEAD_CALL_MS    30000           // a call with no audio from the far end for this long has died
#define MISSED_DIAL     "missed"        // the server maps it to the most recent missed caller (like "hotline")
#define MISSED_TICK_MS  200             // missed-call light: 9 ticks on, 1 off

static volatile sip_state_t s_sip = SIP_OFFLINE;
static volatile call_state_t s_call = CALL_IDLE;
static call_state_t s_call_at_press = CALL_IDLE;    // state when the phone button went down
static int s_volume = VOLUME_START;
static TimerHandle_t s_flash;
static led_color_t s_flash_color;
static char s_redial[32];                           // last party's extension (persisted in NVS)
static char s_digits[MAX_DIGITS + 1];               // number being typed on the keypad
static int64_t s_digit_at_ms;
static bool s_press_dialled;                        // this phone-button press dialled the typed digits
static bool s_early_media;                          // the server played its own tones for this outgoing call
static bool s_hung_up_here;                         // the kid ended the active call: no call-ended tone
static TimerHandle_t s_dead_check;                  // in a call: once a second, has the far end gone quiet?
static int64_t s_action_at_ms = -ACTION_GUARD_MS;   // when the last answer / hang up / dial happened
static bool s_needs_setup;                          // no settings: no Wi-Fi or SIP, so no calls
static phone_settings_t s_settings;                 // Wi-Fi and SIP keep pointers into it
static SemaphoreHandle_t s_ui;                      // the buttons and keypad tasks both act on the state above
static volatile bool s_missed;                      // a missed call to show and call back (RAM only: the server resends it)
static SemaphoreHandle_t s_led;                     // the status light's steady states vs the missed-call blink

static bool flashing(call_state_t st)
{
    return st == CALL_RINGING || st == CALL_CALLING || st == CALL_RINGBACK;
}

// Verifies: DS-PHN-004 (call-controls) [FR-PHN-015] (LED colour per state)
static void show_status(void)
{
    xSemaphoreTake(s_led, portMAX_DELAY);
    if (s_call == CALL_ACTIVE) {
        led_set(LED_IN_CALL);
    } else if (flashing(s_call)) {
        // the flash timer owns the LED
    } else {
        switch (s_sip) {
        case SIP_OFFLINE:     led_set(LED_NO_WIFI); break;
        case SIP_REGISTERING: led_set(LED_REGISTERING); break;
        case SIP_REGISTERED:  led_set(LED_REGISTERED); break;
        case SIP_FAILED:      led_set(LED_SIP_FAILED); break;
        }
    }
    xSemaphoreGive(s_led);
}

/* A missed call: where the light would be steady green, it's green with a short dark gap. Runs all the time and
 * re-asserts green each tick, so a race with show_status heals within a tick. */
// Verifies: DS-PHN-004 (call-controls) [FR-PHN-028] (missed call: green, 1.8 s on, 0.2 s off)
static void missed_led_cb(TimerHandle_t t)
{
    static int tick;
    if (xSemaphoreTake(s_led, 0) != pdTRUE) {
        return;
    }
    if (s_call == CALL_IDLE && s_sip == SIP_REGISTERED) {
        tick = (tick + 1) % 10;
        led_set(s_missed && tick == 9 ? LED_OFF : LED_REGISTERED);
    }
    xSemaphoreGive(s_led);
}

// Verifies: DS-PHN-004 (call-controls) [FR-CAL-026] (the server sets and clears the missed-call flag)
static void on_missed(bool waiting)
{
    s_missed = waiting;
    show_status();
}

static void flash_cb(TimerHandle_t t)
{
    static bool on;
    if (!flashing(s_call)) {
        return;     // a tick that raced the timer being stopped
    }
    on = !on;
    led_set(on ? s_flash_color : LED_OFF);
}

// Verifies: DS-PHN-004 (call-controls) [FR-CAL-011] (redial target kept in NVS)
static void save_redial(const char *ext)
{
    if (!ext || !ext[0] || strcmp(ext, s_redial) == 0) {
        return;
    }
    strlcpy(s_redial, ext, sizeof(s_redial));
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_REDIAL, s_redial);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_redial(void)
{
    nvs_handle_t h;
    size_t n = sizeof(s_redial);
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, NVS_REDIAL, s_redial, &n) != ESP_OK) {
            s_redial[0] = '\0';
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Redial: %s", s_redial[0] ? s_redial : "(nobody yet)");
}

/* The call's media, from SIP's terms to the audio task's. */
static void call_audio(const sip_media_t *sm)
{
    audio_media_t m = { .port = sm->port, .pt = sm->pt, .srtp = sm->srtp };
    strlcpy(m.ip, sm->ip, sizeof(m.ip));
    memcpy(m.tx_key, sm->tx_key, sizeof(m.tx_key));
    memcpy(m.rx_key, sm->rx_key, sizeof(m.rx_key));
    audio_call(&m);
    memset(&m, 0, sizeof(m));
}

static void on_wifi(bool up, const char *ip)
{
    spike_network(up);
    static bool ntp_started;
    if (up && s_settings.sip_tls && !ntp_started) {
        ntp_started = esp_netif_sntp_start() == ESP_OK;     // SIP waits for the time before it connects
    }
    if (up) {
        sip_network_up(ip);
    } else {
        sip_network_down();
    }
}

static bool in_call(void)
{
    return s_call == CALL_ACTIVE;
}

static void on_sip(sip_state_t st)
{
    s_sip = st;
    show_status();
}

// Verifies: DS-PHN-004 (call-controls) [FR-CAL-014, FR-CAL-023] (busy tone when an outgoing call fails; call-ended pips)
static void on_call(const sip_call_info_t *c)
{
    const call_state_t was = s_call;
    if (s_call == CALL_RINGING && c->state != CALL_RINGING) {
        usb_audio_set_volume(s_volume);     // back from the ring's full volume
    }
    s_call = c->state;
    switch (c->state) {
    case CALL_RINGING:
        ESP_LOGI(TAG, "Ringing: %s. Press the phone button to answer.", c->name);
        save_redial(c->ext);
        usb_audio_set_volume(100);          // there's no ringer: the earpiece rings, building up to as loud as it goes
        audio_ring();
        s_flash_color = LED_IN_CALL;
        xTimerStart(s_flash, 0);
        break;
    case CALL_CALLING:
        if (strcmp(c->ext, MISSED_DIAL) != 0) {
            save_redial(c->ext);            // "missed" itself never: its real number comes with the answer
        }
        s_early_media = false;
        audio_idle();
        s_flash_color = LED_CALLING;
        xTimerStart(s_flash, 0);
        break;
    case CALL_RINGBACK:
        if (strcmp(c->ext, MISSED_DIAL) == 0 && c->asserted[0]) {
            save_redial(c->asserted);       // the 18x's P-Asserted-Identity; the 200's replaces it
        }
        if (c->media) {
            // Early media: the network plays its own tones.
            s_early_media = true;
            call_audio(c->media);
        } else {
            audio_ringback();
        }
        break;
    case CALL_ACTIVE: {
        // Verifies: DS-PHN-004 (call-controls) [FR-CAL-027] (calling back "missed" redials the real number)
        if (strcmp(c->ext, MISSED_DIAL) == 0 && c->asserted[0]) {
            save_redial(c->asserted);
        }
        s_missed = false;                   // any answered call clears the phone's own flag
        xTimerStop(s_flash, 0);
        if (was != CALL_ACTIVE) {
            s_hung_up_here = false;
        }
        xTimerStart(s_dead_check, 0);
        call_audio(c->media);
        break;
    }
    case CALL_IDLE:
        xTimerStop(s_flash, 0);
        xTimerStop(s_dead_check, 0);
        if (c->missed) {
            s_missed = true;                // at once, without waiting for the server's notification
        }
        if (was == CALL_ACTIVE && !s_hung_up_here) {
            // The other side hung up, the network went, or the call died: tell the kid, who has no hook switch.
            ESP_LOGI(TAG, "Call with %s ended by the other side", c->ext);
            audio_ended();
        } else if (c->status >= 300 && c->status != 487 && !s_early_media) {
            ESP_LOGI(TAG, "Call to %s didn't connect (%d)", c->ext, c->status);
            audio_busy();
        } else if (c->status >= 300 && c->status != 487) {
            // The server already played its tone (busy, rejection or the emergency tone) as early media.
            ESP_LOGI(TAG, "Call to %s didn't connect (%d); the server's tone has played", c->ext, c->status);
            audio_idle();
        } else {
            audio_idle();
        }
        break;
    }
    show_status();
}

/*
 * Once a second during a call: no RTP from the far end for DEAD_CALL_MS means it lost power or its
 * network, and no BYE will ever come. Hang up (the BYE also frees the server's side); s_hung_up_here
 * stays false, so on_call plays the call-ended tone as for any other end the kid didn't choose.
 */
// Verifies: DS-PHN-004 (call-controls) [FR-CAL-024] (dead call ends after 30 s without audio)
static void dead_check_cb(TimerHandle_t t)
{
    uint32_t quiet = audio_rx_quiet_ms();
    if (s_call == CALL_ACTIVE && quiet >= DEAD_CALL_MS) {
        ESP_LOGW(TAG, "No audio from the other side for %lu s: ending the call", (unsigned long)(quiet / 1000));
        xTimerStop(t, 0);
        sip_hangup();
    }
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/*
 * The phone button's short press; * and # on the keypad do the same. A press within ACTION_GUARD_MS
 * of the last answer / hang up / dial is ignored, so a double tap (or a bounce) can't answer and then
 * hang up straight away, or hang up and redial.
 */
// Verifies: DS-PHN-004 (call-controls) [FR-PHN-004, FR-PHN-023] (answer / hang up / dial typed digits; 0.75 s guard)
static void phone_action(void)
{
    if (s_needs_setup) {
        return;                                 // SIP isn't running
    }
    if (now_ms() - s_action_at_ms < ACTION_GUARD_MS) {
        ESP_LOGI(TAG, "Press ignored: too soon after the last one");
        return;
    }
    if (s_digits[0] && now_ms() - s_digit_at_ms > DIGITS_FORGET_MS) {
        s_digits[0] = '\0';
    }
    if (s_call == CALL_RINGING) {
        sip_answer();
    } else if (s_call != CALL_IDLE) {
        s_hung_up_here = true;
        sip_hangup();
    } else if (s_digits[0]) {
        ESP_LOGI(TAG, "Dial %s", s_digits);
        sip_dial(s_digits);
        s_press_dialled = true;
    } else {
        return;                                 // nothing happened: no guard
    }
    s_action_at_ms = now_ms();
    s_digits[0] = '\0';
}

/* A press of the phone button, * or #: what the long press, if one follows, checks. */
static void phone_press(void)
{
    s_call_at_press = s_call;
    s_press_dialled = false;
    phone_action();
}

/* The phone button or * held 1 s: call back a missed call, else redial. Caller holds s_ui. */
// Verifies: DS-PHN-004 (call-controls) [FR-CAL-010, FR-CAL-012] (long-press redial, busy if none)
static void long_press(void)
{
    do {
        if (s_needs_setup) {
            break;
        }
        // Only a press that started while idle and didn't dial typed digits: holding the button to
        // hang up, or past a quick failed call, mustn't redial.
        if (s_call_at_press != CALL_IDLE || s_call != CALL_IDLE || s_press_dialled) {
            break;
        }
        // Verifies: DS-PHN-004 (call-controls) [FR-CAL-027] (with a missed call, the long press calls it back)
        if (s_missed) {
            ESP_LOGI(TAG, "Calling back the missed call");
            s_missed = false;
            sip_dial(MISSED_DIAL);
            s_action_at_ms = now_ms();
        } else if (s_redial[0]) {
            ESP_LOGI(TAG, "Redial %s", s_redial);
            sip_dial(s_redial);
            s_action_at_ms = now_ms();
        } else {
            ESP_LOGI(TAG, "Redial: nobody to call back yet");
            audio_busy();
        }
        break;
    } while (0);
}

// Verifies: DS-PHN-004 (call-controls) [FR-PHN-005, FR-PHN-008, FR-PHN-009, FR-PHN-010] (* and #, typed number, 30 s forget, ignored in calls)
static void on_key(char key)
{
    xSemaphoreTake(s_ui, portMAX_DELAY);
    if (key == KEYPAD_LONG_STAR) {
        long_press();                       // holding * works as holding the phone button
    } else if (key == '*' || key == '#') {
        if (s_call == CALL_IDLE) {
            audio_key_tone(key);
        }
        phone_press();
    } else if (s_call == CALL_IDLE) {
        // Digits do nothing during a call (no DTMF yet) or while ringing.
        int n = strlen(s_digits);
        if (n && now_ms() - s_digit_at_ms > DIGITS_FORGET_MS) {
            n = 0;
        }
        if (n < MAX_DIGITS) {
            s_digits[n++] = key;
            s_digits[n] = '\0';
        }
        s_digit_at_ms = now_ms();
        audio_key_tone(key);
        ESP_LOGI(TAG, "Number: %s", s_digits);
    }
    xSemaphoreGive(s_ui);
}

// Verifies: DS-PHN-004 (call-controls) [FR-PHN-006] (volume steps)
static void on_button(button_t b)
{
    static const char *names[] = { "phone", "+", "-", "phone (long)" };
    ESP_LOGI(TAG, "Button %s (call state %d)", names[b], s_call);
    xSemaphoreTake(s_ui, portMAX_DELAY);
    switch (b) {
    case BTN_PHONE:
        phone_press();
        break;
    case BTN_PHONE_LONG:
        long_press();
        break;
    case BTN_VOL_UP:
    case BTN_VOL_DOWN:
        s_volume += b == BTN_VOL_UP ? VOLUME_STEP : -VOLUME_STEP;
        s_volume = s_volume < 0 ? 0 : (s_volume > 100 ? 100 : s_volume);
        usb_audio_set_volume(s_volume);
        ESP_LOGI(TAG, "Earpiece volume %d%%", s_volume);
        break;
    }
    xSemaphoreGive(s_ui);
}

#if CONFIG_CHALKPHONE_BENCH_COMMANDS
/*
 * Bench commands on the serial console (menuconfig -> ChalkPhone -> Spikes): CALL <number>, ANSWER,
 * HANGUP, STATE. They take the same paths as the buttons, so tones, the LED, redial and "the kid hung
 * up: no call-ended tone" behave as on a real press. Tools/bench_calls.py drives two phones with them.
 */
static const char *bench(const char *cmd, const char *arg)
{
    static const char *calls[] = { "IDLE", "RINGING", "CALLING", "RINGBACK", "ACTIVE" };
    static char out[96];
    const char *r = NULL;
    xSemaphoreTake(s_ui, portMAX_DELAY);
    if (strcasecmp(cmd, "CALL") == 0) {
        if (s_needs_setup || s_call != CALL_IDLE || !arg[0]) {
            r = "ERR not idle, or no number";
        } else {
            ESP_LOGI(TAG, "Bench: dial %s", arg);
            sip_dial(arg);
            s_action_at_ms = now_ms();
            r = "OK";
        }
    } else if (strcasecmp(cmd, "ANSWER") == 0) {
        if (s_call == CALL_RINGING) {
            ESP_LOGI(TAG, "Bench: answer");
            sip_answer();
            s_action_at_ms = now_ms();
            r = "OK";
        } else {
            r = "ERR not ringing";
        }
    } else if (strcasecmp(cmd, "HANGUP") == 0) {
        if (s_call != CALL_IDLE) {
            ESP_LOGI(TAG, "Bench: hang up");
            s_hung_up_here = true;
            sip_hangup();
            s_action_at_ms = now_ms();
            r = "OK";
        } else {
            r = "ERR no call";
        }
    } else if (strcasecmp(cmd, "PLAY") == 0) {
        // PLAY [seconds]: the handset's current draw. A tone at the normal volume, then the ring at full volume.
        int secs = arg[0] ? atoi(arg) : 5;
        secs = secs < 1 ? 1 : secs > 60 ? 60 : secs;
        if (s_call != CALL_IDLE) {
            r = "ERR in a call";
        } else {
            usb_audio_set_volume(s_volume);
            audio_test_play(0);
            ESP_LOGI(TAG, "PLAY: 1 kHz sine at -12 dBFS, earpiece volume %d%%, %d s", s_volume, secs);
            vTaskDelay(pdMS_TO_TICKS(secs * 1000));
            usb_audio_set_volume(100);
            audio_test_play(1);
            ESP_LOGI(TAG, "PLAY: ring warble at full scale, no pauses, earpiece volume 100%%, %d s", secs);
            vTaskDelay(pdMS_TO_TICKS(secs * 1000));
            audio_idle();
            usb_audio_set_volume(s_volume);
            ESP_LOGI(TAG, "PLAY: done");
            r = "OK";
        }
    } else if (strcasecmp(cmd, "DROP") == 0) {
        sip_test_drop();                                    // DROP: the TLS connection fails (test builds)
        r = "OK";
    } else if (strcasecmp(cmd, "TONE") == 0) {
        if (s_call == CALL_ACTIVE) {
            // TONE [bursts] [rx]: rx listens to what comes back in the call (an echo) instead of the mic
            audio_test_tone(arg[0] ? atoi(arg) : 5, strstr(arg, "rx") != NULL);
            r = "OK";
        } else {
            r = "ERR not in a call";
        }
    } else if (strcasecmp(cmd, "STATE") == 0) {
        snprintf(out, sizeof(out), "OK call %s, sip %s", calls[s_call], sip_state_name(s_sip));
        r = out;
    }
    xSemaphoreGive(s_ui);
    return r;
}
#endif

#ifdef HAVE_SECRETS
/* Fallback for a test handset that hasn't been set up: the board's Wi-Fi MAC picks its SIP account,
 * Wi-Fi transmit power, keypad wiring and optionally its own server from SIP_ACCOUNTS in secrets.h. A
 * board that isn't listed uses SIP_USER / SIP_PASSWORD and keypad layout 0. A tx_dbm of 0 means
 * CONFIG_CHALKPHONE_WIFI_TX_DBM; no server means CONFIG_CHALKPHONE_SIP_SERVER. False when there's no
 * server either way. */
typedef struct {
    uint8_t mac[6];
    const char *user;
    const char *password;
    int tx_dbm;
    int keypad;
    const char *server;     // NULL: CONFIG_CHALKPHONE_SIP_SERVER
} sip_account_t;

static bool settings_from_secrets(phone_settings_t *s)
{
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    sip_account_t me = { .user = SIP_USER, .password = SIP_PASSWORD };
#ifdef SIP_ACCOUNTS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   // rows may leave out the optional server
    static const sip_account_t accounts[] = SIP_ACCOUNTS;
#pragma GCC diagnostic pop
    for (size_t i = 0; i < sizeof(accounts) / sizeof(accounts[0]); i++) {
        if (memcmp(accounts[i].mac, mac, sizeof(mac)) == 0) {
            me = accounts[i];
        }
    }
#endif
    memset(s, 0, sizeof(*s));
    strlcpy(s->wifi_ssid, WIFI_SSID, sizeof(s->wifi_ssid));
    strlcpy(s->wifi_pass, WIFI_PASSWORD, sizeof(s->wifi_pass));
    strlcpy(s->sip_host, me.server && me.server[0] ? me.server : CONFIG_CHALKPHONE_SIP_SERVER, sizeof(s->sip_host));
    strlcpy(s->sip_user, me.user, sizeof(s->sip_user));
    strlcpy(s->sip_pass, me.password, sizeof(s->sip_pass));
    s->wifi_tx_dbm = me.tx_dbm;
    s->keypad = me.keypad;
    ESP_LOGI(TAG, "MAC " MACSTR ": no stored settings, using secrets.h", MAC2STR(mac));
    return s->sip_host[0] && s->wifi_ssid[0] && s->sip_user[0];
}
#endif

/* Waiting for setup: the LED blinks white slowly. */
static void setup_blink_cb(TimerHandle_t t)
{
    static bool on;
    on = !on;
    led_set(on ? LED_NEEDS_SETUP : LED_OFF);
}

static int tx_dbm_of(const phone_settings_t *s)
{
    int dbm = s->wifi_tx_dbm ? s->wifi_tx_dbm : CONFIG_CHALKPHONE_WIFI_TX_DBM;
    if (dbm < WIFI_TX_DBM_MIN || dbm > WIFI_TX_DBM_MAX) {
        // Out of range would make esp_wifi_set_max_tx_power fail, and ESP_ERROR_CHECK reboot forever.
        int clamped = dbm < WIFI_TX_DBM_MIN ? WIFI_TX_DBM_MIN : WIFI_TX_DBM_MAX;
        ESP_LOGW(TAG, "Wi-Fi TX power %d dBm is outside %d-%d; using %d", dbm, WIFI_TX_DBM_MIN, WIFI_TX_DBM_MAX, clamped);
        dbm = clamped;
    }
    return dbm;
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();      // Wi-Fi keeps calibration data in NVS
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    setup_start();                          // serial setup works whether or not the phone has settings
    // The TCP/IP stack must be up before any task opens a socket (sip_start and audio_start do,
    // immediately), and the SIP event queue must exist before Wi-Fi can report an IP: hence this order.
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    led_init(CONFIG_CHALKPHONE_LED_GPIO);
    led_set(LED_NO_WIFI);
    s_ui = xSemaphoreCreateMutex();
    s_led = xSemaphoreCreateMutex();
    setup_call_check(in_call);
#if CONFIG_CHALKPHONE_BENCH_COMMANDS
    setup_bench(bench);
#endif
    s_flash = xTimerCreate("call_led", pdMS_TO_TICKS(250), pdTRUE, NULL, flash_cb);
    s_dead_check = xTimerCreate("dead_call", pdMS_TO_TICKS(1000), pdTRUE, NULL, dead_check_cb);
    xTimerStart(xTimerCreate("missed_led", pdMS_TO_TICKS(MISSED_TICK_MS), pdTRUE, NULL, missed_led_cb), 0);
    ESP_LOGI(TAG, "ChalkPhone: incoming calls, keypad dialling, redial on a long press");
    load_redial();

    // Verifies: DS-PHN-005 (device-setup) [FR-PHN-020, FR-PHN-022] (one image; settings, or wait for setup)
    bool ready = settings_load(&s_settings);
    const char *from = "setup";
#ifdef HAVE_SECRETS
    if (!ready) {
        ready = settings_from_secrets(&s_settings);
        from = "secrets.h";
    }
#endif
    s_needs_setup = !ready;
    if (s_needs_setup) {
        s_settings.keypad = CONFIG_CHALKPHONE_KEYPAD_BEFORE_SETUP;     // so the keypad can be checked first
    }
    const int tx_dbm = tx_dbm_of(&s_settings);

    usb_audio_start(s_volume);
    buttons_start(on_button, !keypad_uses_gpio(s_settings.keypad, 0));     // GPIO0 is the BOOT button
    keypad_start(s_settings.keypad, on_key);
    audio_start(CONFIG_CHALKPHONE_RTP_PORT);
    spike_start(in_call);

    if (s_needs_setup) {
        ESP_LOGW(TAG, "No settings: waiting for setup over USB serial (send SETUP; see setup.h)");
        xTimerStart(xTimerCreate("setup_led", pdMS_TO_TICKS(1000), pdTRUE, NULL, setup_blink_cb), 0);
        return;
    }
    const bool tls = s_settings.sip_tls;
    const int port = s_settings.sip_port ? s_settings.sip_port : tls ? 5061 : CONFIG_CHALKPHONE_SIP_PORT;
    ESP_LOGI(TAG, "Settings from %s: SIP account %s on %s:%d over %s, Wi-Fi TX power %d dBm, keypad layout %d",
             from, s_settings.sip_user, s_settings.sip_host, port, tls ? "TLS" : "UDP", tx_dbm, s_settings.keypad);
    const identity_t *id = identity_load();
    if (tls) {
        // Certificates need the date: there's no clock that survives power-off, so ask the network for it.
        esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_CHALKPHONE_SNTP_SERVER);
        ntp.start = false;      // started once Wi-Fi is up (on_wifi)
        esp_netif_sntp_init(&ntp);
    }

    const sip_config_t sip = {
        .server = s_settings.sip_host,
        .server_port = port,
        .local_port = CONFIG_CHALKPHONE_SIP_LOCAL_PORT,
        .rtp_port = CONFIG_CHALKPHONE_RTP_PORT,
        .user = s_settings.sip_user,
        .password = s_settings.sip_pass,
        .expires = CONFIG_CHALKPHONE_SIP_EXPIRES,
        .tls = tls,
        .ca = id->ca, .ca_len = id->ca_len,
        .cert = id->cert, .cert_len = id->cert_len,
        .key = id->key, .key_len = id->key_len,
        .srtp = tls && id->cert,        // a server that asks for our certificate requires SRTP too (DS-SEC-002)
        .on_state = on_sip,
        .on_call = on_call,
        .on_missed = on_missed,
    };
    sip_start(&sip);
    wifi_start(s_settings.wifi_ssid, s_settings.wifi_pass, tx_dbm, on_wifi);
}
