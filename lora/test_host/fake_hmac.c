/* Host stand-in for lr_hmac_sha256 (the target uses mbedtls). Not a real MAC:
 * a keyed FNV-1a mix where every output byte depends on the key and on every
 * message byte, so tests catch a MAC that skips bytes or ignores the key. */
#include <stddef.h>
#include <stdint.h>
#include "proto.h"

void lr_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32])
{
    for (int o = 0; o < 32; o++) {
        uint32_t h = 2166136261u ^ (uint32_t)o;
        for (size_t i = 0; i < key_len; i++) { h ^= key[i]; h *= 16777619u; }
        for (size_t i = 0; i < len; i++)     { h ^= msg[i]; h *= 16777619u; }
        out[o] = (uint8_t)(h ^ (h >> 8) ^ (h >> 16) ^ (h >> 24));
    }
}
