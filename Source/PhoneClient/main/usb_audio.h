/*
 * USB host + UAC1 handset audio: 48 kHz mono mic, 48 kHz stereo earpiece (only the left
 * channel is audible; both get the same samples).
 *
 * Mic watchdog: this handset's mic can stop delivering data (seen after a long powered idle,
 * cleared by a replug). If no mic data arrives for 2 s the stream is restarted; if that
 * doesn't help, the root port is power-cycled, which disconnects the handset and makes it
 * re-enumerate (a bus reset, the software equivalent of a replug).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define USB_AUDIO_FS        48000
#define USB_AUDIO_FRAME     960     // samples per 20 ms frame

/* Installs the USB host library and the UAC driver. Returns once the host library is up,
 * so other USB host clients (the buttons) can register. */
void usb_audio_start(int volume_pct);

bool usb_audio_ready(void);         // mic and earpiece both open

/* One 20 ms frame of mic audio. Blocks until it arrives (this paces the caller) or
 * timeout_ms passes. False on timeout or no handset. */
bool usb_audio_read_mic(int16_t *mono, int timeout_ms);

/* One 20 ms frame to the earpiece. */
void usb_audio_write_spk(const int16_t *mono);

void usb_audio_set_volume(int pct); // earpiece, 0-100

