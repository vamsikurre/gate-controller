/* lr_hmac_sha256 on target: HMAC-SHA256 from ESP-IDF's mbedtls. */
#include "mbedtls/md.h"
#include "proto.h"

void lr_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32])
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, key_len, msg, len, out);
}
