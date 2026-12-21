#include <string.h>
#include "freertos/FreeRTOS.h"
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

// Verifies: DS-PHN-003 (sip-ua) [FR-PHN-016] (Wi-Fi reconnects on its own)
static void retry_connect(TimerHandle_t t)
{
    esp_wifi_connect();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        ESP_LOGW(TAG, "Disconnected (reason %d), retrying", d->reason);
        if (s_up) {
            s_up = false;
            s_cb(false, NULL);
        }
        xTimerStart(s_retry, 0);            // retry in 1 s without blocking the event loop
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
