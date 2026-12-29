#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "wifi.h"

static const char *TAG = "wifi";
static wifi_status_cb_t s_cb;
static bool s_up;
static TimerHandle_t s_retry;
static int s_tx_dbm;
static bool s_started;                      // wifi_start ran: the driver is ours to keep
static volatile bool s_scanning;            // SCAN holds off the reconnect loop, whose own scans would cancel it

// Verifies: DS-PHN-003 (sip-ua) [FR-PHN-016] (Wi-Fi reconnects on its own)
static void retry_connect(TimerHandle_t t)
{
    if (!s_scanning) {
        esp_wifi_connect();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (s_up) {
            s_up = false;
            s_cb(false, NULL);
        }
        if (!s_scanning) {
            ESP_LOGW(TAG, "Disconnected (reason %d), retrying", d->reason);
            xTimerStart(s_retry, 0);        // retry in 1 s without blocking the event loop
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[16];
        esp_ip4addr_ntoa(&e->ip_info.ip, ip, sizeof(ip));
        wifi_ap_record_t ap;
        int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
        ESP_LOGI(TAG, "Got IP %s (signal %d dBm, TX power capped at %d dBm)", ip, rssi, s_tx_dbm);
        s_up = true;
        s_cb(true, ip);
    }
}

void wifi_start(const char *ssid, const char *password, int tx_dbm, wifi_status_cb_t cb)
{
    s_cb = cb;
    s_tx_dbm = tx_dbm;
    s_started = true;
    s_retry = xTimerCreate("wifi_retry", pdMS_TO_TICKS(1000), pdFALSE, NULL, retry_connect);
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, "chalkphone");

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, password, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    // A mesh has several nodes with the same SSID; the default fast scan joins the first one heard,
    // which can be a distant node (-71 vs -63 dBm seen on a second phone). Scan everything, join the strongest.
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Power save delays incoming packets by up to a DTIM interval (100s of ms): bad for SIP and RTP.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    // Transmit bursts put a growl into the handset mic: ~-27 dBFS at the default 20 dBm vs ~-36 at 8 dBm
    // (idle -43). Lower power is quieter, but too low for a distant access point makes the audio choppy.
    ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(tx_dbm * 4));
    ESP_LOGI(TAG, "Connecting to \"%s\"", ssid);
}

static wifi_security_t security_of(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:
    case WIFI_AUTH_OWE:         // "enhanced open": no password either
        return WIFI_SEC_OPEN;
    case WIFI_AUTH_WEP:
        return WIFI_SEC_WEP;
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
        return WIFI_SEC_ENTERPRISE;     // 802.1X: the phone can't join these
    default:
        return WIFI_SEC_PSK;            // WPA, WPA2, WPA3 personal: a password
    }
}

static int by_signal(const void *a, const void *b)
{
    return ((const wifi_seen_t *)b)->rssi - ((const wifi_seen_t *)a)->rssi;
}

// Verifies: DS-PHN-005 (device-setup) [FR-PHN-021] (setup can offer the networks in reach)
int wifi_scan(wifi_seen_t *out, int max, int *hidden, const char **why)
{
    static bool netif_made;
    bool ours = !s_started;     // a phone not set up: start the driver just for this
    // A set-up phone that isn't connected (its network out of reach, say) keeps trying to connect, and each
    // try's own scan cancels ours (seen: OK 0 0 in 0.4 s). Hold the tries off and stop the current one.
    bool paused = s_started && !s_up;
    *hidden = 0;
    if (paused) {
        s_scanning = true;
        xTimerStop(s_retry, 0);
        esp_wifi_disconnect();
    }
    if (ours) {
        if (!netif_made) {
            esp_netif_create_default_wifi_sta();
            netif_made = true;
        }
        const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&init) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
            esp_wifi_start() != ESP_OK) {
            esp_wifi_deinit();
            *why = "Wi-Fi didn't start";
            return -1;
        }
    }
    const wifi_scan_config_t sc = {
        .show_hidden = true,                // counted, not listed
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = { .min = 0, .max = 120 },
    };
    // Right after esp_wifi_start, or while a connection attempt is under way, the driver refuses a scan
    // (ESP_ERR_WIFI_STATE) for a moment: try again for up to 2 s.
    esp_err_t err;
    for (int tries = 0; (err = esp_wifi_scan_start(&sc, true)) == ESP_ERR_WIFI_STATE && tries < 20; tries++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    uint16_t n = 0;
    wifi_ap_record_t *recs = NULL;
    if (err == ESP_OK && esp_wifi_scan_get_ap_num(&n) == ESP_OK && n) {
        n = n > 40 ? 40 : n;
        recs = calloc(n, sizeof(*recs));
        if (!recs || esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) {
            n = 0;
        }
    }
    esp_wifi_clear_ap_list();
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (!recs[i].ssid[0]) {
            (*hidden)++;
            continue;
        }
        int j = 0;
        while (j < count && strcmp(out[j].ssid, (const char *)recs[i].ssid) != 0) {
            j++;
        }
        if (j < count) {                    // another access point of the same network (a mesh)
            if (recs[i].rssi > out[j].rssi) {
                out[j].rssi = recs[i].rssi;
            }
            continue;
        }
        if (count < max) {
            strlcpy(out[count].ssid, (const char *)recs[i].ssid, sizeof(out[count].ssid));
            out[count].rssi = recs[i].rssi;
            out[count].security = security_of(recs[i].authmode);
            count++;
        }
    }
    free(recs);
    if (ours) {
        esp_wifi_stop();
        esp_wifi_deinit();                  // its RAM back until setup restarts the phone
    }
    if (paused) {
        s_scanning = false;
        esp_wifi_connect();                 // back to trying the stored network
    }
    if (err != ESP_OK) {
        *why = err == ESP_ERR_WIFI_STATE ? "Wi-Fi is busy connecting, try again" : esp_err_to_name(err);
        return -1;
    }
    qsort(out, count, sizeof(*out), by_signal);
    return count;
}
