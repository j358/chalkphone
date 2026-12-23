/* The phone's key, certificate and the ChalkPhone root, in NVS (see identity.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "mbedtls/base64.h"
#include "mbedtls/ecp.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/x509_csr.h"
#include "identity.h"

#define NVS_NAMESPACE   "kidphone"      // pinned (ADR-010), shared with the settings
#define K_KEY           "dev_key"
#define K_CERT          "dev_cert"
#define K_CA            "dev_ca"
#define KEY_DER_MAX     200             // a private key in DER: about 121 bytes for P-256, 167 for P-384

static const char *TAG = "identity";
static identity_t s_id;

static int rng(void *ctx, unsigned char *buf, size_t len)
{
    (void)ctx;
    esp_fill_random(buf, len);          // the hardware RNG (Wi-Fi or the bootloader's entropy source is running)
    return 0;
}

/* Read a blob into a fresh buffer of its own size. NULL when it isn't there. */
static uint8_t *get_blob(nvs_handle_t h, const char *key, size_t *len)
{
    size_t n = 0;
    if (nvs_get_blob(h, key, NULL, &n) != ESP_OK || n == 0) {
        return NULL;
    }
    uint8_t *buf = malloc(n);
    if (buf && nvs_get_blob(h, key, buf, &n) != ESP_OK) {
        free(buf);
        return NULL;
    }
    *len = n;
    return buf;
}

const identity_t *identity_load(void)
{
    static bool loaded;
    if (loaded) {
        return &s_id;
    }
    loaded = true;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        s_id.key = get_blob(h, K_KEY, &s_id.key_len);
        s_id.cert = get_blob(h, K_CERT, &s_id.cert_len);
        s_id.ca = get_blob(h, K_CA, &s_id.ca_len);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Key %s, certificate %s, ChalkPhone root %s", s_id.key ? "stored" : "none",
             s_id.cert ? "stored" : "none", s_id.ca ? "stored" : "none");
    return &s_id;
}

static key_curve_t curve_of(mbedtls_pk_context *pk)
{
    if (mbedtls_pk_get_type(pk) != MBEDTLS_PK_ECKEY) {
        return KEY_NONE;
    }
    mbedtls_ecp_group_id g = mbedtls_pk_ec(*pk)->MBEDTLS_PRIVATE(grp).id;
    return g == MBEDTLS_ECP_DP_SECP256R1 ? KEY_P256 : g == MBEDTLS_ECP_DP_SECP384R1 ? KEY_P384 : KEY_NONE;
}

/* This phone's key from NVS. With make (KEY_P256 or KEY_P384), a new key on that curve is made and stored first when
 * there's none or the stored one is on another curve. */
static int load_key(mbedtls_pk_context *pk, key_curve_t make)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return -1;
    }
    uint8_t der[KEY_DER_MAX];
    size_t n = sizeof(der);
    int ret;
    ret = nvs_get_blob(h, K_KEY, der, &n) == ESP_OK ? mbedtls_pk_parse_key(pk, der, n, NULL, 0, rng, NULL) : -1;
    if (ret == 0 && make != KEY_NONE && curve_of(pk) != make) {
        mbedtls_pk_free(pk);        // the request is for the other curve: replace the key
        mbedtls_pk_init(pk);
        ret = -1;
    }
    if (ret != 0 && make != KEY_NONE) {
        ret = mbedtls_pk_setup(pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if (ret == 0) {
            ret = mbedtls_ecp_gen_key(make == KEY_P384 ? MBEDTLS_ECP_DP_SECP384R1 : MBEDTLS_ECP_DP_SECP256R1,
                                      mbedtls_pk_ec(*pk), rng, NULL);
        }
        int len = ret == 0 ? mbedtls_pk_write_key_der(pk, der, sizeof(der)) : -1;
        // The DER is written at the end of the buffer.
        if (len <= 0 || nvs_set_blob(h, K_KEY, der + sizeof(der) - len, len) != ESP_OK || nvs_commit(h) != ESP_OK) {
            ret = -1;
        } else {
            ESP_LOGI(TAG, "Made this phone's key (ECDSA %s)", make == KEY_P384 ? "P-384" : "P-256");
        }
    }
    memset(der, 0, sizeof(der));
    nvs_close(h);
    return ret;
}

// Verifies: DS-PHN-005 (device-setup) [FR-SEC-019] (key pair made on the phone; only the request leaves it)
esp_err_t identity_csr(const char *number, key_curve_t curve, char *b64, size_t n)
{
    mbedtls_pk_context pk;
    mbedtls_x509write_csr csr;
    mbedtls_pk_init(&pk);
    mbedtls_x509write_csr_init(&csr);
    unsigned char *der = malloc(1024);
    char subject[64];
    snprintf(subject, sizeof(subject), "CN=chalkphone-%s,O=ChalkPhone", number[0] ? number : "unset");
    int len = -1;
    if (der && load_key(&pk, curve) == 0 && mbedtls_x509write_csr_set_subject_name(&csr, subject) == 0) {
        mbedtls_x509write_csr_set_key(&csr, &pk);
        mbedtls_x509write_csr_set_md_alg(&csr, curve == KEY_P384 ? MBEDTLS_MD_SHA384 : MBEDTLS_MD_SHA256);
        len = mbedtls_x509write_csr_der(&csr, der, 1024, rng, NULL);    // also written at the end
    }
    size_t out = 0;
    esp_err_t err = len > 0 && mbedtls_base64_encode((unsigned char *)b64, n, &out, der + 1024 - len, len) == 0
                    ? ESP_OK : ESP_FAIL;
    free(der);
    mbedtls_x509write_csr_free(&csr);
    mbedtls_pk_free(&pk);
    return err;
}

const char *identity_check_cert(const uint8_t *der, size_t len)
{
    mbedtls_x509_crt crt;
    mbedtls_pk_context key;
    mbedtls_x509_crt_init(&crt);
    mbedtls_pk_init(&key);
    const char *why = NULL;
    if (mbedtls_x509_crt_parse_der(&crt, der, len) != 0) {
        why = "not a certificate";
    } else if (load_key(&key, KEY_NONE) != 0) {
        why = "this phone has no key yet (send CSR first)";
    } else if (mbedtls_pk_check_pair(&crt.pk, &key, rng, NULL) != 0) {
        why = "does not match this phone's key";
    }
    mbedtls_pk_free(&key);
    mbedtls_x509_crt_free(&crt);
    return why;
}

key_curve_t identity_key_curve(void)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    key_curve_t c = load_key(&pk, KEY_NONE) == 0 ? curve_of(&pk) : KEY_NONE;
    mbedtls_pk_free(&pk);
    return c;
}

const char *identity_check_ca(const uint8_t *der, size_t len)
{
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    const char *why = NULL;
    if (mbedtls_x509_crt_parse_der(&crt, der, len) != 0) {
        why = "not a certificate";
    } else if (!crt.MBEDTLS_PRIVATE(ca_istrue)) {
        why = "not a CA certificate";
    }
    mbedtls_x509_crt_free(&crt);
    return why;
}

void identity_not_after(const uint8_t *der, size_t len, char *out, size_t n)
{
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    if (mbedtls_x509_crt_parse_der(&crt, der, len) == 0) {
        snprintf(out, n, "%04d-%02d-%02d", crt.valid_to.year, crt.valid_to.mon, crt.valid_to.day);
    } else {
        snprintf(out, n, "?");
    }
    mbedtls_x509_crt_free(&crt);
}

static esp_err_t put(nvs_handle_t h, const char *key, const uint8_t *der, size_t len)
{
    if (len) {
        return nvs_set_blob(h, key, der, len);
    }
    esp_err_t err = nvs_erase_key(h, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

esp_err_t identity_store(const uint8_t *cert, size_t cert_len, const uint8_t *ca, size_t ca_len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = put(h, K_CERT, cert, cert_len);
    if (err == ESP_OK) {
        err = put(h, K_CA, ca, ca_len);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t identity_erase(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    const char *keys[] = { K_KEY, K_CERT, K_CA };
    for (int i = 0; i < 3 && (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND); i++) {
        err = nvs_erase_key(h, keys[i]);
    }
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
