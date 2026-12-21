/*
 * ChalkPhone USB probe
 *
 * Runs the ESP32-S3's native USB port as a host, waits for the handset,
 * and prints over the UART console:
 *   - device + full configuration descriptor (raw hex and decoded)
 *   - UAC1 audio terminals and supported sample rates per streaming alt setting
 *   - the HID report descriptor, decoded to "which bit is which usage"
 */
#include <stdio.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_intr_alloc.h"
#include "usb/usb_host.h"
#include "usb/usb_helpers.h"

#define NO_DEVICE_HINT_MS 10000

typedef struct {
    usb_host_client_handle_t client;
    usb_device_handle_t dev;    // the device being probed (not hubs)
    uint8_t pending[4];         // new device addresses queued by the callback
    int num_pending;
    usb_device_handle_t gone;   // set by callback
    bool seen_device;
    int hid_iface;              // -1 = no HID interface found
    uint16_t hid_report_len;
    bool hid_requested;
    usb_transfer_t *xfer;
    uint8_t hid_ep;             // HID interrupt IN endpoint (0 = none)
    uint16_t hid_mps;
    bool start_intr;            // descriptor dump done: start raw interrupt reads
    bool intr_running;
    usb_transfer_t *intr_xfer;
    volatile uint32_t intr_done, intr_bytes;
} probe_t;

static uint32_t rd24(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16);
}

static void hexdump(const uint8_t *d, int n)
{
    for (int i = 0; i < n; i++) {
        printf("%02X%s", d[i], (i % 16 == 15 || i == n - 1) ? "\n" : " ");
    }
}

static const char *terminal_name(uint16_t t)
{
    switch (t) {
    case 0x0101: return "USB streaming";
    case 0x0201: return "Microphone";
    case 0x0204: return "Headset mic";
    case 0x0301: return "Speaker";
    case 0x0302: return "Headphones";
    case 0x0402: return "Headset";
    case 0x0403: return "Handset";
    default:     return "other";
    }
}

static void decode_config(probe_t *p, const usb_config_desc_t *cfg)
{
    const uint8_t *d = (const uint8_t *)cfg;
    int total = cfg->wTotalLength;
    int cls = -1, sub = -1, iface = -1;

    printf("\n--- Decoded configuration ---\n");
    for (int off = 0; off + 2 <= total;) {
        const uint8_t *x = d + off;
        uint8_t len = x[0], type = x[1];
        if (len < 2 || off + len > total) {
            break;
        }

        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE && len >= 9) {
            iface = x[2];
            cls = x[5];
            sub = x[6];
            printf("Interface %d alt %d: class 0x%02X subclass 0x%02X protocol 0x%02X, %d endpoint(s)\n",
                   x[2], x[3], cls, sub, x[7], x[4]);
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && len >= 7) {
            printf("  Endpoint 0x%02X %-3s attrs 0x%02X maxpacket %d interval %d\n",
                   x[2], (x[2] & 0x80) ? "IN" : "OUT", x[3], x[4] | (x[5] << 8), x[6]);
            if (cls == 0x03 && (x[2] & 0x80) && (x[3] & 0x03) == 0x03) {
                p->hid_ep = x[2];
                p->hid_mps = x[4] | (x[5] << 8);
            }
        } else if (type == 0x24 && cls == 0x01 && sub == 0x01) {
            // UAC1 AudioControl class-specific descriptors
            if (x[2] == 0x02 && len >= 12) {
                printf("  Input terminal %d: %s (0x%04X), %d ch\n", x[3], terminal_name(x[4] | (x[5] << 8)),
                       x[4] | (x[5] << 8), x[7]);
            } else if (x[2] == 0x03 && len >= 9) {
                printf("  Output terminal %d: %s (0x%04X), source %d\n", x[3], terminal_name(x[4] | (x[5] << 8)),
                       x[4] | (x[5] << 8), x[7]);
            } else if (x[2] == 0x06 && len >= 7) {
                printf("  Feature unit %d: source %d, master controls 0x%02X (bit0 mute, bit1 volume)\n",
                       x[3], x[4], x[6]);
            }
        } else if (type == 0x24 && cls == 0x01 && sub == 0x02) {
            // UAC1 AudioStreaming class-specific descriptors
            if (x[2] == 0x01 && len >= 7) {
                printf("  Stream: terminal link %d, format tag 0x%04X\n", x[3], x[5] | (x[6] << 8));
            } else if (x[2] == 0x02 && len >= 8) {
                printf("  Format type %d: %d ch, %d-byte subframe, %d-bit\n", x[3], x[4], x[5], x[6]);
                if (x[7] == 0 && len >= 14) {
                    printf("  Sample rate: continuous %lu..%lu Hz\n",
                           (unsigned long)rd24(x + 8), (unsigned long)rd24(x + 11));
                }
                for (int i = 0; i < x[7] && 8 + 3 * i + 3 <= len; i++) {
                    printf("  Sample rate: %lu Hz\n", (unsigned long)rd24(x + 8 + 3 * i));
                }
            }
        } else if (type == 0x21 && cls == 0x03 && len >= 9) {
            p->hid_iface = iface;
            p->hid_report_len = x[7] | (x[8] << 8);
            printf("  HID descriptor: report descriptor is %d bytes\n", p->hid_report_len);
        }
        off += len;
    }
}

/* Walk a HID report descriptor and print which input bit carries which usage. */
static void decode_hid(const uint8_t *r, int n)
{
    uint32_t page = 0, rsize = 0, rcount = 0, umin = 0, umax = 0;
    uint32_t usages[32];
    int nu = 0, bit = 0, report_id = 0;
    bool range = false;

    printf("\n--- Decoded HID input report ---\n");
    printf("(byte 0 = first data byte; Windows shows a 0x00 report ID in front of it)\n");
    for (int i = 0; i < n;) {
        uint8_t pfx = r[i];
        if (pfx == 0xFE) {      // long item, skip
            i += (i + 1 < n) ? 3 + r[i + 1] : n;
            continue;
        }
        int sz = (pfx & 3) == 3 ? 4 : (pfx & 3);
        if (i + 1 + sz > n) {
            break;
        }
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) {
            v |= (uint32_t)r[i + 1 + k] << (8 * k);
        }

        switch (pfx & 0xFC) {
        case 0x04: page = v; break;                         // Usage Page
        case 0x74: rsize = v; break;                        // Report Size
        case 0x94: rcount = v; break;                       // Report Count
        case 0x84: report_id = v; bit = 0; break;           // Report ID
        case 0x08: if (nu < 32) usages[nu++] = v; break;    // Usage
        case 0x18: umin = v; range = true; break;           // Usage Minimum
        case 0x28: umax = v; break;                         // Usage Maximum
        case 0x80:                                          // Input
            if (v & 1) {
                printf("  report %d byte %d bit %d..: %lu bit(s) padding\n",
                       report_id, bit / 8, bit % 8, (unsigned long)(rsize * rcount));
                bit += rsize * rcount;
            } else {
                for (uint32_t f = 0; f < rcount; f++) {
                    uint32_t u = range ? umin + f : (nu ? usages[f < (uint32_t)nu ? f : (uint32_t)nu - 1] : 0);
                    if (range && u > umax) {
                        u = umax;
                    }
                    printf("  report %d byte %d bit %d: page 0x%04lX usage 0x%04lX%s\n", report_id, bit / 8,
                           bit % 8, (unsigned long)page, (unsigned long)u, (v & 2) ? "" : " (array)");
                    bit += rsize;
                }
            }
            nu = 0;
            range = false;
            break;
        case 0x90: case 0xB0: case 0xA0: case 0xC0:         // Output, Feature, Collection, End
            nu = 0;
            range = false;
            break;
        default:
            break;
        }
        i += 1 + sz;
    }
}

static void hid_report_cb(usb_transfer_t *t)
{
    int n = t->actual_num_bytes - (int)sizeof(usb_setup_packet_t);
    if (t->status != USB_TRANSFER_STATUS_COMPLETED || n <= 0) {
        printf("HID report descriptor request failed (status %d)\n", t->status);
        return;
    }
    const uint8_t *r = t->data_buffer + sizeof(usb_setup_packet_t);
    printf("\n--- HID report descriptor (%d bytes) ---\n", n);
    hexdump(r, n);
    decode_hid(r, n);
    printf("\n=== Probe complete ===\n");
    ((probe_t *)t->context)->start_intr = true;
}

/* Raw HID interrupt IN reads, bypassing the usb_host_hid driver. Prints every completion. */
static void intr_cb(usb_transfer_t *t)
{
    probe_t *p = t->context;
    p->intr_done++;
    p->intr_bytes += t->actual_num_bytes;
    printf("INTR status %d, %d byte(s):", t->status, t->actual_num_bytes);
    for (int i = 0; i < t->actual_num_bytes; i++) {
        printf(" %02X", t->data_buffer[i]);
    }
    printf("\n");
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && p->intr_running) {
        usb_host_transfer_submit(t);
    }
}

static void start_intr_reads(probe_t *p)
{
    p->start_intr = false;
    if (!p->hid_ep) {
        printf("No HID interrupt IN endpoint\n");
        return;
    }
    esp_err_t err = usb_host_interface_claim(p->client, p->dev, p->hid_iface, 0);
    if (err != ESP_OK) {
        printf("Claim HID interface %d failed: %s\n", p->hid_iface, esp_err_to_name(err));
        return;
    }
    if (usb_host_transfer_alloc(p->hid_mps, 0, &p->intr_xfer) != ESP_OK) {
        printf("Could not allocate interrupt transfer\n");
        return;
    }
    p->intr_xfer->device_handle = p->dev;
    p->intr_xfer->bEndpointAddress = p->hid_ep;
    p->intr_xfer->num_bytes = p->hid_mps;
    p->intr_xfer->callback = intr_cb;
    p->intr_xfer->context = p;
    p->intr_running = true;
    err = usb_host_transfer_submit(p->intr_xfer);
    printf("\n=== Raw interrupt reads on EP 0x%02X (MPS %d), interface %d: %s. Press the buttons. ===\n",
           p->hid_ep, p->hid_mps, p->hid_iface, esp_err_to_name(err));
}

static void request_hid_report(probe_t *p)
{
    p->hid_requested = true;
    if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + p->hid_report_len, 0, &p->xfer) != ESP_OK) {
        printf("Could not allocate transfer\n");
        return;
    }
    usb_setup_packet_t *s = (usb_setup_packet_t *)p->xfer->data_buffer;
    s->bmRequestType = USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_STANDARD |
                       USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
    s->bRequest = USB_B_REQUEST_GET_DESCRIPTOR;
    s->wValue = 0x22 << 8;      // HID report descriptor
    s->wIndex = p->hid_iface;
    s->wLength = p->hid_report_len;
    p->xfer->num_bytes = sizeof(usb_setup_packet_t) + p->hid_report_len;
    p->xfer->device_handle = p->dev;
    p->xfer->bEndpointAddress = 0;
    p->xfer->callback = hid_report_cb;
    p->xfer->context = p;
    esp_err_t err = usb_host_transfer_submit_control(p->client, p->xfer);
    if (err != ESP_OK) {
        printf("HID report request submit failed: %s\n", esp_err_to_name(err));
    }
}

static void probe_device(probe_t *p, uint8_t addr)
{
    usb_device_handle_t dev;
    if (usb_host_device_open(p->client, addr, &dev) != ESP_OK) {
        printf("Could not open device at address %d\n", addr);
        return;
    }
    p->seen_device = true;

    const usb_device_desc_t *dev_desc;
    ESP_ERROR_CHECK(usb_host_get_device_descriptor(dev, &dev_desc));
    if (dev_desc->bDeviceClass == USB_CLASS_HUB) {
        printf("\n=== Hub at address %d (%04X:%04X), waiting for devices behind it ===\n", addr,
               dev_desc->idVendor, dev_desc->idProduct);
        usb_host_device_close(p->client, dev);
        return;
    }
    if (p->dev) {
        printf("\nIgnoring extra device at address %d (%04X:%04X)\n", addr, dev_desc->idVendor,
               dev_desc->idProduct);
        usb_host_device_close(p->client, dev);
        return;
    }
    p->dev = dev;

    usb_device_info_t info;
    ESP_ERROR_CHECK(usb_host_device_info(p->dev, &info));
    printf("\n=== Device connected (address %d, %s speed) ===\n", addr,
           info.speed == USB_SPEED_LOW ? "Low" : "Full");
    if (info.str_desc_manufacturer) {
        usb_print_string_descriptor(info.str_desc_manufacturer);
    }
    if (info.str_desc_product) {
        usb_print_string_descriptor(info.str_desc_product);
    }

    const usb_config_desc_t *cfg_desc;
    ESP_ERROR_CHECK(usb_host_get_active_config_descriptor(p->dev, &cfg_desc));

    usb_print_device_descriptor(dev_desc);
    printf("\n--- Raw configuration descriptor (%d bytes) ---\n", cfg_desc->wTotalLength);
    hexdump((const uint8_t *)cfg_desc, cfg_desc->wTotalLength);
    decode_config(p, cfg_desc);

    if (p->hid_iface >= 0 && p->hid_report_len > 0) {
        request_hid_report(p);
    } else {
        printf("\n=== Probe complete (no HID interface) ===\n");
    }
}

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    probe_t *p = arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (p->num_pending < (int)(sizeof(p->pending) / sizeof(p->pending[0]))) {
            p->pending[p->num_pending++] = msg->new_dev.address;
        }
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        p->gone = msg->dev_gone.dev_hdl;
    }
}

static void host_lib_task(void *arg)
{
    while (true) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

void app_main(void)
{
    static probe_t p = { .hid_iface = -1 };

    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_cfg));
    xTaskCreate(host_lib_task, "usb_host_lib", 4096, NULL, 5, NULL);

    const usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = client_event_cb,
            .callback_arg = &p,
        },
    };
    ESP_ERROR_CHECK(usb_host_client_register(&client_cfg, &p.client));

    printf("\nChalkPhone USB probe: USB host running, waiting for handset...\n");
    TickType_t start = xTaskGetTickCount();
    bool hinted = false;

    while (true) {
        usb_host_client_handle_events(p.client, pdMS_TO_TICKS(500));

        for (int i = 0; i < p.num_pending; i++) {
            probe_device(&p, p.pending[i]);
        }
        p.num_pending = 0;

        if (p.start_intr) {
            start_intr_reads(&p);
        }
        static TickType_t last_beat;
        if (p.intr_running && xTaskGetTickCount() - last_beat > pdMS_TO_TICKS(5000)) {
            last_beat = xTaskGetTickCount();
            printf("(interrupt reads alive: %lu completions, %lu bytes)\n", (unsigned long)p.intr_done,
                   (unsigned long)p.intr_bytes);
        }

        if (p.gone) {
            p.intr_running = false;
            bool was_probed = (p.gone == p.dev);
            p.gone = NULL;
            if (!was_probed) {
                continue;   // a hub or ignored device; we already closed it
            }
            if (p.xfer) {
                usb_host_transfer_free(p.xfer);
                p.xfer = NULL;
            }
            if (p.dev) {
                usb_host_device_close(p.client, p.dev);
                p.dev = NULL;
            }
            p.hid_iface = -1;
            p.hid_report_len = 0;
            p.hid_requested = false;
            printf("\n=== Device disconnected ===\n");
        }
        if (!p.seen_device && !hinted &&
            (xTaskGetTickCount() - start) > pdMS_TO_TICKS(NO_DEVICE_HINT_MS)) {
            hinted = true;
            printf("\nNo USB device after %d s. Most likely the native USB port has no 5 V on VBUS:\n"
                   "  bridge the board's USB-OTG jumper, or use a powered OTG adapter/hub.\n",
                   NO_DEVICE_HINT_MS / 1000);
        }
    }
}
