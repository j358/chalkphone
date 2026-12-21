#include <math.h>
#include <string.h>
#include "rate_convert.h"

static int16_t clamp16(float v)
{
    if (v > 32767.0f) {
        return 32767;
    }
    if (v < -32768.0f) {
        return -32768;
    }
    return (int16_t)lrintf(v);
}

void rc_init(rate_conv_t *rc, int factor, float cutoff_hz, float fs_high)
{
    rc->factor = factor;
    float fc = cutoff_hz / fs_high;         // normalised cutoff, cycles/sample
    float mid = (RC_TAPS - 1) / 2.0f;
    float sum = 0;

    for (int k = 0; k < RC_TAPS; k++) {
        float t = k - mid;
        float sinc = (t == 0) ? 2 * fc : sinf(2 * (float)M_PI * fc * t) / ((float)M_PI * t);
        float hamming = 0.54f - 0.46f * cosf(2 * (float)M_PI * k / (RC_TAPS - 1));
        rc->h[k] = sinc * hamming;
        sum += rc->h[k];
    }
    for (int k = 0; k < RC_TAPS; k++) {
        rc->h[k] /= sum;                    // unity DC gain
    }
    rc_reset(rc);
}

void rc_reset(rate_conv_t *rc)
{
    memset(rc->dec_hist, 0, sizeof(rc->dec_hist));
    memset(rc->int_hist, 0, sizeof(rc->int_hist));
}

void rc_decimate(rate_conv_t *rc, const int16_t *in, int n_in, int16_t *out)
{
    static float buf[RC_TAPS - 1 + RC_MAX_FRAME];
    const int F = rc->factor;
    const int H = RC_TAPS - 1;

    memcpy(buf, rc->dec_hist, sizeof(rc->dec_hist));
    for (int i = 0; i < n_in; i++) {
        buf[H + i] = in[i];
    }

    for (int i = 0; i < n_in / F; i++) {
        const float *x = &buf[H + F * i + F - 1];   // newest sample of this group
        float acc = 0;
        for (int k = 0; k < RC_TAPS; k++) {
            acc += rc->h[k] * x[-k];
        }
        out[i] = clamp16(acc);
    }
    memcpy(rc->dec_hist, &buf[n_in], sizeof(rc->dec_hist));
}

void rc_interpolate(rate_conv_t *rc, const int16_t *in, int n_in, int16_t *out)
{
    static float buf[RC_TAPS + RC_MAX_FRAME];
    const int F = rc->factor;
    const int L = RC_TAPS / F;              // taps per polyphase branch
    const int H = L - 1;

    memcpy(buf, &rc->int_hist[RC_TAPS - H], H * sizeof(float));
    for (int i = 0; i < n_in; i++) {
        buf[H + i] = in[i];
    }

    for (int i = 0; i < n_in; i++) {
        const float *x = &buf[H + i];
        for (int p = 0; p < F; p++) {
            float acc = 0;
            for (int j = 0; j < L; j++) {
                acc += rc->h[p + F * j] * x[-j];
            }
            out[F * i + p] = clamp16(acc * F);      // restore gain lost to zero-stuffing
        }
    }
    memcpy(&rc->int_hist[RC_TAPS - H], &buf[n_in], H * sizeof(float));
}
