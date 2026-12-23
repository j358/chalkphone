/*
 * SRTP (RFC 3711) for one direction of a call: AES_CM_128_HMAC_SHA1_80, the one suite the server offers and asks
 * for (DS-SEC-002 section 4, FR-SEC-010). Keys come from SDES (RFC 4568): 16 bytes of master key then 14 of salt,
 * no MKI, key derivation rate 0. RTP only: the phone sends no RTCP and ignores what arrives.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mbedtls/aes.h"

#define SRTP_KEY_LEN    30          // master key (16) + master salt (14), as in a=crypto inline:
#define SRTP_TAG_LEN    10          // HMAC-SHA1 truncated to 80 bits

typedef struct {
    mbedtls_aes_context aes;        // the session encryption key
    uint8_t salt[14];               // session salt
    uint8_t auth[20];               // session authentication key
    // Receiving: the highest packet index seen, and which of the 64 before it arrived (replay protection).
    bool seen;
    uint32_t ssrc, roc;
    uint16_t s_l;
    uint64_t window;
    // Sending: the rollover counter, bumped when the sequence number wraps.
    uint32_t tx_roc;
    uint16_t tx_last;
    bool tx_started;
} srtp_ctx_t;

void srtp_init(srtp_ctx_t *c, const uint8_t key[SRTP_KEY_LEN]);
void srtp_free(srtp_ctx_t *c);

/* Encrypt and authenticate an RTP packet in place. Returns the new length (len + SRTP_TAG_LEN); the buffer needs
 * that much room. */
int srtp_protect(srtp_ctx_t *c, uint8_t *pkt, int len);

/* Check and decrypt in place. Returns the RTP length, or -1 for a forged, damaged or replayed packet. */
int srtp_unprotect(srtp_ctx_t *c, uint8_t *pkt, int len);
