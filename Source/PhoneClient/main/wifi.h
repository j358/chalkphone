/* Wi-Fi station: connects, reconnects forever, reports IP up/down. */
#pragma once

#include <stdbool.h>

/* Called from the event task. ip is a dotted string while up, NULL when down. */
typedef void (*wifi_status_cb_t)(bool up, const char *ip);

/* Requires esp_netif_init() and the default event loop to exist already.
 * tx_dbm caps the transmit power (2-20 dBm). */
void wifi_start(const char *ssid, const char *password, int tx_dbm, wifi_status_cb_t cb);

typedef enum { WIFI_SEC_OPEN, WIFI_SEC_WEP, WIFI_SEC_PSK, WIFI_SEC_ENTERPRISE } wifi_security_t;

typedef struct {
    char ssid[33];
    int rssi;                   // dBm
    wifi_security_t security;
} wifi_seen_t;

/*
 * The networks in reach, for setup's SCAN: one entry per SSID (its strongest access point), strongest first, at most
 * max. Hidden networks aren't listed, only counted. Blocks for the scan (about 2 s). Works before wifi_start (the
 * driver is started for the scan and stopped after) and while connected (traffic pauses meanwhile).
 * Returns the number listed, or -1 with *why set.
 */
int wifi_scan(wifi_seen_t *out, int max, int *hidden, const char **why);
