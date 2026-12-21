/*
 * Outgoing (mic) level control: automatic gain, a limiter and a soft noise gate, per 20 ms frame.
 *
 * Measured 2026-10-04: a child talking into the handset sends -28 to -38 dBFS RMS, against
 * the ~-20 dBFS telephony aims for, while loud moments still peak near full scale. So:
 *   - gain: tracks the talker's speech level (only while speech is detected) and steers it
 *     toward AGC_TARGET_DB, between 0 and AGC_MAX_GAIN_DB; rises slowly, falls faster
 *   - limiter: if a frame would exceed AGC_PEAK, its gain drops at once
 *   - gate: between words, fades down by up to AGC_GATE_DB so the extra gain doesn't
 *     raise the background (the Wi-Fi growl); opens immediately when speech starts
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float speech_db;        // smoothed speech level (dBFS RMS)
    float noise_db;         // tracked background level
    float gain_db;          // current automatic gain
    float gate_db;          // current gate attenuation (<= 0)
    int hangover;           // frames to keep the gate open after speech
    float last_lin;         // gain applied at the end of the previous frame
} agc_t;

void agc_init(agc_t *a);

/* Processes one frame in place. Returns true if the frame was classed as speech. */
bool agc_run(agc_t *a, int16_t *x, int n);
