#include <stdbool.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb/usb_host.h"
#include "buttons.h"

static const char *TAG = "buttons";

#define PAGE_CONSUMER   0x0C
#define PAGE_TELEPHONY  0x0B
#define MAX_LOCS        8
#define BOOT_GPIO       GPIO_NUM_0
#define POLL_MS         20
#define RETRY_FIRST_MS  200         // after a failed read
#define RETRY_MS        1000        // while the endpoint keeps refusing

static button_cb_t s_cb;
static usb_host_client_handle_t s_client;

static struct {
    uint8_t pending[4];             // new device addresses, queued by the event callback
    int num_pending;
    usb_device_handle_t dev;        // the handset (NULL: none)
    int iface;
    uint8_t ep;
    uint16_t mps;
    uint16_t report_desc_len;
    usb_transfer_t *ctrl;           // GET_DESCRIPTOR(report), sent before the interrupt reads
    bool start_reads;               // set by its callback
    usb_transfer_t *xfer;
    bool xfer_busy;
    int64_t retry_at;               // a read failed: clear the endpoint and read again at this time (0: no)
    bool gone;
    uint8_t prev;                   // last button state (BIT_*), for edge detection
} s;

/* Where each button sits in the handset's input reports, from its HID report descriptor. */
enum { BIT_PHONE = 1, BIT_UP = 2, BIT_DOWN = 4 };
typedef struct {
    uint8_t button;                 // BIT_*
    uint8_t report_id;              // 0: the device doesn't use report IDs
    uint16_t bit;                   // bit offset in the report as received (after the ID byte, if any)
} btn_loc_t;
static btn_loc_t s_locs[MAX_LOCS];
static int s_num_locs;
static bool s_boot_button;           // GPIO0 is the BOOT button (not part of the keypad)

/* Long press, across the handset button and BOOT. */
static bool s_handset_phone_down, s_boot_down, s_long_fired;
static int64_t s_phone_down_at;

static void phone_edge(bool handset, bool down)
{
    bool was_down = s_handset_phone_down || s_boot_down;
    if (handset) {
        s_handset_phone_down = down;
    } else {
        s_boot_down = down;
    }
    if (down && !was_down) {
        s_phone_down_at = esp_timer_get_time();
        s_long_fired = false;
        s_cb(BTN_PHONE);
    }
}

static void intr_cb(usb_transfer_t *t)
{
    s.xfer_busy = false;
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
        if (!s.gone && t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED) {
            // A bus error (seen once, just after plugging in a handset) halts the pipe; without a retry
            // the buttons stay dead until the handset is replugged.
            ESP_LOGW(TAG, "Interrupt transfer ended: status %d; reading again shortly", t->status);
            s.retry_at = esp_timer_get_time() + RETRY_FIRST_MS * 1000LL;
        }
        return;
    }
    int len = t->actual_num_bytes;
    if (len >= 1) {
        const uint8_t *buf = t->data_buffer;
        // Raw reports, only when they change (held buttons repeat): what a new handset's buttons send.
        static uint8_t last[16];
        static int last_len;
        if (len != last_len || memcmp(buf, last, len < (int)sizeof(last) ? len : (int)sizeof(last)) != 0) {
            ESP_LOGI(TAG, "Report:");
            ESP_LOG_BUFFER_HEX(TAG, buf, len);
            last_len = len;
            memcpy(last, buf, len < (int)sizeof(last) ? len : (int)sizeof(last));
        }
        // Buttons in another report keep their state: only those this report carries change.
        uint8_t carried = 0, now = 0;
        for (int i = 0; i < s_num_locs; i++) {
            const btn_loc_t *l = &s_locs[i];
            if ((l->report_id && buf[0] != l->report_id) || l->bit / 8 >= len) {
                continue;
            }
            carried |= l->button;
            if (buf[l->bit / 8] & (1 << (l->bit % 8))) {
                now |= l->button;
            }
        }
        uint8_t r = (s.prev & ~carried) | now;
        uint8_t pressed = r & ~s.prev;
        uint8_t released = s.prev & ~r;
        s.prev = r;
        if (pressed & BIT_PHONE) {
            phone_edge(true, true);
        } else if (released & BIT_PHONE) {
            phone_edge(true, false);
        }
        if (pressed & BIT_UP) {
            s_cb(BTN_VOL_UP);
        }
        if (pressed & BIT_DOWN) {
            s_cb(BTN_VOL_DOWN);
        }
    }
    if (!s.gone && usb_host_transfer_submit(t) == ESP_OK) {
        s.xfer_busy = true;
    }
}

/* Find the HID interface and its interrupt IN endpoint. */
static bool find_hid(const usb_config_desc_t *cfg)
{
    const uint8_t *d = (const uint8_t *)cfg;
    int cls = -1, iface = -1;
    for (int off = 0; off + 2 <= cfg->wTotalLength;) {
        const uint8_t *x = d + off;
        if (x[0] < 2 || off + x[0] > cfg->wTotalLength) {
            break;
        }
        if (x[1] == USB_B_DESCRIPTOR_TYPE_INTERFACE && x[0] >= 9) {
            iface = x[2];
            cls = x[5];
        } else if (x[1] == 0x21 && x[0] >= 9 && cls == USB_CLASS_HID) {
            s.report_desc_len = x[7] | (x[8] << 8);     // HID descriptor: report descriptor length
        } else if (x[1] == USB_B_DESCRIPTOR_TYPE_ENDPOINT && x[0] >= 7 && cls == USB_CLASS_HID &&
                   (x[2] & 0x80) && (x[3] & 0x03) == USB_BM_ATTRIBUTES_XFER_INT) {
            s.iface = iface;
            s.ep = x[2];
            s.mps = x[4] | (x[5] << 8);
            return true;
        }
        off += x[0];
    }
    return false;
}

static uint8_t button_for(uint16_t page, uint16_t usage)
{
    if (page == PAGE_CONSUMER) {
        return usage == 0xCD ? BIT_PHONE : usage == 0xE9 ? BIT_UP : usage == 0xEA ? BIT_DOWN : 0;
    }
    if (page == PAGE_TELEPHONY) {
        return usage == 0x20 || usage == 0x21 ? BIT_PHONE : 0;     // hook switch, flash
    }
    return 0;
}

/*
 * Find the phone / + / - bits in the input reports. Just enough of a HID report descriptor
 * parser for button handsets: variable inputs with Usage or Usage Minimum/Maximum; arrays and
 * the rest are skipped over by size. Usages may carry their page in the top 16 bits.
 */
// Verifies: DS-PHN-001 (usb-handset) [FR-PHN-001] (button layout from the HID report descriptor; 0B21 fallback)
static void parse_report_descriptor(const uint8_t *d, int n)
{
    uint32_t page = 0, size = 0, count = 0, usage_min = 0, usage_max = 0;
    uint32_t usages[16];
    int num_usages = 0;
    uint8_t id = 0;
    struct { uint8_t id; uint16_t bits; } offs[8] = {0};   // input bit offset per report ID
    int num_offs = 0;
    s_num_locs = 0;

    for (int i = 0; i < n;) {
        uint8_t b = d[i];
        if (b == 0xFE) {                    // long item
            i += 3 + (i + 1 < n ? d[i + 1] : 0);
            continue;
        }
        int len = (b & 3) == 3 ? 4 : (b & 3);
        if (i + 1 + len > n) {
            break;
        }
        uint32_t v = 0;
        for (int k = 0; k < len; k++) {
            v |= (uint32_t)d[i + 1 + k] << (8 * k);
        }
        i += 1 + len;
        if ((b & 0xFC) == 0x80) {                           // Input
            int o = 0;
            while (o < num_offs && offs[o].id != id) {
                o++;
            }
            if (o == num_offs && num_offs < 8) {
                offs[num_offs++] = (typeof(offs[0])){ .id = id, .bits = id ? 8 : 0 };
            }
            if (o < 8) {
                bool variable = (v & 0x01) == 0 && (v & 0x02);
                for (uint32_t k = 0; variable && k < count; k++) {
                    uint32_t u = num_usages ? usages[k < (uint32_t)num_usages ? k : (uint32_t)num_usages - 1]
                                            : (usage_min && usage_min + k <= usage_max ? usage_min + k : 0);
                    uint8_t btn = size == 1 ? button_for(u >> 16, u & 0xFFFF) : 0;
                    if (btn && s_num_locs < MAX_LOCS) {
                        s_locs[s_num_locs++] = (btn_loc_t){ .button = btn, .report_id = id,
                                                            .bit = offs[o].bits + k * size };
                    }
                }
                offs[o].bits += size * count;
            }
        }
        switch (b & 0xFC) {
        case 0x04: page = v; break;                         // Usage Page
        case 0x74: size = v; break;                         // Report Size
        case 0x94: count = v; break;                        // Report Count
        case 0x84: id = v; break;                           // Report ID
        case 0x08:                                          // Usage
            if (num_usages < 16) {
                usages[num_usages++] = len == 4 ? v : (page << 16) | v;
            }
            break;
        case 0x18: usage_min = len == 4 ? v : (page << 16) | v; break;
        case 0x28: usage_max = len == 4 ? v : (page << 16) | v; break;
        case 0x80: case 0x90: case 0xB0: case 0xA0: case 0xC0:   // main items clear the local items
            num_usages = 0;
            usage_min = usage_max = 0;
            break;
        default:
            break;
        }
    }

    if (s_num_locs == 0) {
        // The first handset's layout, in case a descriptor can't be read or parsed: one byte, no ID.
        s_locs[0] = (btn_loc_t){ BIT_PHONE, 0, 4 };
        s_locs[1] = (btn_loc_t){ BIT_UP, 0, 6 };
        s_locs[2] = (btn_loc_t){ BIT_DOWN, 0, 7 };
        s_num_locs = 3;
        ESP_LOGW(TAG, "No buttons found in the report descriptor; using the AB13X layout");
    }
    for (int k = 0; k < s_num_locs; k++) {
        ESP_LOGI(TAG, "Button %s: report %u, bit %u",
                 s_locs[k].button == BIT_PHONE ? "phone" : s_locs[k].button == BIT_UP ? "+" : "-",
                 s_locs[k].report_id, s_locs[k].bit);
    }
}

static void ctrl_cb(usb_transfer_t *t)
{
    ESP_LOGI(TAG, "HID report descriptor: status %d, %d bytes", t->status,
             t->actual_num_bytes - (int)sizeof(usb_setup_packet_t));
    int n = t->actual_num_bytes - (int)sizeof(usb_setup_packet_t);
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        ESP_LOG_BUFFER_HEX(TAG, t->data_buffer + sizeof(usb_setup_packet_t), n);
    }
    parse_report_descriptor(t->status == USB_TRANSFER_STATUS_COMPLETED ? t->data_buffer + sizeof(usb_setup_packet_t)
                                                                        : NULL, t->status == USB_TRANSFER_STATUS_COMPLETED ? n : 0);
    s.start_reads = true;
}

/*
 * Read the HID report descriptor first, as Windows does and as the probe (whose reads worked)
 * did: some HID firmware only starts reporting once the host has read it.
 */
static esp_err_t request_report_descriptor(void)
{
    uint16_t len = s.report_desc_len ? s.report_desc_len : 64;
    esp_err_t err = usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + len, 0, &s.ctrl);
    if (err != ESP_OK) {
        return err;
    }
    usb_setup_packet_t *setup = (usb_setup_packet_t *)s.ctrl->data_buffer;
    setup->bmRequestType = USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_STANDARD |
                           USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
    setup->bRequest = USB_B_REQUEST_GET_DESCRIPTOR;
    setup->wValue = 0x22 << 8;      // HID report descriptor
    setup->wIndex = s.iface;
    setup->wLength = len;
    s.ctrl->num_bytes = sizeof(usb_setup_packet_t) + len;
    s.ctrl->device_handle = s.dev;
    s.ctrl->bEndpointAddress = 0;
    s.ctrl->callback = ctrl_cb;
    return usb_host_transfer_submit_control(s_client, s.ctrl);
}

static void start_reads(void)
{
    s.start_reads = false;
    esp_err_t err = usb_host_transfer_submit(s.xfer);
    s.xfer_busy = err == ESP_OK;
    ESP_LOGI(TAG, "Handset buttons on EP 0x%02X (MPS %u): %s", s.ep, s.mps, esp_err_to_name(err));
}

/* After a failed read: halt -> flush -> clear is the sequence that re-arms a halted pipe. */
static void retry_reads(void)
{
    s.retry_at = 0;
    s.prev = 0;
    phone_edge(true, false);        // a press in progress is lost with the failed transfer
    usb_host_endpoint_halt(s.dev, s.ep);
    usb_host_endpoint_flush(s.dev, s.ep);
    esp_err_t err = usb_host_endpoint_clear(s.dev, s.ep);
    if (err == ESP_OK) {
        err = usb_host_transfer_submit(s.xfer);
    }
    s.xfer_busy = err == ESP_OK;
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Handset buttons reading again");
    } else {
        ESP_LOGW(TAG, "Handset buttons: retry failed (%s)", esp_err_to_name(err));
        s.retry_at = esp_timer_get_time() + RETRY_MS * 1000LL;
    }
}

static void open_device(uint8_t addr)
{
    usb_device_handle_t dev;
    if (s.dev || usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
        return;
    }
    const usb_config_desc_t *cfg;
    if (usb_host_get_active_config_descriptor(dev, &cfg) != ESP_OK || !find_hid(cfg)) {
        usb_host_device_close(s_client, dev);       // not ours (no HID buttons)
        return;
    }
    esp_err_t err = usb_host_interface_claim(s_client, dev, s.iface, 0);
    if (err == ESP_OK) {
        err = usb_host_transfer_alloc(s.mps, 0, &s.xfer);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Can't claim HID interface %d: %s", s.iface, esp_err_to_name(err));
        usb_host_interface_release(s_client, dev, s.iface);
        usb_host_device_close(s_client, dev);
        return;
    }
    s.dev = dev;
    s.gone = false;
    s.retry_at = 0;
    s.prev = 0;
    s.xfer->device_handle = dev;
    s.xfer->bEndpointAddress = s.ep;
    s.xfer->num_bytes = s.mps;
    s.xfer->callback = intr_cb;
    if (request_report_descriptor() != ESP_OK) {
        ESP_LOGW(TAG, "Report descriptor request failed; reading buttons anyway");
        parse_report_descriptor(NULL, 0);
        start_reads();
    }
}

static void close_device(void)
{
    if (s.xfer_busy) {
        // Normally already completed with NO_DEVICE; make sure before releasing the interface.
        usb_host_endpoint_halt(s.dev, s.ep);
        usb_host_endpoint_flush(s.dev, s.ep);
        return;     // its callback clears xfer_busy; finish on the next pass
    }
    usb_host_interface_release(s_client, s.dev, s.iface);
    usb_host_transfer_free(s.xfer);
    if (s.ctrl) {
        usb_host_transfer_free(s.ctrl);
        s.ctrl = NULL;
    }
    usb_host_device_close(s_client, s.dev);
    s.xfer = NULL;
    s.dev = NULL;
    s.gone = false;
    s.retry_at = 0;
    s_handset_phone_down = false;
    ESP_LOGW(TAG, "Handset buttons disconnected");
}

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (s.num_pending < (int)sizeof(s.pending)) {
            s.pending[s.num_pending++] = msg->new_dev.address;
        }
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE && msg->dev_gone.dev_hdl == s.dev) {
        s.gone = true;
    }
}

static void buttons_task(void *arg)
{
    int boot_prev = 1, boot_stable = 1;
    while (true) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(POLL_MS));
        for (int i = 0; i < s.num_pending; i++) {
            open_device(s.pending[i]);
        }
        s.num_pending = 0;
        if (s.start_reads && s.dev && !s.gone) {
            start_reads();
        }
        if (s.retry_at && s.dev && !s.gone && !s.xfer_busy && esp_timer_get_time() >= s.retry_at) {
            retry_reads();
        }
        if (s.gone && s.dev) {
            close_device();
        }

        // BOOT button: two equal reads in a row (20 ms apart) count as a debounced level.
        if (s_boot_button) {
            int level = gpio_get_level(BOOT_GPIO);
            if (level == boot_prev && level != boot_stable) {
                boot_stable = level;
                phone_edge(false, level == 0);
            }
            boot_prev = level;
        }

        if ((s_handset_phone_down || s_boot_down) && !s_long_fired &&
            esp_timer_get_time() - s_phone_down_at >= BUTTONS_LONG_MS * 1000LL) {
            s_long_fired = true;
            s_cb(BTN_PHONE_LONG);
        }
    }
}

void buttons_start(button_cb_t cb, bool boot_button)
{
    s_cb = cb;
    s_boot_button = boot_button;
    if (boot_button) {
        const gpio_config_t io = {
            .pin_bit_mask = 1ULL << BOOT_GPIO,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&io);
    }

    const usb_host_client_config_t cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = { .client_event_callback = client_event_cb },
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cfg, &s_client));
    // NEW_DEV only reaches clients registered before enumeration; pick up a handset already there.
    int n = 0;
    usb_host_device_addr_list_fill(sizeof(s.pending), s.pending, &n);
    s.num_pending = n;
    xTaskCreatePinnedToCore(buttons_task, "buttons", 4096, NULL, 4, NULL, 0);
}
