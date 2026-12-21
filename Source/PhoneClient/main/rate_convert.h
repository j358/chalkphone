/*
 * Integer-ratio sample rate conversion (48 kHz <-> 48/F kHz) with a shared
 * windowed-sinc low-pass FIR. Decimation computes only the kept outputs;
 * interpolation is polyphase, so the zero-stuffed samples are never multiplied.
 */
#pragma once

#include <stdint.h>

#define RC_TAPS         96      // must be a multiple of every factor used (3, 6)
#define RC_MAX_FRAME    960     // largest high-rate block (20 ms at 48 kHz)

typedef struct {
    int factor;
    float h[RC_TAPS];
    float dec_hist[RC_TAPS - 1];            // last high-rate input samples
    float int_hist[RC_TAPS];                // last low-rate input samples
} rate_conv_t;

/* Design the anti-alias / anti-image filter. cutoff_hz is relative to 48 kHz. */
void rc_init(rate_conv_t *rc, int factor, float cutoff_hz, float fs_high);

/* Clear filter history (e.g. after switching modes). */
void rc_reset(rate_conv_t *rc);

/* n_in high-rate samples (multiple of factor, <= RC_MAX_FRAME) -> n_in / factor low-rate samples. */
void rc_decimate(rate_conv_t *rc, const int16_t *in, int n_in, int16_t *out);

/* n_in low-rate samples -> n_in * factor high-rate samples (<= RC_MAX_FRAME). */
void rc_interpolate(rate_conv_t *rc, const int16_t *in, int n_in, int16_t *out);
