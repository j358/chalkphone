/* Segment search encoders after the classic public-domain Sun g711.c. */
#include "g711.h"

static const int16_t seg_uend[8] = { 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF };
static const int16_t seg_aend[8] = { 0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF };

static int16_t s_ulaw_dec[256];
static int16_t s_alaw_dec[256];

static int segment(int v, const int16_t *ends)
{
    for (int i = 0; i < 8; i++) {
        if (v <= ends[i]) {
            return i;
        }
    }
    return 8;
}

static uint8_t linear_to_ulaw(int16_t pcm)
{
    int p = pcm >> 2, mask;
    if (p < 0) {
        p = -p;
        mask = 0x7F;
    } else {
        mask = 0xFF;
    }
    if (p > 0x1FDF) {
        p = 0x1FDF;     // clip
    }
    p += 0x84 >> 2;     // bias
    int seg = segment(p, seg_uend);
    if (seg >= 8) {
        return 0x7F ^ mask;
    }
    return ((seg << 4) | ((p >> (seg + 1)) & 0x0F)) ^ mask;
}

static int16_t ulaw_to_linear(uint8_t u)
{
    u = ~u;
    int t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (u & 0x80) ? (0x84 - t) : (t - 0x84);
}

static uint8_t linear_to_alaw(int16_t pcm)
{
    int p = pcm >> 3, mask;
    if (p >= 0) {
        mask = 0xD5;
    } else {
        mask = 0x55;
        p = -p - 1;
    }
    int seg = segment(p, seg_aend);
    if (seg >= 8) {
        return 0x7F ^ mask;
    }
    uint8_t a = seg << 4;
    a |= (seg < 2 ? p >> 1 : p >> seg) & 0x0F;
    return a ^ mask;
}

static int16_t alaw_to_linear(uint8_t a)
{
    a ^= 0x55;
    int t = (a & 0x0F) << 4;
    int seg = (a & 0x70) >> 4;
    if (seg == 0) {
        t += 8;
    } else {
        t = (t + 0x108) << (seg - 1);
    }
    return (a & 0x80) ? t : -t;
}

void g711_init(void)
{
    for (int i = 0; i < 256; i++) {
        s_ulaw_dec[i] = ulaw_to_linear(i);
        s_alaw_dec[i] = alaw_to_linear(i);
    }
}

// Verifies: DS-PHN-002 (audio-pipeline) [FR-CAL-020] (u-law and A-law)
void g711_encode(int pt, const int16_t *pcm, uint8_t *out, int n)
{
    for (int i = 0; i < n; i++) {
        out[i] = pt == G711_PT_PCMA ? linear_to_alaw(pcm[i]) : linear_to_ulaw(pcm[i]);
    }
}

void g711_decode(int pt, const uint8_t *in, int16_t *pcm, int n)
{
    const int16_t *tab = pt == G711_PT_PCMA ? s_alaw_dec : s_ulaw_dec;
    for (int i = 0; i < n; i++) {
        pcm[i] = tab[in[i]];
    }
}
