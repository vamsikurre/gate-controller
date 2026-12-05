/* lr_hmac_sha256 on target: HMAC-SHA256 through PSA crypto (mbedTLS 4 in ESP-IDF 6 made
 * mbedtls_md_hmac private). The host tests use fake_hmac.c, so the first call checks
 * itself against RFC 4231 test case 2. Any crypto failure aborts (reboot): returning a
 * placeholder MAC would let a forged packet carrying that same placeholder verify. */
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "psa/crypto.h"
#include "proto.h"

static void fail(const char *what)
{
    ESP_LOGE("hmac", "HMAC-SHA256 %s failed: rebooting rather than trust an unchecked MAC", what);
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
