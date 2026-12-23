/* SRTP AES_CM_128_HMAC_SHA1_80 (RFC 3711), see srtp.h. AES and SHA-1 run on the S3's hardware through mbedTLS. */
#include <string.h>
#include "mbedtls/md.h"
#include "srtp.h"

/* The HMAC context lives beside the struct so srtp.h needn't pull in md.h for every user. */
typedef struct {
    srtp_ctx_t *owner;
    mbedtls_md_context_t md;
} hmac_slot_t;

static hmac_slot_t s_hmac[2];       // a call has one context each way

static mbedtls_md_context_t *md_of(srtp_ctx_t *c, bool claim)
{
    for (int i = 0; i < 2; i++) {
        if (s_hmac[i].owner == c) {
            return &s_hmac[i].md;
        }
    }
    for (int i = 0; claim && i < 2; i++) {
        if (!s_hmac[i].owner) {
            s_hmac[i].owner = c;
            mbedtls_md_init(&s_hmac[i].md);
            mbedtls_md_setup(&s_hmac[i].md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), 1);
            return &s_hmac[i].md;
        }
    }
    return NULL;
}

/* Session keys from the master key: AES in counter mode over zeros, from the salt with the label in (RFC 3711 4.3). */
static void derive(mbedtls_aes_context *master, const uint8_t *msalt, uint8_t label, uint8_t *out, size_t n)
{
    uint8_t iv[16] = { 0 }, stream[16], zeros[32] = { 0 };
    size_t off = 0;
    memcpy(iv, msalt, 14);
    iv[7] ^= label;
    mbedtls_aes_crypt_ctr(master, n, &off, iv, stream, zeros, out);
}

void srtp_init(srtp_ctx_t *c, const uint8_t key[SRTP_KEY_LEN])
{
    srtp_free(c);
    memset(c, 0, sizeof(*c));
    mbedtls_aes_context master;
    mbedtls_aes_init(&master);
    mbedtls_aes_setkey_enc(&master, key, 128);
    uint8_t enc[16];
    derive(&master, key + 16, 0x00, enc, sizeof(enc));
    derive(&master, key + 16, 0x01, c->auth, sizeof(c->auth));
    derive(&master, key + 16, 0x02, c->salt, sizeof(c->salt));
    mbedtls_aes_free(&master);
    mbedtls_aes_init(&c->aes);
    mbedtls_aes_setkey_enc(&c->aes, enc, 128);
    memset(enc, 0, sizeof(enc));
    mbedtls_md_context_t *md = md_of(c, true);
    if (md) {
        mbedtls_md_hmac_starts(md, c->auth, sizeof(c->auth));
    }
}

void srtp_free(srtp_ctx_t *c)
{
    for (int i = 0; i < 2; i++) {
        if (s_hmac[i].owner == c) {
            mbedtls_md_free(&s_hmac[i].md);
            s_hmac[i].owner = NULL;
        }
    }
    mbedtls_aes_free(&c->aes);
}

static int header_len(const uint8_t *pkt, int len)
{
    int hdr = 12 + 4 * (pkt[0] & 0x0F);
    if (pkt[0] & 0x10) {
        if (len < hdr + 4) {
            return -1;
        }
        hdr += 4 + 4 * ((pkt[hdr + 2] << 8) | pkt[hdr + 3]);
    }
    return hdr <= len ? hdr : -1;
}

/* The payload's keystream starts from salt ^ SSRC ^ packet index (RFC 3711 4.1.1). */
static void crypt(srtp_ctx_t *c, uint8_t *pkt, int hdr, int len, uint32_t roc, uint16_t seq)
{
    uint8_t iv[16] = { 0 }, stream[16];
    size_t off = 0;
    memcpy(iv, c->salt, 14);
    for (int i = 0; i < 4; i++) {
        iv[4 + i] ^= pkt[8 + i];
        iv[8 + i] ^= roc >> (24 - 8 * i);
    }
    iv[12] ^= seq >> 8;
    iv[13] ^= seq;
    mbedtls_aes_crypt_ctr(&c->aes, len - hdr, &off, iv, stream, pkt + hdr, pkt + hdr);
}

/* HMAC-SHA1 over the packet and the rollover counter; uses 4 bytes past len as scratch. */
static void tag(srtp_ctx_t *c, uint8_t *pkt, int len, uint32_t roc, uint8_t out[20])
{
    mbedtls_md_context_t *md = md_of(c, false);
    pkt[len] = roc >> 24;
    pkt[len + 1] = roc >> 16;
    pkt[len + 2] = roc >> 8;
    pkt[len + 3] = roc;
    mbedtls_md_hmac_reset(md);
    mbedtls_md_hmac_update(md, pkt, len + 4);
    mbedtls_md_hmac_finish(md, out);
}

// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-010] (call audio encrypted and authenticated with SRTP)
int srtp_protect(srtp_ctx_t *c, uint8_t *pkt, int len)
{
    int hdr = header_len(pkt, len);
    if (hdr < 0 || !md_of(c, false)) {
        return -1;
    }
    uint16_t seq = (pkt[2] << 8) | pkt[3];
    if (c->tx_started && seq < c->tx_last && c->tx_last - seq > 0x8000) {
        c->tx_roc++;        // the sequence number wrapped
    }
    c->tx_started = true;
    c->tx_last = seq;
    crypt(c, pkt, hdr, len, c->tx_roc, seq);
    uint8_t mac[20];
    tag(c, pkt, len, c->tx_roc, mac);
    memcpy(pkt + len, mac, SRTP_TAG_LEN);
    return len + SRTP_TAG_LEN;
}

int srtp_unprotect(srtp_ctx_t *c, uint8_t *pkt, int len)
{
    int rlen = len - SRTP_TAG_LEN;
    int hdr = rlen >= 12 ? header_len(pkt, rlen) : -1;
    if (hdr < 0 || !md_of(c, false)) {
        return -1;
    }
    uint16_t seq = (pkt[2] << 8) | pkt[3];
    uint32_t ssrc = (pkt[8] << 24) | (pkt[9] << 16) | (pkt[10] << 8) | pkt[11];
    bool fresh = !c->seen || ssrc != c->ssrc;       // a new stream starts its index at 0

    // The packet's rollover counter, guessed from the highest index so far (RFC 3711 appendix A).
    uint32_t v = 0;
    if (!fresh) {
        v = c->roc;
        if (c->s_l < 32768) {
            if (seq - c->s_l > 32768) {
                v = c->roc - 1;
            }
        } else if (c->s_l - 32768 > seq) {
            v = c->roc + 1;
        }
    }
    uint64_t idx = (uint64_t)v << 16 | seq, cur = (uint64_t)c->roc << 16 | c->s_l;
    if (!fresh && idx <= cur && (cur - idx >= 64 || (c->window >> (cur - idx)) & 1)) {
        return -1;          // replayed, or too old to tell
    }

    uint8_t got[SRTP_TAG_LEN], mac[20];
    memcpy(got, pkt + rlen, SRTP_TAG_LEN);
    tag(c, pkt, rlen, v, mac);
    uint8_t diff = 0;
    for (int i = 0; i < SRTP_TAG_LEN; i++) {
        diff |= got[i] ^ mac[i];        // constant time
    }
    if (diff) {
        return -1;
    }
    crypt(c, pkt, hdr, rlen, v, seq);

    if (fresh) {
        c->seen = true;
        c->ssrc = ssrc;
        c->roc = v;
        c->s_l = seq;
        c->window = 1;
    } else if (idx > cur) {
        uint64_t shift = idx - cur;
        c->window = shift >= 64 ? 1 : (c->window << shift) | 1;
        c->roc = v;
        c->s_l = seq;
    } else {
        c->window |= 1ULL << (cur - idx);
    }
    return rlen;
}
