/* Phone settings in NVS, and the serial setup protocol that writes them (see setup.h). */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "mbedtls/base64.h"
#include "identity.h"
#include "keypad.h"
#include "wifi.h"
#include "setup.h"

#define NVS_NAMESPACE   "kidphone"      // pinned (ADR-010), shared with the redial number
#define CONSOLE_UART    CONFIG_ESP_CONSOLE_UART_NUM
#define SETUP_LINE_MAX  2048            // a base64 certificate is about 700 characters
#define SESSION_IDLE_MS 120000

static const char *TAG = "setup";

typedef enum {
    V_TEXT,     // printable text, spaces allowed (Wi-Fi name and passwords)
    V_TOKEN,    // goes into SIP headers: no spaces or SIP delimiters
    V_INT,
} value_kind_t;

typedef struct {
    const char *key;            // also the NVS key (15 characters at most)
    value_kind_t kind;
    size_t off;
    size_t size;                // text: the buffer, including the terminator
    int min, max;               // V_INT
    bool required, secret;
} key_def_t;

#define FIELD_SIZE(f) sizeof(((phone_settings_t *)0)->f)
#define TEXT(f, kind, req, sec) { #f, kind, offsetof(phone_settings_t, f), FIELD_SIZE(f), 0, 0, req, sec }
#define INT(f, lo, hi)          { #f, V_INT, offsetof(phone_settings_t, f), 0, lo, hi, false, false }

static const key_def_t KEYS[] = {
    TEXT(wifi_ssid, V_TEXT, true, false),
    TEXT(wifi_pass, V_TEXT, false, true),
    TEXT(sip_host, V_TOKEN, true, false),
    INT(sip_port, 1, 65535),
    INT(sip_tls, 0, 1),
    TEXT(sip_user, V_TOKEN, true, false),
    TEXT(sip_pass, V_TEXT, true, true),
    INT(wifi_tx_dbm, 2, 20),
    INT(keypad, 0, KEYPAD_LAYOUTS - 1),
};
#define N_KEYS (sizeof(KEYS) / sizeof(KEYS[0]))

/* The certificate and root are staged apart from the settings: DER, set by SET cert / SET ca. */
typedef struct {
    uint8_t der[IDENTITY_DER_MAX];
    size_t len;
    bool changed;       // else the stored one stands
} staged_der_t;

static staged_der_t s_cert, s_ca;
static setup_bench_fn_t s_bench;
static bool (*s_in_call)(void);
static volatile bool s_open;            // a session is open: the log is paused
static vprintf_like_t s_log_vprintf;

/* ---------- Storage ---------- */

static char *text_of(phone_settings_t *s, const key_def_t *k)
{
    return (char *)s + k->off;
}

static int *int_of(phone_settings_t *s, const key_def_t *k)
{
    return (int *)((char *)s + k->off);
}

static void load_stored(phone_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return;     // nothing stored yet
    }
    for (size_t i = 0; i < N_KEYS; i++) {
        const key_def_t *k = &KEYS[i];
        if (k->kind == V_INT) {
            int32_t v;
            if (nvs_get_i32(h, k->key, &v) == ESP_OK && v >= k->min && v <= k->max) {
                *int_of(s, k) = v;
            }
        } else {
            size_t n = k->size;
            if (nvs_get_str(h, k->key, text_of(s, k), &n) != ESP_OK) {
                text_of(s, k)[0] = '\0';
            }
        }
    }
    nvs_close(h);
}

static const char *first_missing(phone_settings_t *s)
{
    for (size_t i = 0; i < N_KEYS; i++) {
        if (KEYS[i].required && !text_of(s, &KEYS[i])[0]) {
            return KEYS[i].key;
        }
    }
    return NULL;
}

// Verifies: DS-PHN-005 (device-setup) [FR-PHN-018, FR-PHN-020] (settings in NVS, read at boot)
bool settings_load(phone_settings_t *s)
{
    load_stored(s);
    return first_missing(s) == NULL;
}

/* Write every key (an empty or zero value erases it), or with clear, erase them all. */
static esp_err_t store(phone_settings_t *s, bool clear)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    for (size_t i = 0; err == ESP_OK && i < N_KEYS; i++) {
        const key_def_t *k = &KEYS[i];
        bool empty = clear || (k->kind == V_INT ? *int_of(s, k) == 0 : !text_of(s, k)[0]);
        if (empty) {
            err = nvs_erase_key(h, k->key);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        } else if (k->kind == V_INT) {
            err = nvs_set_i32(h, k->key, *int_of(s, k));
        } else {
            err = nvs_set_str(h, k->key, text_of(s, k));
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    if (h) {
        nvs_close(h);
    }
    return err;
}

/* ---------- Protocol ---------- */

static void reply(const char *fmt, ...)
{
    char out[SETUP_LINE_MAX + 8];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, sizeof(out) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if (n > (int)sizeof(out) - 3) {
        n = sizeof(out) - 3;
    }
    out[n++] = '\r';
    out[n++] = '\n';
    uart_write_bytes(CONSOLE_UART, out, n);
}

/* The log goes quiet while a session is open, so the host reads only replies. */
static int gated_vprintf(const char *fmt, va_list ap)
{
    return s_open ? 0 : s_log_vprintf(fmt, ap);
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Percent-decode in place. False on a bad escape or an encoded NUL. */
static bool percent_decode(char *s)
{
    char *out = s;
    for (const char *p = s; *p; p++) {
        if (*p == '%') {
            int hi = hex(p[1]), lo = hi < 0 ? -1 : hex(p[2]);
            if (lo < 0 || (hi == 0 && lo == 0)) {
                return false;
            }
            *out++ = (char)(hi << 4 | lo);
            p += 2;
        } else {
            *out++ = *p;
        }
    }
    *out = '\0';
    return true;
}

static void percent_encode(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < n; p++) {
        if (*p > 0x20 && *p < 0x7f && *p != '%') {
            out[o++] = *p;
        } else {
            o += snprintf(out + o, n - o, "%%%02X", *p);
        }
    }
    out[o] = '\0';
}

static const char *check_text(const key_def_t *k, const char *v)
{
    if (strlen(v) >= k->size) {
        return "too long";
    }
    for (const unsigned char *p = (const unsigned char *)v; *p; p++) {
        if (*p < 0x20 || *p == 0x7f) {
            return "control character";
        }
        if (k->kind == V_TOKEN && (*p == ' ' || strchr("<>\"@:;,/\\", *p))) {
            return "character not allowed";
        }
    }
    return NULL;
}

/* SET cert / SET ca: single-line base64 DER; no value clears it. The certificate must match this phone's key. */
static void set_der(const char *key, const char *b64)
{
    bool cert = strcmp(key, "cert") == 0;
    staged_der_t *d = cert ? &s_cert : &s_ca;
    static uint8_t der[IDENTITY_DER_MAX];
    size_t len = 0;
    if (b64[0] && mbedtls_base64_decode(der, sizeof(der), &len, (const unsigned char *)b64, strlen(b64)) != 0) {
        reply("ERR %s: bad base64, or longer than %d bytes", key, IDENTITY_DER_MAX);
        return;
    }
    const char *why = !len ? NULL : cert ? identity_check_cert(der, len) : identity_check_ca(der, len);
    if (why) {
        reply("ERR %s: %s", key, why);
        return;
    }
    memcpy(d->der, der, len);
    d->len = len;
    d->changed = true;
    reply("OK");
}

static void show_der(const char *key, const staged_der_t *d, const uint8_t *stored, size_t stored_len)
{
    const uint8_t *der = d->changed ? d->der : stored;
    size_t len = d->changed ? d->len : stored_len;
    char day[16];
    if (der && len) {
        identity_not_after(der, len, day, sizeof(day));
        reply("%s %s", key, day);       // set: when it stops being valid
    } else {
        reply("%s", key);
    }
}

static void reset_staged(phone_settings_t *staged)
{
    memset(staged, 0, sizeof(*staged));
    s_cert.changed = s_ca.changed = false;
}

static void cmd_set(phone_settings_t *staged, char *args)
{
    char *val = strchr(args, ' ');
    if (val) {
        *val++ = '\0';
    } else {
        val = args + strlen(args);      // no value: clear the key
    }
    if (strcmp(args, "cert") == 0 || strcmp(args, "ca") == 0) {
        set_der(args, val);
        return;
    }
    const key_def_t *k = NULL;
    for (size_t i = 0; i < N_KEYS; i++) {
        if (strcmp(args, KEYS[i].key) == 0) {
            k = &KEYS[i];
        }
    }
    if (!k) {
        reply("ERR unknown key %s", args);     // a typo can't half-configure a phone
        return;
    }
    if (!percent_decode(val)) {
        reply("ERR %s: bad percent-encoding", k->key);
        return;
    }
    if (k->kind == V_INT) {
        char *end;
        long v = val[0] ? strtol(val, &end, 10) : 0;
        if (val[0] && (*end || v < k->min || v > k->max)) {
            reply("ERR %s: a number from %d to %d", k->key, k->min, k->max);
            return;
        }
        *int_of(staged, k) = (int)v;
    } else {
        const char *why = check_text(k, val);
        if (why) {
            reply("ERR %s: %s", k->key, why);
            return;
        }
        strcpy(text_of(staged, k), val);
    }
    reply("OK");
}

static void cmd_show(phone_settings_t *staged)
{
    for (size_t i = 0; i < N_KEYS; i++) {
        const key_def_t *k = &KEYS[i];
        char enc[3 * 65 + 1];
        if (k->kind == V_INT) {
            int v = *int_of(staged, k);
            snprintf(enc, sizeof(enc), v ? "%d" : "", v);
        } else if (k->secret) {
            strcpy(enc, text_of(staged, k)[0] ? "*" : "");     // never shown, only whether it's set
        } else {
            percent_encode(text_of(staged, k), enc, sizeof(enc));
        }
        reply(enc[0] ? "%s %s" : "%s", k->key, enc);
    }
    const identity_t *id = identity_load();
    key_curve_t kc = identity_key_curve();
    reply(kc == KEY_P384 ? "key p384" : kc == KEY_P256 ? "key p256" : "key");
    show_der("cert", &s_cert, id->cert, id->cert_len);
    show_der("ca", &s_ca, id->ca, id->ca_len);
    reply("OK");
}

/* SCAN: "AP <rssi> <open|wep|psk|enterprise> <ssid, percent-encoded>" per network, strongest first, then
 * "OK <listed> <hidden>". */
static void cmd_scan(void)
{
    static const char *const SEC[] = { "open", "wep", "psk", "enterprise" };
    static wifi_seen_t seen[20];
    if (s_in_call && s_in_call()) {
        reply("ERR scan: in a call");
        return;
    }
    int hidden = 0;
    const char *why = NULL;
    int n = wifi_scan(seen, sizeof(seen) / sizeof(seen[0]), &hidden, &why);
    if (n < 0) {
        reply("ERR scan: %s", why);
        return;
    }
    for (int i = 0; i < n; i++) {
        char enc[3 * 32 + 4];
        percent_encode(seen[i].ssid, enc, sizeof(enc));
        reply("AP %d %s %s", seen[i].rssi, SEC[seen[i].security], enc);
    }
    reply("OK %d %d", n, hidden);
}

void setup_call_check(bool (*in_call)(void))
{
    s_in_call = in_call;
}

static void restart_after_reply(void)
{
    uart_wait_tx_done(CONSOLE_UART, pdMS_TO_TICKS(500));
    esp_restart();
}

// Verifies: DS-PHN-005 (device-setup) [FR-PHN-021, FR-SEC-018] (documented line protocol; Wi-Fi password only from the host to NVS)
static void handle(char *line, phone_settings_t *staged)
{
    char *args = strchr(line, ' ');
    if (args) {
        *args++ = '\0';
    } else {
        args = line + strlen(line);
    }

    if (strcasecmp(line, "SETUP") == 0) {
        reset_staged(staged);
        load_stored(staged);
        s_open = true;
        reply("OK chalkphone setup v1 %s", esp_app_get_description()->version);
    } else if (!s_open) {
        const char *r = s_bench ? s_bench(line, args) : NULL;     // bench commands work outside a session
        reply("%s", r ? r : "ERR send SETUP first");
    } else if (strcasecmp(line, "SET") == 0) {
        cmd_set(staged, args);
    } else if (strcasecmp(line, "SHOW") == 0) {
        cmd_show(staged);
    } else if (strcasecmp(line, "COMMIT") == 0) {
        const char *missing = first_missing(staged);
        esp_err_t err = missing ? ESP_OK : store(staged, false);
        if (!missing && err == ESP_OK && (s_cert.changed || s_ca.changed)) {
            const identity_t *id = identity_load();
            err = identity_store(s_cert.changed ? s_cert.der : id->cert, s_cert.changed ? s_cert.len : id->cert_len,
                                 s_ca.changed ? s_ca.der : id->ca, s_ca.changed ? s_ca.len : id->ca_len);
        }
        if (missing) {
            reply("ERR missing %s", missing);
        } else if (err != ESP_OK) {
            reply("ERR storage: %s", esp_err_to_name(err));
        } else {
            reply("OK");
            restart_after_reply();
        }
    } else if (strcasecmp(line, "ABORT") == 0) {
        reset_staged(staged);
        reply("OK");
        s_open = false;
    } else if (strcasecmp(line, "CLEAR") == 0) {
        esp_err_t err = store(staged, true);
        if (err == ESP_OK) {
            err = identity_erase();     // a factory reset forgets the key too; setup makes a new one
        }
        if (err != ESP_OK) {
            reply("ERR storage: %s", esp_err_to_name(err));
        } else {
            reply("OK");
            restart_after_reply();
        }
    } else if (strcasecmp(line, "SCAN") == 0) {
        cmd_scan();
    } else if (strcasecmp(line, "CSR") == 0) {
        static char b64[1024];
        // CSR [p256|p384]: the curve of the phone's key (a different one replaces it), P-256 by default
        key_curve_t curve = !args[0] || strcasecmp(args, "p256") == 0 ? KEY_P256
                            : strcasecmp(args, "p384") == 0 ? KEY_P384 : KEY_NONE;
        if (curve == KEY_NONE) {
            reply("ERR CSR: the curve is p256 or p384");
        } else if (identity_csr(staged->sip_user, curve, b64, sizeof(b64)) == ESP_OK) {
            reply("CSR %s", b64);
        } else {
            reply("ERR CSR: could not make the key or the request");
        }
    } else {
        reply("ERR unknown command %s", line);
    }
}

static void setup_task(void *arg)
{
    static char line[SETUP_LINE_MAX + 1];
    static phone_settings_t staged;
    size_t n = 0;
    bool overflow = false;
    int64_t last_ms = 0;

    while (true) {
        uint8_t c;
        if (uart_read_bytes(CONSOLE_UART, &c, 1, pdMS_TO_TICKS(1000)) <= 0) {
            if (s_open && esp_timer_get_time() / 1000 - last_ms > SESSION_IDLE_MS) {
                reset_staged(&staged);
                s_open = false;
                ESP_LOGW(TAG, "Setup session closed: no command for %d s", SESSION_IDLE_MS / 1000);
            }
            continue;
        }
        if (c != '\r' && c != '\n') {
            if (n < SETUP_LINE_MAX) {
                line[n++] = c;
            } else {
                overflow = true;
            }
            continue;
        }
        if (overflow) {
            reply("ERR line too long");
        } else if (n) {
            line[n] = '\0';
            while (n && line[n - 1] == ' ') {
                line[--n] = '\0';
            }
            handle(line, &staged);
            last_ms = esp_timer_get_time() / 1000;
        }
        n = 0;
        overflow = false;
    }
}

void setup_bench(setup_bench_fn_t fn)
{
    s_bench = fn;
}

void setup_start(void)
{
    // The console UART gets an interrupt-driven driver so commands can be read; stdout goes through it too.
    ESP_ERROR_CHECK(uart_driver_install(CONSOLE_UART, 1024, 0, 0, NULL, 0));
    uart_vfs_dev_use_driver(CONSOLE_UART);
    s_log_vprintf = esp_log_set_vprintf(gated_vprintf);
    xTaskCreate(setup_task, "setup", 8192, NULL, 3, NULL);     // room for signing a request
}
