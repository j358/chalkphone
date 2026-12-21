#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "sip_msg.h"
#include "digest.h"

/* MD5 of "a:b[:c...]" pieces, as 32 lowercase hex chars. */
static void md5_hex(char out[33], int count, ...)
{
    md5_context_t ctx;
    esp_rom_md5_init(&ctx);
    va_list ap;
    va_start(ap, count);
    for (int i = 0; i < count; i++) {
        const char *s = va_arg(ap, const char *);
        if (i) {
            esp_rom_md5_update(&ctx, ":", 1);
        }
        esp_rom_md5_update(&ctx, s, strlen(s));
    }
    va_end(ap);
    uint8_t d[ESP_ROM_MD5_DIGEST_LEN];
    esp_rom_md5_final(d, &ctx);
    for (int i = 0; i < ESP_ROM_MD5_DIGEST_LEN; i++) {
        sprintf(out + 2 * i, "%02x", d[i]);
    }
}

bool digest_authorization(const char *hdr_name, const char *challenge, const char *user, const char *password,
                          const char *method, const char *uri, unsigned nc, char *out, size_t n)
{
    if (strncasecmp(challenge, "Digest", 6) != 0) {
        return false;
    }
    char algorithm[16] = "MD5";
    sip_param(challenge, "algorithm", algorithm, sizeof(algorithm));
    if (strcasecmp(algorithm, "MD5") != 0) {
        return false;
    }
    char realm[64], nonce[128], opaque[128] = "", qop[32] = "";
    if (!sip_param(challenge, "realm", realm, sizeof(realm)) || !sip_param(challenge, "nonce", nonce, sizeof(nonce))) {
        return false;
    }
    sip_param(challenge, "opaque", opaque, sizeof(opaque));
    sip_param(challenge, "qop", qop, sizeof(qop));
    bool use_qop = strcasestr(qop, "auth") != NULL;     // "auth" or "auth,auth-int": use auth

    char ha1[33], ha2[33], resp[33];
    md5_hex(ha1, 3, user, realm, password);
    md5_hex(ha2, 2, method, uri);

    char ncs[9], cnonce[17];
    snprintf(ncs, sizeof(ncs), "%08x", nc);
    snprintf(cnonce, sizeof(cnonce), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    if (use_qop) {
        md5_hex(resp, 6, ha1, nonce, ncs, cnonce, "auth", ha2);
    } else {
        md5_hex(resp, 3, ha1, nonce, ha2);
    }

    int w = snprintf(out, n, "%s: Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", response=\"%s\", algorithm=MD5",
                     hdr_name, user, realm, nonce, uri, resp);
    if (use_qop) {
        w += snprintf(out + w, n - (size_t)w, ", qop=auth, nc=%s, cnonce=\"%s\"", ncs, cnonce);
    }
    if (opaque[0]) {
        w += snprintf(out + w, n - (size_t)w, ", opaque=\"%s\"", opaque);
    }
    snprintf(out + w, n - (size_t)w, "\r\n");
    return true;
}
