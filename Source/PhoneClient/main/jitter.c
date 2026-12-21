#include <string.h>
#include "jitter.h"

#define MASK            (JB_SIZE - 1)
#define LATE_RESYNC     5           // this many late packets in a row: resync

void jb_reset(jitter_t *jb, int rate_hz)
{
    memset(jb, 0, sizeof(*jb));
    jb->target = rate_hz * 60 / 1000;
    jb->max_excess = rate_hz / 10;
}

static void resync(jitter_t *jb, uint32_t ts)
{
    memset(jb->valid, 0, sizeof(jb->valid));
    jb->play_ts = ts - jb->target;
    jb->high_ts = ts;
    jb->late_run = 0;
}

void jb_put(jitter_t *jb, uint32_t ssrc, uint32_t ts, const int16_t *pcm, int n)
{
    if (n <= 0 || n > JB_SIZE / 2) {
        return;
    }
    if (!jb->started || ssrc != jb->ssrc) {
        // First packet, or a new stream (e.g. after a re-INVITE): start fresh.
        jb->started = true;
        jb->ssrc = ssrc;
        resync(jb, ts);
    }
    int32_t off = (int32_t)(ts - jb->play_ts);
    if (off < 0) {
        jb->late++;
        if (++jb->late_run < LATE_RESYNC) {
            return;             // a straggler: its slot has already played
        }
        jb->resyncs++;          // the sender's clock is behind ours: re-anchor on it
        resync(jb, ts);
    } else if (off + n > JB_SIZE) {
        jb->resyncs++;          // timestamp jump far ahead
        resync(jb, ts);
    }
    jb->late_run = 0;

    for (int i = 0; i < n; i++) {
        uint32_t k = (ts + i) & MASK;
        jb->s[k] = pcm[i];
        jb->valid[k] = 1;
    }
    if ((int32_t)(ts + n - jb->high_ts) > 0) {
        jb->high_ts = ts + n;
    }
}

void jb_get(jitter_t *jb, int16_t *out, int n)
{
    if (!jb->started) {
        memset(out, 0, n * sizeof(*out));
        return;
    }
    int32_t depth = (int32_t)(jb->high_ts - jb->play_ts);
    if (depth > jb->target + jb->max_excess) {
        // The sender's clock is ahead of ours (or a burst arrived): drop the excess delay.
        int32_t skip = depth - jb->target;
        for (int32_t i = 0; i < skip; i++) {
            jb->valid[(jb->play_ts + i) & MASK] = 0;
        }
        jb->play_ts += skip;
        jb->resyncs++;
    }
    for (int i = 0; i < n; i++) {
        uint32_t k = (jb->play_ts + i) & MASK;
        if (jb->valid[k]) {
            out[i] = jb->s[k];
            jb->valid[k] = 0;
        } else {
            out[i] = 0;
            jb->missing++;
        }
    }
    jb->play_ts += n;
}
