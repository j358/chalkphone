/* Measurement spikes (see spike.h). Compiled always; each part runs only when menuconfig turns it on. */
#include <string.h>
#include <sys/select.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "spike.h"

#if CONFIG_CHALKPHONE_TLS_SPIKE
#include "esp_tls.h"
#include "mbedtls/ssl.h"
#if CONFIG_CHALKPHONE_TLS_SPIKE_VERIFY
#include "esp_crt_bundle.h"
#endif
#endif

static const char *TAG = "spike";
static bool (*s_in_call)(void);
static volatile bool s_net;

typedef struct {
    size_t free, lowest, largest;
} heap_t;

static heap_t __attribute__((unused)) heap_now(void)
{
    return (heap_t){
        .free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        .lowest = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
        .largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
    };
}

static void __attribute__((unused)) heap_line(const char *what)
{
    heap_t h = heap_now();
    ESP_LOGI(TAG, "RAM %s: internal free %u, lowest since boot %u, largest block %u", what,
             (unsigned)h.free, (unsigned)h.lowest, (unsigned)h.largest);
}

#if CONFIG_CHALKPHONE_HEAP_LOG
static void heap_task(void *arg)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        heap_line(s_in_call && s_in_call() ? "in a call" : "idle");
    }
}
#endif

#if CONFIG_CHALKPHONE_TLS_SPIKE
/* Hold the session until the server closes it: wait on the socket, read and drop anything sent. */
static void hold(esp_tls_t *tls)
{
    int fd = -1;
    esp_tls_get_conn_sockfd(tls, &fd);
    char buf[256];
    while (s_net) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(fd, &rd);
        struct timeval tv = { .tv_sec = 10 };
        int r = select(fd + 1, &rd, NULL, NULL, &tv);
        if (r < 0) {
            return;
        }
        if (r == 0) {
            heap_line(s_in_call && s_in_call() ? "TLS open, in a call" : "TLS open, idle");
            continue;
        }
        int n = esp_tls_conn_read(tls, buf, sizeof(buf));
        if (n == 0 || (n < 0 && n != ESP_TLS_ERR_SSL_WANT_READ && n != ESP_TLS_ERR_SSL_WANT_WRITE)) {
            ESP_LOGI(TAG, "TLS closed by the server (%d)", n);
            return;
        }
    }
}

static void tls_task(void *arg)
{
    const char *host = CONFIG_CHALKPHONE_TLS_SPIKE_HOST;
    while (true) {
        while (!s_net) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        vTaskDelay(pdMS_TO_TICKS(3000));    // let registration settle first
        heap_t before = heap_now();
        esp_tls_cfg_t cfg = {
            .timeout_ms = 10000,
#if CONFIG_CHALKPHONE_TLS_SPIKE_VERIFY
            .crt_bundle_attach = esp_crt_bundle_attach,
#endif
        };
        esp_tls_t *tls = esp_tls_init();
        int64_t t0 = esp_timer_get_time();
        int r = tls ? esp_tls_conn_new_sync(host, strlen(host), CONFIG_CHALKPHONE_TLS_SPIKE_PORT, &cfg, tls) : -1;
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        heap_t after = heap_now();
        if (r == 1) {
            mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
            ESP_LOGI(TAG, "TLS up to %s:%d in %d ms, %s, %s", host, CONFIG_CHALKPHONE_TLS_SPIKE_PORT, ms,
                     mbedtls_ssl_get_version(ssl), mbedtls_ssl_get_ciphersuite(ssl));
            ESP_LOGI(TAG, "TLS cost: %d bytes held while open; lowest free went %u -> %u during the handshake",
                     (int)before.free - (int)after.free, (unsigned)before.lowest, (unsigned)after.lowest);
            heap_line("TLS open");
            hold(tls);
        } else {
            ESP_LOGW(TAG, "TLS to %s:%d failed after %d ms (lowest free went %u -> %u)", host,
                     CONFIG_CHALKPHONE_TLS_SPIKE_PORT, ms, (unsigned)before.lowest, (unsigned)after.lowest);
        }
        if (tls) {
            esp_tls_conn_destroy(tls);
        }
        heap_line("TLS closed");
        vTaskDelay(pdMS_TO_TICKS(2000));       // reconnect soon: a session is open nearly all the time
    }
}
#endif

void spike_start(bool (*in_call)(void))
{
    s_in_call = in_call;
#if CONFIG_CHALKPHONE_HEAP_LOG
    heap_line("at start");
    xTaskCreate(heap_task, "heap_log", 3072, NULL, 2, NULL);
#endif
#if CONFIG_CHALKPHONE_TLS_SPIKE
    if (CONFIG_CHALKPHONE_TLS_SPIKE_HOST[0]) {
        // A real SIP-over-TLS task would need about this much stack for the handshake too.
        xTaskCreate(tls_task, "tls_spike", 8192, NULL, 3, NULL);
    } else {
        ESP_LOGW(TAG, "TLS spike on, but no host set (menuconfig -> ChalkPhone -> Spikes)");
    }
#endif
}

void spike_network(bool up)
{
    s_net = up;
}
