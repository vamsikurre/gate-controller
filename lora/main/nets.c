#include "nets.h"
#include <string.h>

#define PLAIN_MAX 800

size_t rn_serialize(const rn_list_t *l, uint8_t *out, size_t cap)
{
    size_t o = 0;
    if (l->n > RN_MAX || cap < 5) return 0;
    memcpy(out, l->relay_ip, 4);
    out[4] = l->n;
    o = 5;
    for (int i = 0; i < l->n; i++) {
        size_t sl = strlen(l->net[i].ssid), pl = strlen(l->net[i].pass);
        if (sl == 0 || sl > 32 || pl > 63 || o + 2 + sl + pl > cap) return 0;
        out[o++] = (uint8_t)sl;
        memcpy(out + o, l->net[i].ssid, sl); o += sl;
        out[o++] = (uint8_t)pl;
        memcpy(out + o, l->net[i].pass, pl); o += pl;
    }
    return o;
}

bool rn_parse(const uint8_t *in, size_t len, uint8_t ver, rn_list_t *out)
{
    rn_list_t t;
    memset(&t, 0, sizeof t);
    if (len < 5 || in[4] > RN_MAX) return false;
    t.ver = ver;
    memcpy(t.relay_ip, in, 4);
    t.n = in[4];
    size_t o = 5;
    for (int i = 0; i < t.n; i++) {
        if (o >= len) return false;
        size_t sl = in[o++];
        if (sl == 0 || sl > 32 || o + sl + 1 > len) return false;
        memcpy(t.net[i].ssid, in + o, sl); o += sl;
        size_t pl = in[o++];
        if (pl > 63 || o + pl > len) return false;
        memcpy(t.net[i].pass, in + o, pl); o += pl;
    }
    if (o != len) return false;
    *out = t;
    return true;
}

void rn_key(const uint8_t key[16], uint8_t out[16])
{
    uint8_t h[32];
    lr_hmac_sha256(key, 16, (const uint8_t *)"nets", 4, h);
    memcpy(out, h, 16);
}

static void iv_for(const uint8_t nonce[8], uint8_t part, uint8_t iv[16])
{
    memset(iv, 0, 16);
    memcpy(iv, nonce, 8);
    iv[8] = part;
}

int rn_make_parts(const rn_list_t *l, uint8_t rid, const uint8_t nonce[8], const uint8_t key[16],
                  lr_nets_t parts[LR_NETS_PARTS_MAX])
{
    uint8_t plain[PLAIN_MAX], k[16], iv[16];
    size_t n = rn_serialize(l, plain, sizeof plain);
    if (n == 0) return 0;
    int count = (int)((n + LR_NETS_CT_MAX - 1) / LR_NETS_CT_MAX);
    if (count > LR_NETS_PARTS_MAX) return 0;
    rn_key(key, k);
    for (int i = 0; i < count; i++) {
        lr_nets_t *p = &parts[i];
        size_t off = (size_t)i * LR_NETS_CT_MAX, len = n - off < LR_NETS_CT_MAX ? n - off : LR_NETS_CT_MAX;
        memset(p, 0, sizeof *p);
        p->rid = rid;
        memcpy(p->nonce, nonce, 8);
        p->ver = l->ver;
        p->part = (uint8_t)i;
        p->count = (uint8_t)count;
        memcpy(p->ct, plain + off, len);
        p->ct_len = len;
        iv_for(nonce, (uint8_t)i, iv);
        lr_aes128_ctr(k, iv, p->ct, len);
    }
    return count;
}

void rn_asm_start(rn_asm_t *a, const uint8_t nonce[8], uint8_t ver)
{
    memset(a, 0, sizeof *a);
    memcpy(a->nonce, nonce, 8);
    a->ver = ver;
}

bool rn_asm_add(rn_asm_t *a, const lr_nets_t *p, const uint8_t key[16], rn_list_t *out)
{
    if (memcmp(p->nonce, a->nonce, 8) != 0 || p->ver != a->ver) return false;
    if (p->count == 0 || p->count > LR_NETS_PARTS_MAX || p->part >= p->count || p->ct_len > LR_NETS_CT_MAX)
        return false;
    if (a->have && p->count != a->count) return false;
    if (a->have & (1u << p->part)) return false;
    a->count = p->count;
    memcpy(a->ct[p->part], p->ct, p->ct_len);
    a->len[p->part] = p->ct_len;
    a->have |= (uint8_t)(1u << p->part);
    if (a->have != (1u << a->count) - 1) return false;

    uint8_t plain[PLAIN_MAX], k[16], iv[16];
    size_t n = 0;
    rn_key(key, k);
    for (int i = 0; i < a->count; i++) {
        if (n + a->len[i] > sizeof plain) return false;
        memcpy(plain + n, a->ct[i], a->len[i]);
        iv_for(a->nonce, (uint8_t)i, iv);
        lr_aes128_ctr(k, iv, plain + n, a->len[i]);
        n += a->len[i];
    }
    return rn_parse(plain, n, a->ver, out);
}

int rn_rank(const rn_list_t *l, const rn_seen_t *seen, int n_seen, int order[RN_MAX])
{
    int best[RN_MAX], cnt = 0;
    for (int i = 0; i < l->n && i < RN_MAX; i++) {
        int b = -1000;
        bool heard = false;
        for (int s = 0; s < n_seen; s++)
            if (strcmp(seen[s].ssid, l->net[i].ssid) == 0 && (!heard || seen[s].rssi > b)) {
                b = seen[s].rssi;
                heard = true;
            }
        if (!heard) continue;
        int j = cnt++;
        while (j > 0 && best[j - 1] < b) { best[j] = best[j - 1]; order[j] = order[j - 1]; j--; }
        best[j] = b;
        order[j] = i;
    }
    return cnt;
}

bool rn_learn(rn_list_t *l, const char *ssid, const char *pass)
{
    int i = 0;
    while (i < l->n && strcmp(l->net[i].ssid, ssid) != 0) i++;
    if (i == l->n) {
        if (l->n >= RN_MAX) return false;
        l->n++;
        strcpy(l->net[i].ssid, ssid);
    } else if (strcmp(l->net[i].pass, pass) == 0) {
        return false;
    }
    strcpy(l->net[i].pass, pass);
    return true;
}
