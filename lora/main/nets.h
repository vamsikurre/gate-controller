#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proto.h"

#define RN_MAX 8
typedef struct { char ssid[33]; char pass[64]; } rn_net_t;
typedef struct { uint8_t ver; uint8_t relay_ip[4]; uint8_t n; rn_net_t net[RN_MAX]; } rn_list_t;
typedef struct { uint8_t bssid[6]; uint8_t ch; } rn_hint_t;     /* per list index; ch 0 = unknown */
typedef struct { char ssid[33]; int8_t rssi; } rn_seen_t;        /* one scan result */

/* Plaintext: [relay_ip4][n] then per net [ssid_len][ssid][pass_len][pass]. Returns bytes, 0 if cap too small. */
size_t rn_serialize(const rn_list_t *l, uint8_t *out, size_t cap);
/* Inverse; false on any length overrun, n > RN_MAX, ssid_len 0 or > 32, pass_len > 63, trailing bytes. */
bool rn_parse(const uint8_t *in, size_t len, uint8_t ver, rn_list_t *out);
/* Encryption key: first 16 bytes of HMAC-SHA256(key, "nets"). */
void rn_key(const uint8_t key[16], uint8_t out[16]);
/* Encrypt the list into parts of up to LR_NETS_CT_MAX bytes; counter block = nonce8 || part || 0x00*7.
 * Returns the part count (1..LR_NETS_PARTS_MAX). */
int rn_make_parts(const rn_list_t *l, uint8_t rid, const uint8_t nonce[8], const uint8_t key[16],
                  lr_nets_t parts[LR_NETS_PARTS_MAX]);

typedef struct {
    uint8_t nonce[8], ver, count;
    uint8_t have;                               /* bit per part */
    size_t  len[LR_NETS_PARTS_MAX];
    uint8_t ct[LR_NETS_PARTS_MAX][LR_NETS_CT_MAX];
} rn_asm_t;
void rn_asm_start(rn_asm_t *a, const uint8_t nonce[8], uint8_t ver);
/* Takes a verified part. Ignores parts of another nonce or version, or whose count differs
 * from the first part's. Returns true once every part is in, decrypted and parsed into *out. */
bool rn_asm_add(rn_asm_t *a, const lr_nets_t *p, const uint8_t key[16], rn_list_t *out);

/* List indices of networks heard in the scan, strongest first (best RSSI per SSID). Returns the count. */
int rn_rank(const rn_list_t *l, const rn_seen_t *seen, int n_seen, int order[RN_MAX]);

/* Add ssid/pass to the list, or update the password of an entry with that SSID.
 * Returns true if the list changed; false if already identical or the list is full. */
bool rn_learn(rn_list_t *l, const char *ssid, const char *pass);
