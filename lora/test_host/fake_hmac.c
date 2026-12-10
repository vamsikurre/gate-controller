/* Host stand-in for lr_hmac_sha256 (the target uses mbedtls). Not a real MAC:
 * a keyed FNV-1a mix where every output byte depends on the key and on every
 * message byte, so tests catch a MAC that skips bytes or ignores the key. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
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

/* Not AES: XOR with HMAC-fake blocks keyed on iv || block index, so tests see a keyed, symmetric stream. */
void lr_aes128_ctr(const uint8_t key[16], const uint8_t iv[16], uint8_t *buf, size_t len)
{
    for (size_t j = 0; j * 32 < len; j++) {
        uint8_t in[17], ks[32];
        memcpy(in, iv, 16);
        in[16] = (uint8_t)j;
        lr_hmac_sha256(key, 16, in, sizeof in, ks);
        for (size_t i = 0; i < 32 && j * 32 + i < len; i++) buf[j * 32 + i] ^= ks[i];
    }
}
