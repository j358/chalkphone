/*
 * Call audio: handset (48 kHz) <-> rate conversion <-> G.722 (16 kHz) or G.711 (8 kHz) <-> RTP.
 *
 * One task on core 1, paced by the handset mic: every 20 ms frame it sends one RTP packet
 * and plays one frame from the jitter buffer. When idle the streams keep running (silence),
 * which also keeps the mic watchdog watching.
 */
#pragma once

#include <stdint.h>

typedef struct {
    char ip[16];        // where to send RTP (from the caller's SDP)
    int port;
    int pt;             // G722_PT, G711_PT_PCMU or G711_PT_PCMA
} audio_media_t;

void audio_start(int rtp_port);     // after usb_audio_start
void audio_idle(void);
void audio_ring(void);              // incoming ring cadence in the earpiece
void audio_ringback(void);          // outgoing: the far end is ringing
void audio_busy(void);              // 3 s of busy tone, then silence
void audio_ended(void);             // the call ended: three short falling pips, then silence
uint32_t audio_rx_quiet_ms(void);   // in a call: time since the far end's last RTP packet (or the call's start)
void audio_test_tone(int bursts);   // bench: send 1 kHz bursts instead of the mic, log how each comes back
void audio_call(const audio_media_t *m);    // start, or update after a re-INVITE
void audio_key_tone(char key);      // 120 ms of the key's DTMF pair in the earpiece (0-9, *, #)
