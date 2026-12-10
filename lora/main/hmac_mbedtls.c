/* Target crypto through PSA (mbedTLS 4 in ESP-IDF 6 made mbedtls_md_hmac private): lr_hmac_sha256
 * and lr_aes128_ctr. The host tests use fake_hmac.c, so the first call of each checks itself
 * against a known vector (RFC 4231 #2, NIST SP 800-38A F.5.1). Any crypto failure aborts (reboot):
 * returning a placeholder MAC would let a forged packet carrying that same placeholder verify. */
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "psa/crypto.h"
#include "proto.h"

static void fail(const char *what)
{
    ESP_LOGE("hmac", "crypto %s failed: rebooting rather than trust unchecked crypto", what);
    abort();
}

static void hmac(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32])
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    mbedtls_svc_key_id_t id;
    size_t got = 0;
    if (psa_crypto_init() != PSA_SUCCESS || psa_import_key(&a, key, key_len, &id) != PSA_SUCCESS) fail("key import");
    psa_status_t st = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, len, out, 32, &got);
    psa_destroy_key(id);
    if (st != PSA_SUCCESS || got != 32) fail("mac compute");
}

void lr_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32])
{
    static bool checked;
    if (!checked) {
        static const uint8_t want[32] = {
            0x5b, 0xdc, 0xc1, 0x46, 0xbf, 0x60, 0x75, 0x4e, 0x6a, 0x04, 0x24, 0x26, 0x08, 0x95, 0x75, 0xc7,
            0x5a, 0x00, 0x3f, 0x08, 0x9d, 0x27, 0x39, 0x83, 0x9d, 0xec, 0x58, 0xb9, 0x64, 0xec, 0x38, 0x43,
        };
        uint8_t mac[32];
        static const char data[] = "what do ya want for nothing?";
        hmac((const uint8_t *)"Jefe", 4, (const uint8_t *)data, sizeof data - 1, mac);
        if (memcmp(mac, want, sizeof want) != 0) fail("self-test (RFC 4231 #2)");
        checked = true;
    }
    hmac(key, key_len, msg, len, out);
}

static void ctr(const uint8_t key[16], const uint8_t iv[16], uint8_t *buf, size_t len)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_AES);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT);
    psa_set_key_algorithm(&a, PSA_ALG_CTR);
    mbedtls_svc_key_id_t id;
    if (psa_crypto_init() != PSA_SUCCESS || psa_import_key(&a, key, 16, &id) != PSA_SUCCESS) fail("key import");
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    size_t got = 0, fin = 0;
    psa_status_t st = psa_cipher_encrypt_setup(&op, id, PSA_ALG_CTR);
    if (st == PSA_SUCCESS) st = psa_cipher_set_iv(&op, iv, 16);
    if (st == PSA_SUCCESS) st = psa_cipher_update(&op, buf, len, buf, len, &got);   /* in place: same-length stream */
    if (st == PSA_SUCCESS) st = psa_cipher_finish(&op, buf + got, len - got, &fin);
    if (st != PSA_SUCCESS) psa_cipher_abort(&op);
    psa_destroy_key(id);
    if (st != PSA_SUCCESS || got + fin != len) fail("ctr");
}

void lr_aes128_ctr(const uint8_t key[16], const uint8_t iv[16], uint8_t *buf, size_t len)
{
    static bool checked;
    if (!checked) {
        static const uint8_t k[16] = { 0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6, 0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c };
        static const uint8_t c[16] = { 0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff };
        static const uint8_t want[16] = { 0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26, 0x1b, 0xef, 0x68, 0x64, 0x99, 0x0d, 0xb6, 0xce };
        uint8_t t[16] = { 0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a };
        ctr(k, c, t, sizeof t);
        if (memcmp(t, want, sizeof want) != 0) fail("self-test (NIST 800-38A F.5.1)");
        checked = true;
    }
    ctr(key, iv, buf, len);
}
