/*
 * Call audio: handset (48 kHz) <-> rate conversion <-> G.722 (16 kHz) or G.711 (8 kHz) <-> RTP.
 *
 * One task on core 1, paced by the handset mic: every 20 ms frame it sends one RTP packet
 * and plays one frame from the jitter buffer. When idle the streams keep running (silence),
 * which also keeps the mic watchdog watching.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char ip[16];        // where to send RTP (from the caller's SDP)
    int port;
    int pt;             // G722_PT, G711_PT_PCMU or G711_PT_PCMA
    bool srtp;          // SRTP both ways, with these master keys and salts (SDES)
    uint8_t tx_key[30], rx_key[30];
} audio_media_t;

void audio_start(int rtp_port);     // after usb_audio_start
void audio_idle(void);
void audio_ring(void);              // incoming ring cadence in the earpiece
void audio_ringback(void);          // outgoing: the far end is ringing
void audio_busy(void);              // 3 s of busy tone, then silence
void audio_ended(void);             // the call ended: three short falling pips, then silence
uint32_t audio_rx_quiet_ms(void);   // in a call: time since the far end's last RTP packet (or the call's start)
/* Bench: send 1 kHz bursts instead of the mic and log how each comes back: through the mic (another handset's
 * earpiece beside it), or with rx, in the call's received audio (a far end that echoes). */
void audio_test_tone(int bursts, bool rx);
void audio_test_play(int kind);     // bench, idle only: 0 a 1 kHz sine at -12 dBFS, 1 the ring's full-scale warble; audio_idle() stops it
void audio_call(const audio_media_t *m);    // start, or update after a re-INVITE
void audio_key_tone(char key);      // 120 ms of the key's DTMF pair in the earpiece (0-9, *, #)
