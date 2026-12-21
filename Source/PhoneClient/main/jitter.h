/*
 * Receive jitter buffer, indexed by RTP timestamp.
 *
 * Packets are written where their timestamp says (in samples at the codec's rate); playout
 * trails the newest audio by about 60 ms. Gaps play as silence. When the sender's clock runs
 * fast the buffer grows and playout skips ahead; when it runs slow, packets start arriving "late" and
 * playout resyncs. Single task only (no locking).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define JB_SIZE     4096            // samples (power of two): 256 ms at 16 kHz

typedef struct {
    int16_t s[JB_SIZE];
    uint8_t valid[JB_SIZE];
    int target;                     // playout delay, samples
    int max_excess;                 // this far above target: skip ahead
    bool started;
    uint32_t ssrc;
    uint32_t play_ts;               // timestamp of the next sample to play
    uint32_t high_ts;               // timestamp just past the newest received sample
    int late_run;
    uint32_t late, resyncs, missing;    // stats (samples played as silence in `missing`)
} jitter_t;

void jb_reset(jitter_t *jb, int rate_hz);
void jb_put(jitter_t *jb, uint32_t ssrc, uint32_t ts, const int16_t *pcm, int n);
void jb_get(jitter_t *jb, int16_t *out, int n);
