/* G.711 mu-law (RTP payload type 0, PCMU) and A-law (8, PCMA), 8 kHz. */
#pragma once

#include <stdint.h>

#define G711_PT_PCMU 0
#define G711_PT_PCMA 8

void g711_init(void);   // builds the decode tables

void g711_encode(int pt, const int16_t *pcm, uint8_t *out, int n);
void g711_decode(int pt, const uint8_t *in, int16_t *pcm, int n);
