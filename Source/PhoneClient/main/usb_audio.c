#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb/usb_host.h"
#include "usb/uac_host.h"
#include "usb_audio.h"

static const char *TAG = "usb_audio";

#define MIC_FRAME_BYTES     (USB_AUDIO_FRAME * 2)       // mono, 16-bit
#define MIC_MAX_CH          2                           // a stereo mic is mixed down to mono
#define SPK_FRAME_BYTES     (USB_AUDIO_FRAME * 2 * 2)   // stereo, 16-bit
#define MIC_VOLUME          80
#define WD_SILENT_MS        2000    // no mic data this long: restart the stream
#define WD_REPORT_EVERY_MS  60000   // still dead after the reset: log the replug hint this often
#define PORT_OFF_MS         1000
#define ENUM_TIMEOUT_MS     5000    // attached this long without mic + earpiece open: re-enumerate
#define ENUM_RETRIES        3

typedef struct {
    uint8_t addr;
    uint8_t iface_num;
    uac_host_driver_event_t event;
    uac_host_device_handle_t gone;      // non-NULL: this stream disconnected, close it
    bool recycle;                       // watchdog: power-cycle the root port
} uac_evt_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_host_up;
static SemaphoreHandle_t s_lock;        // guards s_mic / s_spk against close while in use
static uac_host_device_handle_t s_mic, s_spk;
static int s_volume;
static int s_mic_ch = 1;                // the mic stream's channel count

static int64_t s_mic_good_ms;           // last time a full mic frame arrived (or the watchdog acted)
static int s_wd_stage;                  // 0 ok, 1 stream restarted, 2 port recycled, 3 gave up

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// Verifies: DS-PHN-001 (usb-handset) [FR-PHN-001, FR-PHN-002] (host on the S3's own port; custom FIFO split for 384/208 B endpoints)
static void usb_lib_task(void *arg)
{
    /*
     * Custom split of the S3's 200-line (800 B) USB FIFO. None of the Kconfig
     * presets fit this handset: speaker ISO OUT MPS is 384 B, mic ISO IN is 208 B.
     *   RX   72 lines -> IN MPS limit (72-2)*4 = 280 B  (mic 208, HID 16)
     *   PTX  96 lines -> periodic OUT limit 384 B       (speaker 384)
     *   NPTX 32 lines -> control/bulk OUT limit 128 B   (EP0 is 64 B)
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
    xSemaphoreGive(s_host_up);
    while (true) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

static void uac_device_cb(uac_host_device_handle_t handle, const uac_host_device_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
        // Don't close from inside the driver callback; hand it to uac_task.
        uac_evt_t evt = { .gone = handle };
        xQueueSend(s_q, &evt, 0);
    }
}

static void uac_driver_cb(uint8_t addr, uint8_t iface_num, const uac_host_driver_event_t event, void *arg)
{
    uac_evt_t evt = { .addr = addr, .iface_num = iface_num, .event = event };
    xQueueSend(s_q, &evt, 0);
}

static esp_err_t start_stream(uac_host_device_handle_t h, bool is_mic)
{
    /*
     * Want 16-bit at USB_AUDIO_FS: a stereo earpiece; a mono or stereo mic. Handsets list the
     * formats in different orders (the 0b23 offers 24-bit first), so look through every alt setting;
     * uac_host_device_start then picks the alt that matches.
     */
    uac_host_dev_info_t info;
    esp_err_t err = uac_host_get_device_info(h, &info);
    if (err != ESP_OK) {
        return err;
    }
    int channels = 0;
    for (int i = 1; i <= info.iface_alt_num && !channels; i++) {
        uac_host_dev_alt_param_t alt;
        if (uac_host_get_device_alt_param(h, i, &alt) == ESP_OK && alt.bit_resolution == 16 &&
            (is_mic ? alt.channels >= 1 && alt.channels <= MIC_MAX_CH : alt.channels == 2)) {
            channels = alt.channels;
            ESP_LOGI(TAG, "%s: alt %d of %d: %d ch, 16-bit, %s %lu-%lu Hz", is_mic ? "Mic" : "Earpiece", i,
                     info.iface_alt_num, alt.channels, alt.sample_freq_type ? "rates" : "range",
                     (unsigned long)alt.sample_freq[0],
                     (unsigned long)(alt.sample_freq_type ? alt.sample_freq[alt.sample_freq_type > UAC_FREQ_NUM_MAX
                                                                       ? UAC_FREQ_NUM_MAX - 1 : alt.sample_freq_type - 1]
                                                          : alt.sample_freq_upper));
        }
    }
    if (!channels) {
        ESP_LOGE(TAG, "%s: no 16-bit %s format", is_mic ? "Mic" : "Earpiece", is_mic ? "mono/stereo" : "stereo");
        uac_host_printf_device_param(h);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (is_mic) {
        s_mic_ch = channels;
    }
    const uac_host_stream_config_t stm = {
        .channels = channels,
        .bit_resolution = 16,
        .sample_freq = USB_AUDIO_FS,
    };
    err = uac_host_device_start(h, &stm);
    if (err != ESP_OK) {
        return err;
    }
    // Windows unmutes both feature units on connect; do the same.
    uac_host_device_set_mute(h, false);
    uac_host_device_set_volume(h, is_mic ? MIC_VOLUME : s_volume);
    return ESP_OK;
}

// Verifies: DS-PHN-001 (usb-handset) [FR-PHN-001] (any alt setting with 16-bit samples; stereo mic mixed to mono)
static uac_host_device_handle_t open_stream(const uac_evt_t *evt, bool is_mic)
{
    const uac_host_device_config_t dev_cfg = {
        .addr = evt->addr,
        .iface_num = evt->iface_num,
        .buffer_size = is_mic ? MIC_FRAME_BYTES * MIC_MAX_CH * 5 : SPK_FRAME_BYTES * 4,
        .buffer_threshold = is_mic ? MIC_FRAME_BYTES : SPK_FRAME_BYTES,
        .callback = uac_device_cb,
    };
    uac_host_device_handle_t h;
    if (uac_host_device_open(&dev_cfg, &h) != ESP_OK) {
        ESP_LOGE(TAG, "Open %s failed", is_mic ? "mic" : "earpiece");
        return NULL;
    }
    uac_host_dev_info_t info;
    if (uac_host_get_device_info(h, &info) == ESP_OK) {
        ESP_LOGI(TAG, "%s: handset %04x:%04x", is_mic ? "Mic" : "Earpiece", info.VID, info.PID);
    }
    esp_err_t err = start_stream(h, is_mic);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Start %s failed: %s", is_mic ? "mic" : "earpiece", esp_err_to_name(err));
        uac_host_device_close(h);
        return NULL;
    }
    ESP_LOGI(TAG, "%s ready%s", is_mic ? "Mic" : "Earpiece", is_mic && s_mic_ch == 2 ? " (stereo, mixed to mono)" : "");
    return h;
}

static void uac_task(void *arg)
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
    ESP_LOGI(TAG, "USB host ready, waiting for the handset");

    int64_t power_on_at = -1;
    int64_t half_up_since = -1;     // a device is attached but the audio isn't fully open
    int enum_retries = 0;
    uac_evt_t evt;
    while (true) {
        TickType_t wait = pdMS_TO_TICKS(power_on_at < 0 ? 500 : 100);
        if (xQueueReceive(s_q, &evt, wait)) {
            if (evt.recycle) {
                ESP_LOGW(TAG, "Watchdog: power-cycling the USB port to reset the handset");
                usb_host_lib_set_root_port_power(false);
                power_on_at = now_ms() + PORT_OFF_MS;
            } else if (evt.gone) {
                ESP_LOGW(TAG, "%s disconnected", evt.gone == s_mic ? "Mic" : "Earpiece");
                xSemaphoreTake(s_lock, portMAX_DELAY);
                if (evt.gone == s_mic) {
                    s_mic = NULL;
                } else if (evt.gone == s_spk) {
                    s_spk = NULL;
                }
                xSemaphoreGive(s_lock);
                uac_host_device_close(evt.gone);
            } else if (evt.event == UAC_HOST_DRIVER_EVENT_RX_CONNECTED && !s_mic) {
                uac_host_device_handle_t h = open_stream(&evt, true);
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_mic = h;
                s_mic_good_ms = now_ms();
                xSemaphoreGive(s_lock);
            } else if (evt.event == UAC_HOST_DRIVER_EVENT_TX_CONNECTED && !s_spk) {
                uac_host_device_handle_t h = open_stream(&evt, false);
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_spk = h;
                xSemaphoreGive(s_lock);
            }
        }
        /*
         * Enumeration watchdog. After the ESP resets while the handset keeps its power, the
         * handset sometimes enumerates half-broken ("No endpoint descriptor found"): attached,
         * but no audio interfaces. A port power-cycle makes it enumerate again.
         */
        int n_dev = 0;
        uint8_t addrs[4];
        usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n_dev);
        if (n_dev == 0 || (s_mic && s_spk) || power_on_at >= 0) {
            half_up_since = -1;
            if (s_mic && s_spk) {
                enum_retries = 0;
            }
        } else if (half_up_since < 0) {
            half_up_since = now_ms();
        } else if (now_ms() - half_up_since >= ENUM_TIMEOUT_MS && enum_retries < ENUM_RETRIES) {
            enum_retries++;
            ESP_LOGW(TAG, "Handset attached but its audio didn't come up: power-cycling the USB port (try %d of %d)",
                     enum_retries, ENUM_RETRIES);
            usb_host_lib_set_root_port_power(false);
            power_on_at = now_ms() + PORT_OFF_MS;
            half_up_since = -1;
        }

        if (power_on_at >= 0 && now_ms() >= power_on_at) {
            power_on_at = -1;
            usb_host_lib_set_root_port_power(true);
        }
    }
}

void usb_audio_start(int volume_pct)
{
    s_volume = volume_pct;
    s_q = xQueueCreate(8, sizeof(uac_evt_t));
    s_lock = xSemaphoreCreateMutex();
    s_host_up = xSemaphoreCreateBinary();

    TaskHandle_t uac;
    xTaskCreatePinnedToCore(uac_task, "uac", 4096, NULL, 4, &uac, 0);
    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, uac, 5, NULL, 0);
    xSemaphoreTake(s_host_up, portMAX_DELAY);       // host library installed
}

bool usb_audio_ready(void)
{
    return s_mic && s_spk;
}

/* Called with s_lock held, after a failed read. */
// Verifies: DS-PHN-001 (usb-handset) [FR-PHN-003] (silent mic: restart stream, then power-cycle the port)
static void mic_watchdog(void)
{
    int64_t now = now_ms();
    int64_t silent = now - s_mic_good_ms;
    if (s_wd_stage == 0 && silent >= WD_SILENT_MS) {
        ESP_LOGW(TAG, "Watchdog: no mic data for %lld ms, restarting the mic stream", silent);
        uac_host_device_stop(s_mic);
        esp_err_t err = start_stream(s_mic, true);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Mic restart failed: %s", esp_err_to_name(err));
        }
        s_wd_stage = 1;
        s_mic_good_ms = now;
    } else if (s_wd_stage == 1 && silent >= WD_SILENT_MS) {
        uac_evt_t evt = { .recycle = true };
        xQueueSend(s_q, &evt, 0);
        s_wd_stage = 2;
        s_mic_good_ms = now;
    } else if (s_wd_stage >= 2 && silent >= WD_REPORT_EVERY_MS) {
        // A bus reset doesn't clear this state; only removing the handset's power does. Until the
        // board can switch VBUS itself, say so and leave the rest of the handset (earpiece, buttons) alone.
        ESP_LOGE(TAG, "Watchdog: mic still silent after a USB reset. Unplug and replug the handset.");
        s_wd_stage = 3;
        s_mic_good_ms = now;
    }
}

bool usb_audio_read_mic(int16_t *mono, int timeout_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_mic) {
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));      // keep the caller's pace without a handset
        return false;
    }
    static int16_t raw[USB_AUDIO_FRAME * MIC_MAX_CH];
    uint32_t want = MIC_FRAME_BYTES * s_mic_ch, got = 0;
    esp_err_t err = uac_host_device_read(s_mic, (uint8_t *)raw, want, &got, pdMS_TO_TICKS(timeout_ms));
    bool ok = err == ESP_OK && got == want;
    if (ok && s_mic_ch == 2) {
        for (int i = 0; i < USB_AUDIO_FRAME; i++) {     // the 0b23 sends the same mic on both channels
            mono[i] = (int16_t)((raw[2 * i] + raw[2 * i + 1]) / 2);
        }
    } else if (ok) {
        memcpy(mono, raw, MIC_FRAME_BYTES);
    }
    if (ok) {
        if (s_wd_stage) {
            ESP_LOGI(TAG, "Watchdog: mic data is flowing again");
        }
        s_mic_good_ms = now_ms();
        s_wd_stage = 0;
    } else {
        mic_watchdog();
    }
    xSemaphoreGive(s_lock);
    return ok;
}

void usb_audio_write_spk(const int16_t *mono)
{
    static int16_t stereo[USB_AUDIO_FRAME * 2];
    for (int i = 0; i < USB_AUDIO_FRAME; i++) {
        stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_spk) {
        uac_host_device_write(s_spk, (uint8_t *)stereo, SPK_FRAME_BYTES, pdMS_TO_TICKS(20));
    }
    xSemaphoreGive(s_lock);
}

void usb_audio_set_volume(int pct)
{
    s_volume = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_spk) {
        uac_host_device_set_volume(s_spk, s_volume);
    }
    xSemaphoreGive(s_lock);
}

