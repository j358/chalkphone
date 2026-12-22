/*
 * The phone's identity for mutual TLS (DS-PHN-005, DS-SEC-002): its own ECDSA P-256 key, made on the phone and
 * never sent anywhere; the certificate the server's issuing CA signed for it; and the ChalkPhone root it checks the
 * server against. All three are DER blobs in NVS, next to the settings.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define IDENTITY_DER_MAX    1536        // a P-256 leaf or root is 500-700 bytes

typedef struct {
    const uint8_t *key, *cert, *ca;     // NULL when not stored
    size_t key_len, cert_len, ca_len;
} identity_t;

/* What's stored, read from NVS on the first call. The buffers stay valid for the life of the program. */
const identity_t *identity_load(void);

/* A certificate request for this phone's key, base64 DER. Makes and stores the key first if there's none. */
esp_err_t identity_csr(const char *number, char *b64, size_t n);

/* Checks before storing. NULL when fine, else the reason, for an ERR reply. */
const char *identity_check_cert(const uint8_t *der, size_t len);   // parses, and matches this phone's key
const char *identity_check_ca(const uint8_t *der, size_t len);     // parses, and is a CA

/* "YYYY-MM-DD" the certificate stops being valid, for SHOW. */
void identity_not_after(const uint8_t *der, size_t len, char *out, size_t n);

/* Write the certificate and root (len 0 erases one). */
esp_err_t identity_store(const uint8_t *cert, size_t cert_len, const uint8_t *ca, size_t ca_len);

/* Factory reset: erase the key, certificate and root. */
esp_err_t identity_erase(void);
