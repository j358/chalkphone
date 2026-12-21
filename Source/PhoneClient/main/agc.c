#include <math.h>
#include <stdlib.h>
#include "agc.h"

#define AGC_TARGET_DB       -20.0f  // speech level to aim for (dBFS RMS)
/*
 * The gain limit follows the handset's background: at most enough to lift the background to
 * AGC_BG_CEILING_DB, between AGC_MIN_CEIL_DB and AGC_MAX_GAIN_DB. A quiet handset (0B23, background
 * about -80 dBFS) may use the full +28 dB; the AB13X, whose Wi-Fi growl comes in bursts as loud as a
 * child's voice (background about -65), is held to +15 dB so pauses don't carry the growl (2026-10-12).
 */
#define AGC_MAX_GAIN_DB     28.0f
#define AGC_MIN_CEIL_DB     15.0f
#define AGC_BG_CEILING_DB   -50.0f
#define AGC_PEAK            30000   // limiter ceiling (of 32767)
#define AGC_GATE_DB         -10.0f  // deepest attenuation between words
#define SPEECH_OVER_NOISE   9.0f    // a frame this far above the background counts as speech
#define SPEECH_MIN_DB       -55.0f
#define GAIN_UP_DB          0.1f    // per frame: +5 dB/s
#define GAIN_DOWN_DB        0.5f    // per frame: -25 dB/s
#define GATE_CLOSE_DB       0.5f    // per frame, after the hangover
#define HANGOVER_FRAMES     10      // 200 ms

void agc_init(agc_t *a)
{
    *a = (agc_t){ .speech_db = -30.0f, .noise_db = -50.0f, .last_lin = 1.0f };
}

// Verifies: DS-PHN-002 (audio-pipeline) [FR-PHN-012, FR-PHN-013] (gain toward -20 dBFS, limiter, pause gate)
bool agc_run(agc_t *a, int16_t *x, int n)
{
    double sum2 = 0;
    int peak = 1;
    for (int i = 0; i < n; i++) {
        sum2 += (double)x[i] * x[i];
        int m = abs(x[i]);
        peak = m > peak ? m : peak;
    }
    float level_db = 10.0f * log10f((float)(sum2 / n) / (32768.0f * 32768.0f) + 1e-10f);

    bool speech = level_db > a->noise_db + SPEECH_OVER_NOISE && level_db > SPEECH_MIN_DB;
    if (speech) {
        a->speech_db += (level_db - a->speech_db) * 0.05f;     // ~0.4 s time constant
        a->hangover = HANGOVER_FRAMES;
        a->gate_db = 0;                                         // open at once: keep word onsets
    } else {
        // The background follows drops quickly and rises slowly, so speech doesn't pull it up.
        a->noise_db += (level_db - a->noise_db) * (level_db < a->noise_db ? 0.2f : 0.01f);
        if (a->hangover > 0) {
            a->hangover--;
        } else if (a->gate_db > AGC_GATE_DB) {
            a->gate_db -= GATE_CLOSE_DB;
        }
    }

    float ceil_db = fminf(AGC_MAX_GAIN_DB, fmaxf(AGC_MIN_CEIL_DB, AGC_BG_CEILING_DB - a->noise_db));
    float want = AGC_TARGET_DB - a->speech_db;
    want = want < 0 ? 0 : (want > ceil_db ? ceil_db : want);
    if (want > a->gain_db) {
        a->gain_db = fminf(want, a->gain_db + GAIN_UP_DB);
    } else {
        a->gain_db = fmaxf(want, a->gain_db - GAIN_DOWN_DB);
    }

    float lin = powf(10.0f, (a->gain_db + a->gate_db) / 20.0f);
    if (peak * lin > AGC_PEAK) {
        lin = (float)AGC_PEAK / peak;       // limiter: applies from the first sample, no ramp
        a->last_lin = fminf(a->last_lin, lin);
    }

    // Ramp from the previous frame's gain to avoid zipper noise.
    float g = a->last_lin, step = (lin - g) / n;
    for (int i = 0; i < n; i++) {
        g += step;
        float y = x[i] * g;
        x[i] = y > 32767 ? 32767 : (y < -32768 ? -32768 : (int16_t)y);
    }
    a->last_lin = lin;
    return speech;
}
