/*
 * Phone settings and setup over the USB serial console (DS-PHN-005).
 *
 * Settings live in NVS (namespace "kidphone", one key each) and are written by a line protocol on the
 * console UART at 115200 baud, from the parent web app (Web Serial) or any serial terminal:
 *
 *   SETUP                  -> OK chalkphone setup v1 <firmware version>   (opens a session, pauses the log)
 *   SET <key> <value>      -> OK | ERR <reason>     value percent-encoded; empty clears an optional key
 *   SHOW                   -> one "<key> <value>" line per key (passwords as "*" when set), then OK
 *   COMMIT                 -> OK, then restart      | ERR missing <key>
 *   ABORT                  -> OK                    (drops the staged settings, resumes the log)
 *   CLEAR                  -> OK, then restart      (erases the settings; keeps the redial number)
 *   CSR, SET cert          -> ERR                   (not built yet)
 *
 * A session starts from the stored settings, so SET only needs the keys that change. It closes after
 * 2 minutes without a command.
 */
#pragma once

#include <stdbool.h>

typedef struct {
    char wifi_ssid[33];     // required
    char wifi_pass[65];     // empty: an open network
    char sip_host[64];      // required
    int sip_port;           // 0: 5061 over TLS, else CONFIG_CHALKPHONE_SIP_PORT
    int sip_tls;            // 1: SIP over TLS; 0: UDP
    char sip_user[32];      // required
    char sip_pass[64];      // required
    int wifi_tx_dbm;        // 0: CONFIG_CHALKPHONE_WIFI_TX_DBM
    int keypad;             // keypad wiring layout (keypad.h); 0 by default
} phone_settings_t;

/* SCAN refuses while this says a call is on (scanning pauses Wi-Fi traffic). */
void setup_call_check(bool (*in_call)(void));

/* Read the stored settings. True when every required one is there. */
bool settings_load(phone_settings_t *s);

/*
 * Bench commands (test builds): outside a setup session, lines the protocol doesn't know go to fn
 * (command, rest of the line). It returns the reply line, or NULL for an unknown command.
 */
typedef const char *(*setup_bench_fn_t)(const char *cmd, const char *arg);
void setup_bench(setup_bench_fn_t fn);

/* Start serial setup on the console UART. Call early: it also takes over the console's output. */
void setup_start(void);
