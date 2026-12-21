/* SIP digest authentication (RFC 2617 / 3261, MD5, qop=auth or none). */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * Build a complete "Authorization: Digest ...\r\n" (or "Proxy-Authorization: ...") header line
 * answering `challenge` (the WWW-/Proxy-Authenticate value). nc is the nonce count (1 for a fresh nonce).
 * Returns false if the challenge isn't an MD5 digest challenge.
 */
bool digest_authorization(const char *hdr_name, const char *challenge, const char *user, const char *password,
                          const char *method, const char *uri, unsigned nc, char *out, size_t n);
