/*
 * ChalkPhone audio loopback test
 *
 * Handset mic -> (optional 48k -> 16k/8k -> 48k round trip) -> handset earpiece.
 * Proves the USB audio path and the sample rate conversion the VoIP codec will need.
 *
 *   1. On connect: 1 s, 1 kHz test tone on the earpiece (checks the speaker path alone).
 *   2. Then live loopback, cycling every MODE_PERIOD_S seconds:
 *        DIRECT  48 kHz passthrough
 *        WB16    via 16 kHz (wideband codec rate: Opus / G.722)
 *        NB8     via 8 kHz  (narrowband codec rate: G.711)
 *   3. Every STATS_PERIOD_S: measured mic sample rate (clock drift), dropped frames.
 *
 * Handset buttons (HID interface 3, one-byte report, bits from its report descriptor):
 *   + / -         earpiece volume up / down (handset feature unit 2); auto-repeats while held
 *   phone, short  jump to the next mode
 *   phone, long   pause / resume automatic mode cycling
 *
 * On-board RGB LED: dim red = no handset, white = test tone,
 * green = DIRECT, blue = WB16, orange = NB8.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb/usb_host.h"
#include "usb/uac_host.h"
#include "usb/hid_host.h"
#include "led_strip.h"
#include "rate_convert.h"

static const char *TAG = "loopback";

#define FS              48000
#define FRAME_MS        20
#define FRAME_SAMPLES   (FS * FRAME_MS / 1000)          // 960 mono samples
#define MIC_FRAME_BYTES (FRAME_SAMPLES * 2)             // mono, 16-bit
#define SPK_FRAME_BYTES (FRAME_SAMPLES * 2 * 2)         // stereo, 16-bit
#define MODE_PERIOD_S   10
#define STATS_PERIOD_S  5
#define SPK_VOLUME      80                              // 0-100 at connect; lower it if the handset howls
#define SPK_VOLUME_STEP 5                               // per +/- tap (holding repeats ~6 taps/s)
#define MIC_VOLUME      80
#define DIAG_BUTTONS_ONLY 0                            // DIAG: don't open audio streams (isolate HID)
#define LED_GPIO        48                             // on-board WS2812 (YD-ESP32-S3 / DevKitC-1 v1.0)

#define BTN_PHONE       0x10                            // report bit 4: Play/Pause
#define BTN_VOL_UP      0x40                            // report bit 6: Volume Up
#define BTN_VOL_DOWN    0x80                            // report bit 7: Volume Down
#define LONG_PRESS_MS   800

typedef enum { MODE_DIRECT, MODE_WB16, MODE_NB8, MODE_COUNT } loop_mode_t;
static const char *mode_names[] = { "DIRECT 48 kHz", "WB16 via 16 kHz", "NB8 via 8 kHz" };

typedef struct { uint8_t r, g, b; } rgb_t;
static const rgb_t LED_WAITING = { 16, 0, 0 };          // dim red: no handset
static const rgb_t LED_TONE = { 24, 24, 24 };           // white: test tone
static const rgb_t mode_colors[] = {
    { 0, 32, 0 },                                       // DIRECT: green
    { 0, 0, 40 },                                       // WB16:   blue
    { 32, 12, 0 },                                      // NB8:    orange
};

static led_strip_handle_t s_led;

typedef struct {
    uint8_t addr;
    uint8_t iface_num;
    uac_host_driver_event_t event;
    uac_host_device_handle_t gone;      // non-NULL: this stream disconnected, close it
} driver_evt_t;

typedef enum { HID_EVT_CONNECTED, HID_EVT_REPORT, HID_EVT_GONE } hid_evt_type_t;

typedef struct {
    hid_evt_type_t type;
    hid_host_device_handle_t handle;
    uint8_t report;
} hid_evt_t;

static QueueHandle_t s_driver_q;
static QueueHandle_t s_hid_q;
static uac_host_device_handle_t s_mic;
static uac_host_device_handle_t s_spk;
static int s_spk_volume = SPK_VOLUME;
static volatile bool s_next_mode;       // set by the phone button, consumed by the loopback task
static volatile bool s_auto_cycle = true;

static void hid_driver_cb(hid_host_device_handle_t handle, const hid_host_driver_event_t event, void *arg);

/* ---------- USB / UAC plumbing ---------- */

static void usb_lib_task(void *arg)
{
    /*
     * Custom split of the S3's 200-line (800 B) USB FIFO. None of the Kconfig
     * presets fit this handset: speaker ISO OUT MPS is 384 B, mic ISO IN is 208 B.
     *   RX   72 lines -> IN MPS limit (72-2)*4 = 280 B  (mic 208, HID 16, hub)
     *   PTX  96 lines -> periodic OUT limit 384 B       (speaker 384)
     *   NPTX 32 lines -> control/bulk OUT limit 128 B   (EP0 is 64 B; 2 packets of headroom)
     */
    const usb_host_config_t cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
        .fifo_settings_custom = {
            .rx_fifo_lines = 72,
            .ptx_fifo_lines = 96,
            .nptx_fifo_lines = 32,
        },
    };
    ESP_ERROR_CHECK(usb_host_install(&cfg));
    xTaskNotifyGive((TaskHandle_t)arg);
    while (true) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

static void uac_device_cb(uac_host_device_handle_t handle, const uac_host_device_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
        // Don't close from inside the driver callback; hand it to uac_lib_task.
        driver_evt_t evt = { .gone = handle };
        xQueueSend(s_driver_q, &evt, 0);
    }
}

static void uac_driver_cb(uint8_t addr, uint8_t iface_num, const uac_host_driver_event_t event, void *arg)
{
    driver_evt_t evt = { .addr = addr, .iface_num = iface_num, .event = event };
    xQueueSend(s_driver_q, &evt, 0);
}

static uac_host_device_handle_t open_stream(const driver_evt_t *evt, bool is_mic)
{
    const uac_host_device_config_t dev_cfg = {
        .addr = evt->addr,
        .iface_num = evt->iface_num,
        .buffer_size = is_mic ? MIC_FRAME_BYTES * 5 : SPK_FRAME_BYTES * 4,
        .buffer_threshold = is_mic ? MIC_FRAME_BYTES : SPK_FRAME_BYTES,
        .callback = uac_device_cb,
    };
    uac_host_device_handle_t h;
    if (uac_host_device_open(&dev_cfg, &h) != ESP_OK) {
        ESP_LOGE(TAG, "Open %s failed", is_mic ? "mic" : "speaker");
        return NULL;
    }

    uac_host_dev_alt_param_t alt;
    ESP_ERROR_CHECK(uac_host_get_device_alt_param(h, 1, &alt));
    const uac_host_stream_config_t stm = {
        .channels = alt.channels,
        .bit_resolution = alt.bit_resolution,
        .sample_freq = FS,
    };
    ESP_LOGI(TAG, "%s: %u ch, %u-bit, %d Hz", is_mic ? "Mic" : "Speaker", alt.channels, alt.bit_resolution, FS);
    if ((is_mic && alt.channels != 1) || (!is_mic && alt.channels != 2) || alt.bit_resolution != 16) {
        ESP_LOGE(TAG, "Unexpected format; this test assumes mono 16-bit mic, stereo 16-bit speaker");
        uac_host_device_close(h);
        return NULL;
    }
    if (uac_host_device_start(h, &stm) != ESP_OK) {
        ESP_LOGE(TAG, "Start %s failed", is_mic ? "mic" : "speaker");
        uac_host_device_close(h);
        return NULL;
    }
    // Windows unmutes both feature units on connect; do the same (some chips stream ZLPs while muted).
    uac_host_device_set_mute(h, false);
    uac_host_device_set_volume(h, is_mic ? MIC_VOLUME : s_spk_volume);
    return h;
}

static void uac_lib_task(void *arg)
{
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uac_host_driver_config_t cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = uac_driver_cb,
    };
    ESP_ERROR_CHECK(uac_host_install(&cfg));

    // The HID class driver claims the handset's button interface alongside UAC's audio interfaces.
    const hid_host_driver_config_t hid_cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = hid_driver_cb,
    };
    ESP_ERROR_CHECK(hid_host_install(&hid_cfg));
    ESP_LOGI(TAG, "USB host + UAC + HID drivers ready, waiting for handset...");

    driver_evt_t evt;
    while (true) {
        if (xQueueReceive(s_driver_q, &evt, portMAX_DELAY)) {
            if (evt.gone) {
                ESP_LOGW(TAG, "%s disconnected", evt.gone == s_mic ? "Mic" : "Speaker");
                if (evt.gone == s_mic) {
                    s_mic = NULL;
                } else if (evt.gone == s_spk) {
                    s_spk = NULL;
                }
                vTaskDelay(pdMS_TO_TICKS(150));     // outlast the loopback task's 100 ms blocking read
                uac_host_device_close(evt.gone);
            } else if (DIAG_BUTTONS_ONLY) {
                ESP_LOGI(TAG, "DIAG: buttons only, not opening audio interface %u", evt.iface_num);
            } else if (evt.event == UAC_HOST_DRIVER_EVENT_RX_CONNECTED && !s_mic) {
                s_mic = open_stream(&evt, true);
            } else if (evt.event == UAC_HOST_DRIVER_EVENT_TX_CONNECTED && !s_spk) {
                s_spk = open_stream(&evt, false);
            }
        }
    }
}

/* ---------- Handset buttons (HID) ---------- */

static void hid_iface_cb(hid_host_device_handle_t handle, const hid_host_interface_event_t event, void *arg)
{
    hid_evt_t evt = { .handle = handle };
    if (event == HID_HOST_INTERFACE_EVENT_INPUT_REPORT) {
        // The report must be copied out inside the callback; the driver reuses its buffer.
        uint8_t data[8];
        size_t len = 0;
        esp_err_t err = hid_host_device_get_raw_input_report_data(handle, data, sizeof(data), &len);
        if (err != ESP_OK || len < 1) {
            ESP_LOGW(TAG, "HID report unreadable: %s, %u bytes", esp_err_to_name(err), (unsigned)len);
            return;
        }
        evt.type = HID_EVT_REPORT;
        evt.report = data[0];
    } else if (event == HID_HOST_INTERFACE_EVENT_DISCONNECTED) {
        evt.type = HID_EVT_GONE;
    } else {
        ESP_LOGW(TAG, "HID transfer error");
        return;
    }
    xQueueSend(s_hid_q, &evt, 0);
}

static void hid_driver_cb(hid_host_device_handle_t handle, const hid_host_driver_event_t event, void *arg)
{
    if (event == HID_HOST_DRIVER_EVENT_CONNECTED) {
        hid_evt_t evt = { .type = HID_EVT_CONNECTED, .handle = handle };
        xQueueSend(s_hid_q, &evt, 0);
    }
}

static void change_volume(int delta)
{
    int v = s_spk_volume + delta;
    v = v < 0 ? 0 : (v > 100 ? 100 : v);
    if (v == s_spk_volume) {
        return;
    }
    s_spk_volume = v;
    uac_host_device_handle_t spk = s_spk;
    if (spk) {
        uac_host_device_set_volume(spk, v);
    }
    ESP_LOGI(TAG, "Earpiece volume %d%%", v);
}

static void buttons_task(void *arg)
{
    uint8_t prev = 0;
    int64_t phone_down_us = 0;
    hid_evt_t evt;
    // Note: this handset STALLs GET_REPORT, and polling it hung the USB host stack (RTC watchdog
    // reset). Buttons can only be read from the interrupt endpoint.

    while (true) {
        if (!xQueueReceive(s_hid_q, &evt, portMAX_DELAY)) {
            continue;
        }
        switch (evt.type) {
        case HID_EVT_CONNECTED: {
            const hid_host_device_config_t dev_cfg = { .callback = hid_iface_cb };
            if (hid_host_device_open(evt.handle, &dev_cfg) != ESP_OK) {
                ESP_LOGE(TAG, "Open handset buttons failed");
                break;
            }
            // Windows sends SET_IDLE(0) when it opens a HID device; some chips only report after it.
            esp_err_t idle = hid_class_request_set_idle(evt.handle, 0, 0);
            ESP_LOGI(TAG, "DIAG SET_IDLE(0): %s", esp_err_to_name(idle));
            if (hid_host_device_start(evt.handle) == ESP_OK) {
                ESP_LOGI(TAG, "Handset buttons ready");
            } else {
                ESP_LOGE(TAG, "Start handset buttons failed");
            }
            prev = 0;
            break;
        }
        case HID_EVT_GONE:
            ESP_LOGW(TAG, "Handset buttons disconnected");
            hid_host_device_close(evt.handle);
            prev = 0;
            break;
        case HID_EVT_REPORT: {
            ESP_LOGI(TAG, "HID report 0x%02x", evt.report);     // bring-up: remove once buttons are verified
            uint8_t pressed = evt.report & ~prev;
            uint8_t released = prev & ~evt.report;
            prev = evt.report;

            // +/- send press+release per tap and repeat the tap while held, so act on every press edge.
            if (pressed & BTN_VOL_UP) {
                change_volume(SPK_VOLUME_STEP);
            }
            if (pressed & BTN_VOL_DOWN) {
                change_volume(-SPK_VOLUME_STEP);
            }
            // The phone button reports a real hold, so time it.
            if (pressed & BTN_PHONE) {
                phone_down_us = esp_timer_get_time();
            }
            if (released & BTN_PHONE) {
                int held_ms = (int)((esp_timer_get_time() - phone_down_us) / 1000);
                if (held_ms >= LONG_PRESS_MS) {
                    s_auto_cycle = !s_auto_cycle;
                    ESP_LOGI(TAG, "Phone button long (%d ms): auto mode cycling %s", held_ms,
                             s_auto_cycle ? "ON" : "OFF (holding this mode)");
                } else {
                    ESP_LOGI(TAG, "Phone button short (%d ms): next mode", held_ms);
                    s_next_mode = true;
                }
            }
            break;
        }
        }
    }
}

/* ---------- Status LED ---------- */

static void led_init(void)
{
    const led_strip_config_t strip_cfg = {
        .strip_gpio_num = LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    if (led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_led) != ESP_OK) {
        ESP_LOGW(TAG, "RGB LED init failed; continuing without it");
        s_led = NULL;
    }
}

static void led_set(rgb_t c)
{
    if (s_led) {
        led_strip_set_pixel(s_led, 0, c.r, c.g, c.b);
        led_strip_refresh(s_led);
    }
}

/* ---------- Audio ---------- */

static void mono_to_stereo(const int16_t *mono, int16_t *stereo, int n)
{
    for (int i = 0; i < n; i++) {
        stereo[2 * i] = mono[i];
        stereo[2 * i + 1] = mono[i];
    }
}

static void play_test_tone(void)
{
    static int16_t mono[FRAME_SAMPLES];
    static int16_t stereo[FRAME_SAMPLES * 2];

    ESP_LOGI(TAG, "Playing 1 s, 1 kHz test tone");
    for (int f = 0; f < 1000 / FRAME_MS && s_spk; f++) {
        for (int i = 0; i < FRAME_SAMPLES; i++) {
            mono[i] = (int16_t)(6000 * sinf(2 * (float)M_PI * 1000 * i / FS));   // 1 kHz fits 20 ms exactly
        }
        mono_to_stereo(mono, stereo, FRAME_SAMPLES);
        uac_host_device_write(s_spk, (uint8_t *)stereo, SPK_FRAME_BYTES, pdMS_TO_TICKS(200));
    }
}

static void loopback_task(void *arg)
{
    static int16_t mic[FRAME_SAMPLES];
    static int16_t low[FRAME_SAMPLES];
    static int16_t out[FRAME_SAMPLES];
    static int16_t stereo[FRAME_SAMPLES * 2];
    static rate_conv_t wb, nb;

    rc_init(&wb, 3, 7000, FS);      // 16 kHz: pass up to ~7 kHz
    rc_init(&nb, 6, 3400, FS);      // 8 kHz: telephone band

    bool running = false;
    loop_mode_t mode = MODE_DIRECT;
    int64_t mode_start = 0, stats_start = 0;
    uint32_t stats_bytes = 0, drops = 0, short_reads = 0;
    int64_t worst_us = 0;

    while (true) {
        if (!s_mic || !s_spk) {
            if (running) {
                ESP_LOGW(TAG, "Loopback stopped");
                running = false;
                led_set(LED_WAITING);
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (!running) {
            led_set(LED_TONE);
            play_test_tone();
            led_set(mode_colors[mode]);
            ESP_LOGI(TAG, "Loopback running. Speak into the handset. Mode: %s", mode_names[mode]);
            running = true;
            mode_start = stats_start = esp_timer_get_time();
            stats_bytes = drops = short_reads = 0;
            worst_us = 0;
        }

        uint32_t got = 0;
        esp_err_t err = uac_host_device_read(s_mic, (uint8_t *)mic, MIC_FRAME_BYTES, &got, pdMS_TO_TICKS(100));
        stats_bytes += got;
        if (err != ESP_OK || got != MIC_FRAME_BYTES) {
            if (short_reads++ < 5) {
                ESP_LOGW(TAG, "Short mic read: %s, %lu of %d bytes", esp_err_to_name(err), (unsigned long)got,
                         MIC_FRAME_BYTES);
            }
            goto stats;
        }

        int64_t t0 = esp_timer_get_time();
        switch (mode) {
        case MODE_DIRECT:
            memcpy(out, mic, sizeof(out));
            break;
        case MODE_WB16:
            rc_decimate(&wb, mic, FRAME_SAMPLES, low);
            rc_interpolate(&wb, low, FRAME_SAMPLES / 3, out);
            break;
        case MODE_NB8:
            rc_decimate(&nb, mic, FRAME_SAMPLES, low);
            rc_interpolate(&nb, low, FRAME_SAMPLES / 6, out);
            break;
        default:
            break;
        }
        mono_to_stereo(out, stereo, FRAME_SAMPLES);
        int64_t dsp_us = esp_timer_get_time() - t0;
        if (dsp_us > worst_us) {
            worst_us = dsp_us;
        }

        if (!s_spk || uac_host_device_write(s_spk, (uint8_t *)stereo, SPK_FRAME_BYTES, pdMS_TO_TICKS(FRAME_MS)) != ESP_OK) {
            drops++;    // speaker buffer full: mic clock running faster than speaker
        }

stats:;
        int64_t now = esp_timer_get_time();
        if (now - stats_start >= STATS_PERIOD_S * 1000000LL) {
            double secs = (now - stats_start) / 1e6;
            double rate = stats_bytes / 2.0 / secs;
            ESP_LOGI(TAG, "[%s] mic %.1f Hz (%+.0f ppm), drops %lu, short reads (total) %lu, DSP worst %lld us / %d ms frame",
                     mode_names[mode], rate, (rate / FS - 1) * 1e6, (unsigned long)drops,
                     (unsigned long)short_reads, worst_us, FRAME_MS);
            stats_start = now;
            stats_bytes = drops = 0;
            worst_us = 0;
        }
        if (s_next_mode || (s_auto_cycle && now - mode_start >= MODE_PERIOD_S * 1000000LL)) {
            s_next_mode = false;
            mode = (mode + 1) % MODE_COUNT;
            rc_reset(&wb);
            rc_reset(&nb);
            mode_start = now;
            led_set(mode_colors[mode]);
            ESP_LOGI(TAG, ">>> Mode: %s", mode_names[mode]);
        }
    }
}

void app_main(void)
{
    s_driver_q = xQueueCreate(8, sizeof(driver_evt_t));
    s_hid_q = xQueueCreate(16, sizeof(hid_evt_t));
    led_init();
    led_set(LED_WAITING);

    TaskHandle_t uac_task;
    xTaskCreatePinnedToCore(uac_lib_task, "uac_lib", 4096, NULL, 4, &uac_task, 0);
    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, uac_task, 5, NULL, 0);
    xTaskCreatePinnedToCore(buttons_task, "buttons", 4096, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(loopback_task, "loopback", 6144, NULL, 6, NULL, 1);   // DSP on the other core
}
