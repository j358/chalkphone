/* Wi-Fi station: connects, reconnects forever, reports IP up/down. */
#pragma once

#include <stdbool.h>

/* Called from the event task. ip is a dotted string while up, NULL when down. */
typedef void (*wifi_status_cb_t)(bool up, const char *ip);

/* Requires esp_netif_init() and the default event loop to exist already.
 * tx_dbm caps the transmit power (2-20 dBm). */
void wifi_start(const char *ssid, const char *password, int tx_dbm, wifi_status_cb_t cb);
