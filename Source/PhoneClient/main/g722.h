/*
 * G.722 wideband codec, 64 kbit/s mode only (RTP payload type 9, "G722/8000").
 *
 * 16 kHz PCM in and out; one code byte per two samples (20 ms = 320 samples = 160 bytes).
 * The RTP clock stays at 8 kHz for historical reasons (RFC 3551), so timestamps advance by
 * 160 per 20 ms exactly as for G.711.
 *
 * Fixed-point implementation of the ITU-T G.722 algorithm (sub-band ADPCM with a QMF split),
 * after the public-domain CMU / spandsp code that Asterisk also uses.
 */
#pragma once

#include <stdint.h>

#define G722_PT 9

typedef struct {
    int s, sp, sz;
    int r[3], a[3], ap[3], p[3];
    int d[7], b[7], bp[7], sg[7];
    int nb, det;
} g722_band_t;

typedef struct {
    int x[24];              // QMF delay line
    g722_band_t band[2];    // 0 = low band (0-4 kHz), 1 = high band (4-8 kHz)
} g722_state_t;

void g722_init(g722_state_t *s);

/* n samples (even) -> n / 2 bytes */
void g722_encode(g722_state_t *s, const int16_t *pcm, uint8_t *out, int n);

/* n bytes -> 2 * n samples */
void g722_decode(g722_state_t *s, const uint8_t *in, int16_t *pcm, int n);
