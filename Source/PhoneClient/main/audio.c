#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "agc.h"
#include "audio.h"
#include "g711.h"
#include "g722.h"
#include "jitter.h"
#include "rate_convert.h"
#include "usb_audio.h"

static const char *TAG = "audio";

#define FRAME_MAX       320             // 20 ms at the codec rate: 160 at 8 kHz, 320 at 16 kHz
#define PAYLOAD         160             // RTP payload per 20 ms: G.711 and G.722 64k alike
#define RTP_HDR         12
#define RTP_MAX         (RTP_HDR + 64 + 4 * PAYLOAD)    // header + CSRCs/extension + up to 80 ms
#define STATS_PERIOD_US (10 * 1000000LL)
#define TX_HPF_HZ       250             // outgoing high-pass corner
#define RING_HZ_A       1000            // the incoming ring: a full-scale square-wave warble between these
#define RING_HZ_B       1250
#define RING_WARBLE_HZ  20              // ... as a 20 Hz warble (each tone 25 ms)
#define CADENCE_MS      3000            // one NZ ring: 0.4 on, 0.2 off, 0.4 on, 2.0 off
#define RINGBACK_AMPLITUDE 2500
#define BUSY_AMPLITUDE  5000
#define BUSY_MS         3000
#define ENDED_PIP_MS    150             // call ended: three falling pips, 150 ms each with 100 ms gaps
#define ENDED_GAP_MS    100
#define ENDED_AMPLITUDE 5000
#define KEY_TONE_MS     120             // keypad feedback: the key's DTMF pair, as on a real phone
#define KEY_AMPLITUDE   3000            // per tone

typedef enum { MODE_IDLE, MODE_RING, MODE_RINGBACK, MODE_BUSY, MODE_ENDED, MODE_CALL } audio_mode_t;

typedef struct {
    audio_mode_t mode;
    audio_media_t media;
} cmd_t;

/*
 * 2nd-order high-pass (RBJ biquad) on the outgoing audio. Wi-Fi transmit noise in the
 * handset mic sits mostly at 100-370 Hz; the telephone band starts at 300 Hz anyway.
 */
typedef struct {
    float b0, b1, b2, a1, a2;
    float x1, x2, y1, y2;
} biquad_t;

static void hpf_init(biquad_t *f, float fc, float fs)
{
    float w = 2 * (float)M_PI * fc / fs, alpha = sinf(w) / (2 * 0.7071f), c = cosf(w), a0 = 1 + alpha;
    *f = (biquad_t){
        .b0 = (1 + c) / 2 / a0, .b1 = -(1 + c) / a0, .b2 = (1 + c) / 2 / a0,
        .a1 = -2 * c / a0, .a2 = (1 - alpha) / a0,
    };
}

static void hpf_run(biquad_t *f, int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        float in = x[i];
        float y = f->b0 * in + f->b1 * f->x1 + f->b2 * f->x2 - f->a1 * f->y1 - f->a2 * f->y2;
        f->x2 = f->x1;
        f->x1 = in;
        f->y2 = f->y1;
        f->y1 = y;
        x[i] = y > 32767 ? 32767 : (y < -32768 ? -32768 : (int16_t)y);
    }
}

static QueueHandle_t s_cmdq;
static volatile char s_key_req;         // a keypad tone to play (0: none)
static int s_rtp_port;
static volatile uint32_t s_rx_at_ms;    // when the current call's last RTP packet arrived (or the call started)
static int s_sock = -1;

/* NZ cadence, shared by the ring and ringback: 0.4 s on, 0.2 off, 0.4 on, 2.0 off. */
static bool cadence_on(int64_t t)
{
    int pos_ms = (int)((t / (USB_AUDIO_FS / 1000)) % CADENCE_MS);
    return pos_ms < 400 || (pos_ms >= 600 && pos_ms < 1000);
}

/*
 * The ring builds up: -18, -12, -6 dB, then full scale from the fourth ring on (about 9 s), so a kid
 * who lifts the handset to their ear early doesn't get the full level straight away.
 */
static const int16_t RING_LEVELS[] = { 4096, 8192, 16384, 32767 };

/*
 * The incoming ring, building up to as loud as the earpiece can go: a square wave (at full scale, the
 * most power a 16-bit signal can carry) warbling between 1000 and 1250 Hz, where the small earpiece is
 * far more efficient and the ear more sensitive than at the NZ ring's 400/450 Hz.
 */
// Verifies: DS-PHN-002 (audio-pipeline) [FR-PHN-011] (warble ring in the NZ cadence, building up to full scale)
static void warble_frame(int16_t *out, int64_t *t)
{
    static float ph;
    bool on = cadence_on(*t);
    int64_t ring_no = *t / ((int64_t)CADENCE_MS * (USB_AUDIO_FS / 1000));
    const int n_levels = sizeof(RING_LEVELS) / sizeof(RING_LEVELS[0]);
    int16_t level = RING_LEVELS[ring_no < n_levels ? ring_no : n_levels - 1];
    for (int i = 0; i < USB_AUDIO_FRAME; i++) {
        bool hi = (*t + i) / (USB_AUDIO_FS / (2 * RING_WARBLE_HZ)) % 2;
        out[i] = on ? (ph < 0.5f ? level : -level) : 0;
        ph += (float)(hi ? RING_HZ_B : RING_HZ_A) / USB_AUDIO_FS;
        if (ph >= 1) {
            ph -= 1;
        }
    }
    *t += USB_AUDIO_FRAME;
}

/* The NZ ringback tone: 400 + 450 Hz in the ring cadence. */
// Verifies: DS-PHN-002 (audio-pipeline) [FR-CAL-013] (NZ ringback)
static void ring_frame(int16_t *out, int64_t *t, int amplitude)
{
    static float ph1, ph2;
    bool on = cadence_on(*t);
    for (int i = 0; i < USB_AUDIO_FRAME; i++) {
        out[i] = on ? (int16_t)(amplitude * (sinf(ph1) + sinf(ph2))) : 0;
        ph1 += 2 * (float)M_PI * 400 / USB_AUDIO_FS;
        ph2 += 2 * (float)M_PI * 450 / USB_AUDIO_FS;
        if (ph1 > 2 * (float)M_PI) {
            ph1 -= 2 * (float)M_PI;
        }
        if (ph2 > 2 * (float)M_PI) {
            ph2 -= 2 * (float)M_PI;
        }
    }
    *t += USB_AUDIO_FRAME;
}

/* NZ busy tone: 400 Hz, 0.5 s on, 0.5 s off. */
static void busy_frame(int16_t *out, int64_t *t)
{
    static float ph;
    bool on = (*t / (USB_AUDIO_FS / 1000)) % 1000 < 500;
    for (int i = 0; i < USB_AUDIO_FRAME; i++) {
        out[i] = on ? (int16_t)(BUSY_AMPLITUDE * sinf(ph)) : 0;
        ph += 2 * (float)M_PI * 400 / USB_AUDIO_FS;
        if (ph > 2 * (float)M_PI) {
            ph -= 2 * (float)M_PI;
        }
    }
    *t += USB_AUDIO_FRAME;
}

/*
 * Call ended: three falling pips, 880, 660 then 440 Hz, about 0.75 s in all. Unlike the busy tone it
 * doesn't sound like a failed call, and it's short, because the kid only needs to know the line is gone.
 * Returns false once the last pip is done.
 */
// Verifies: DS-PHN-002 (audio-pipeline) [FR-CAL-023] (call-ended pips)
static bool ended_frame(int16_t *out, int64_t *t)
{
    static const float hz[] = { 880, 660, 440 };
    static float ph;
    const int per_ms = USB_AUDIO_FS / 1000, slot = (ENDED_PIP_MS + ENDED_GAP_MS) * per_ms;
    for (int i = 0; i < USB_AUDIO_FRAME; i++) {
        int64_t at = *t + i;
        int pip = at / slot;
        bool on = pip < 3 && at % slot < ENDED_PIP_MS * per_ms;
        out[i] = on ? (int16_t)(ENDED_AMPLITUDE * sinf(ph)) : 0;
        ph = on ? ph + 2 * (float)M_PI * hz[pip] / USB_AUDIO_FS : 0;   // each pip starts at zero: no click
        if (ph > 2 * (float)M_PI) {
            ph -= 2 * (float)M_PI;
        }
    }
    *t += USB_AUDIO_FRAME;
    return *t < 3 * (int64_t)slot;
}

/* One frame of a key's DTMF pair, mixed over whatever the earpiece is playing. */
// Verifies: DS-PHN-002 (audio-pipeline) [FR-PHN-008] (DTMF pair per key)
static void key_frame(int16_t *out, char key, int *left)
{
    static const char *keys = "123456789*0#";
    static const float low[] = { 697, 770, 852, 941 }, high[] = { 1209, 1336, 1477 };
    static float ph1, ph2;
    const char *k = strchr(keys, key);
    if (!k || !*k) {
        *left = 0;
        return;
    }
    int i = k - keys;
    float f1 = low[i / 3], f2 = high[i % 3];
    for (int j = 0; j < USB_AUDIO_FRAME && *left > 0; j++, (*left)--) {
        int v = out[j] + (int)(KEY_AMPLITUDE * (sinf(ph1) + sinf(ph2)));
        out[j] = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
        ph1 += 2 * (float)M_PI * f1 / USB_AUDIO_FS;
        ph2 += 2 * (float)M_PI * f2 / USB_AUDIO_FS;
        if (ph1 > 2 * (float)M_PI) {
            ph1 -= 2 * (float)M_PI;
        }
        if (ph2 > 2 * (float)M_PI) {
            ph2 -= 2 * (float)M_PI;
        }
    }
}

static void open_socket(void)
{
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(s_rtp_port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (s_sock < 0 || bind(s_sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
        ESP_LOGE(TAG, "Can't bind RTP port %d", s_rtp_port);
    }
}

static const char *codec_name(int pt)
{
    return pt == G722_PT ? "G.722" : (pt == G711_PT_PCMA ? "PCMA" : "PCMU");
}

static void audio_task(void *arg)
{
    static int16_t mic[USB_AUDIO_FRAME], spk[USB_AUDIO_FRAME];
    static int16_t pcm[4 * FRAME_MAX];          // codec-rate audio, up to 80 ms per packet
    static uint8_t pkt[RTP_MAX];
    static jitter_t jb;
    static rate_conv_t tx_rc, rx_rc;
    static biquad_t tx_hpf;
    static agc_t tx_agc;
    static g722_state_t g722_enc, g722_dec;

    g711_init();
    open_socket();

    audio_mode_t mode = MODE_IDLE;
    audio_media_t media = { 0 };
    struct sockaddr_in peer = { .sin_family = AF_INET };
    uint16_t seq = 0;
    uint32_t ts = 0, ssrc = 0;
    bool first_tx = true;
    bool mic_clock = true;
    TickType_t wake = 0;
    int64_t ring_t = 0, stats_at = 0;
    char key = 0;
    int key_left = 0;                           // samples of key tone still to play
    uint32_t tx_pkts = 0, rx_pkts = 0, mic_fail = 0;
    int64_t dsp_worst_us = 0;
    // Per call: G.722 runs at 16 kHz (48k / 3) with RTP timestamps still at 8 kHz; G.711 at 8 kHz (48k / 6).
    bool wide = false;
    int frame = 160, ts_mult = 1;

    while (true) {
        cmd_t cmd;
        while (xQueueReceive(s_cmdq, &cmd, 0)) {
            if (cmd.mode == MODE_CALL) {
                bool fresh = mode != MODE_CALL;
                media = cmd.media;
                peer.sin_port = htons(media.port);
                inet_aton(media.ip, &peer.sin_addr);
                if (fresh) {
                    seq = esp_random();
                    ts = esp_random();
                    ssrc = esp_random();
                    first_tx = true;
                    wide = media.pt == G722_PT;
                    frame = wide ? 320 : 160;
                    ts_mult = wide ? 2 : 1;
                    int rate = wide ? 16000 : 8000;
                    jb_reset(&jb, rate);
                    rc_init(&tx_rc, wide ? 3 : 6, wide ? 7000 : 3400, USB_AUDIO_FS);
                    rc_init(&rx_rc, wide ? 3 : 6, wide ? 7000 : 3400, USB_AUDIO_FS);
                    hpf_init(&tx_hpf, TX_HPF_HZ, rate);
                    agc_init(&tx_agc);
                    g722_init(&g722_enc);
                    g722_init(&g722_dec);
                    tx_pkts = rx_pkts = mic_fail = 0;
                    dsp_worst_us = 0;
                    stats_at = esp_timer_get_time();
                    s_rx_at_ms = esp_timer_get_time() / 1000;
                }
                ESP_LOGI(TAG, "Call audio %s: RTP %s:%d <-> local %d, %s", fresh ? "started" : "updated", media.ip,
                         media.port, s_rtp_port, codec_name(media.pt));
            } else if (cmd.mode == MODE_RING || cmd.mode == MODE_RINGBACK || cmd.mode == MODE_BUSY ||
                       cmd.mode == MODE_ENDED) {
                ring_t = 0;
            } else if (mode == MODE_CALL) {
                ESP_LOGI(TAG, "Call audio stopped (tx %lu, rx %lu, late %lu, resyncs %lu)", (unsigned long)tx_pkts,
                         (unsigned long)rx_pkts, (unsigned long)jb.late, (unsigned long)jb.resyncs);
            }
            mode = cmd.mode;
        }

        // A working mic is the loop's clock: the read blocks until the next 20 ms frame. Without
        // one (no handset, or the mic stalled) a tick timer keeps the 20 ms pace instead, so the
        // earpiece and RTP keep flowing while the watchdog deals with the mic.
        bool mic_ok;
        if (mic_clock) {
            mic_ok = usb_audio_read_mic(mic, 40);
            if (!mic_ok) {
                mic_clock = false;
                wake = xTaskGetTickCount();
            }
        } else {
            mic_ok = usb_audio_read_mic(mic, 0);
            if (mic_ok) {
                mic_clock = true;
            } else {
                xTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
            }
        }
        if (!mic_ok) {
            memset(mic, 0, sizeof(mic));    // send silence rather than nothing
        }

        // Drain RTP (discarded unless in a call, so stale packets never pile up).
        int n;
        while ((n = recv(s_sock, pkt, sizeof(pkt), MSG_DONTWAIT)) > 0) {
            if (mode == MODE_CALL && n >= RTP_HDR && (pkt[0] >> 6) == 2) {
                s_rx_at_ms = esp_timer_get_time() / 1000;   // any RTP, comfort noise too: the far end is alive
            }
            if (mode != MODE_CALL || n < RTP_HDR || (pkt[0] >> 6) != 2 || (pkt[1] & 0x7F) != media.pt) {
                continue;   // not ours, or another payload (comfort noise, DTMF events)
            }
            int hdr = RTP_HDR + 4 * (pkt[0] & 0x0F);
            if (pkt[0] & 0x10) {    // header extension
                if (n < hdr + 4) {
                    continue;
                }
                hdr += 4 + 4 * ((pkt[hdr + 2] << 8) | pkt[hdr + 3]);
            }
            int len = n - hdr;
            if (pkt[0] & 0x20) {    // padding
                len -= pkt[n - 1];
            }
            int samples = wide ? 2 * len : len;
            if (len <= 0 || samples > (int)(sizeof(pcm) / sizeof(pcm[0]))) {
                continue;
            }
            uint32_t pts = (pkt[4] << 24) | (pkt[5] << 16) | (pkt[6] << 8) | pkt[7];
            uint32_t pssrc = (pkt[8] << 24) | (pkt[9] << 16) | (pkt[10] << 8) | pkt[11];
            if (wide) {
                // Decoded in arrival order: G.722 is stateful, so a reordered packet costs a small
                // glitch. Fine on a LAN; a jitter buffer of encoded packets would avoid it.
                g722_decode(&g722_dec, pkt + hdr, pcm, len);
            } else {
                g711_decode(media.pt, pkt + hdr, pcm, len);
            }
            jb_put(&jb, pssrc, pts * ts_mult, pcm, samples);
            rx_pkts++;
        }

        if (!usb_audio_ready()) {
            continue;
        }

        if (mode == MODE_CALL) {
            if (!mic_ok) {
                mic_fail++;
            }
            int64_t t0 = esp_timer_get_time();
            rc_decimate(&tx_rc, mic, USB_AUDIO_FRAME, pcm);
            hpf_run(&tx_hpf, pcm, frame);
            agc_run(&tx_agc, pcm, frame);
            pkt[0] = 0x80;
            pkt[1] = media.pt | (first_tx ? 0x80 : 0);      // marker on the first packet
            pkt[2] = seq >> 8;
            pkt[3] = seq;
            pkt[4] = ts >> 24;
            pkt[5] = ts >> 16;
            pkt[6] = ts >> 8;
            pkt[7] = ts;
            pkt[8] = ssrc >> 24;
            pkt[9] = ssrc >> 16;
            pkt[10] = ssrc >> 8;
            pkt[11] = ssrc;
            if (wide) {
                g722_encode(&g722_enc, pcm, pkt + RTP_HDR, frame);
            } else {
                g711_encode(media.pt, pcm, pkt + RTP_HDR, frame);
            }
            sendto(s_sock, pkt, RTP_HDR + PAYLOAD, 0, (struct sockaddr *)&peer, sizeof(peer));
            first_tx = false;
            tx_pkts++;
            seq++;
            ts += 160;          // 8 kHz RTP clock for both codecs

            jb_get(&jb, pcm, frame);
            rc_interpolate(&rx_rc, pcm, frame, spk);

            int64_t now = esp_timer_get_time();
            if (now - t0 > dsp_worst_us) {
                dsp_worst_us = now - t0;    // TX path (convert, encode, send) and playout; RX decoding is in the drain above
            }
            if (now - stats_at >= STATS_PERIOD_US) {
                ESP_LOGI(TAG, "RTP tx %lu, rx %lu, late %lu, resyncs %lu, silence %lu ms, mic misses %lu, DSP worst %lld us, mic gain %.1f dB (speech %.0f, background %.0f dBFS)",
                         (unsigned long)tx_pkts, (unsigned long)rx_pkts, (unsigned long)jb.late,
                         (unsigned long)jb.resyncs, (unsigned long)(jb.missing / (8 * ts_mult)), (unsigned long)mic_fail, dsp_worst_us, tx_agc.gain_db, tx_agc.speech_db, tx_agc.noise_db);
                stats_at = now;
                dsp_worst_us = 0;
            }
        } else if (mode == MODE_RING) {
            warble_frame(spk, &ring_t);
        } else if (mode == MODE_RINGBACK) {
            ring_frame(spk, &ring_t, RINGBACK_AMPLITUDE);
        } else if (mode == MODE_BUSY) {
            busy_frame(spk, &ring_t);
            if (ring_t >= (int64_t)BUSY_MS * (USB_AUDIO_FS / 1000)) {
                mode = MODE_IDLE;
            }
        } else if (mode == MODE_ENDED) {
            if (!ended_frame(spk, &ring_t)) {
                mode = MODE_IDLE;
            }
        } else {
            memset(spk, 0, sizeof(spk));
        }
        if (s_key_req) {
            key = s_key_req;
            s_key_req = 0;
            key_left = KEY_TONE_MS * (USB_AUDIO_FS / 1000);
            if (mode == MODE_BUSY || mode == MODE_ENDED) {
                mode = MODE_IDLE;       // typing a new number cuts the last call's tone short
                memset(spk, 0, sizeof(spk));
            }
        }
        if (key_left > 0) {
            key_frame(spk, key, &key_left);
        }
        usb_audio_write_spk(spk);
    }
}

static void send_cmd(audio_mode_t mode, const audio_media_t *m)
{
    cmd_t cmd = { .mode = mode };
    if (m) {
        cmd.media = *m;
    }
    xQueueSend(s_cmdq, &cmd, portMAX_DELAY);
}

void audio_start(int rtp_port)
{
    s_rtp_port = rtp_port;
    s_cmdq = xQueueCreate(4, sizeof(cmd_t));
    xTaskCreatePinnedToCore(audio_task, "audio", 6144, NULL, 6, NULL, 1);   // DSP on the other core
}

void audio_idle(void)
{
    send_cmd(MODE_IDLE, NULL);
}

void audio_ring(void)
{
    send_cmd(MODE_RING, NULL);
}

void audio_ringback(void)
{
    send_cmd(MODE_RINGBACK, NULL);
}

void audio_busy(void)
{
    send_cmd(MODE_BUSY, NULL);
}

void audio_ended(void)
{
    send_cmd(MODE_ENDED, NULL);
}

uint32_t audio_rx_quiet_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000) - s_rx_at_ms;
}

void audio_key_tone(char key)
{
    s_key_req = key;
}

void audio_call(const audio_media_t *m)
{
    send_cmd(MODE_CALL, m);
}
