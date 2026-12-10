#include <string.h>
#include "proto.h"

/* Bytes before the MAC, per type; 0 = unknown type. */
static size_t body_len(uint8_t type)
{
    switch (type) {
    case LR_HELLO: return 2 + LR_NONCE_LEN + 3 + 4 + 1;  /* chal, batt_mv, sver, fw, nver */
    case LR_NONCE: return 2 + 2 * LR_NONCE_LEN;          /* chal, nonce */
    case LR_CMD:   return 4 + LR_NONCE_LEN;
    case LR_REPLY: return 4 + LR_NONCE_LEN + 4 + 1;      /* nonce, settings block, nver */
    default:       return 0;
    }
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *p)  { return (uint16_t)(p[0] | (p[1] << 8)); }

size_t lr_encode(const lr_msg_t *m, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_MAX_PKT])
{
    size_t n = 0;
    out[n++] = m->type;
    out[n++] = m->rid;
    if (m->type == LR_CMD)   { out[n++] = m->gate;  out[n++] = m->cmd; }
    if (m->type == LR_REPLY) { out[n++] = m->stage; out[n++] = m->result; }
    if (m->type == LR_HELLO || m->type == LR_NONCE) { memcpy(out + n, m->chal, LR_NONCE_LEN); n += LR_NONCE_LEN; }
    if (m->type != LR_HELLO) { memcpy(out + n, m->nonce, LR_NONCE_LEN); n += LR_NONCE_LEN; }
    if (m->type == LR_HELLO) {
        put16(out + n, m->batt_mv);
        n += 2;
        out[n++] = m->sver;
        memcpy(out + n, m->fw, 4);
        n += 4;
        out[n++] = m->nver;
    }
    if (m->type == LR_REPLY) {
        out[n++] = m->sver;
        out[n++] = (uint8_t)m->s_tx_dbm;
        put16(out + n, m->s_dclick_ms);
        n += 2;
        out[n++] = m->nver;
    }

    uint8_t mac[32];
    lr_hmac_sha256(key, LR_KEY_LEN, out, n, mac);
    memcpy(out + n, mac, LR_MAC_LEN);
    return n + LR_MAC_LEN;
}

lr_err_t lr_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_msg_t *out)
{
    if (len < 1) return LR_BAD_LEN;
    size_t body = body_len(buf[0]);
    if (body == 0) return LR_BAD_TYPE;
    if (len != body + LR_MAC_LEN) return LR_BAD_LEN;

    uint8_t mac[32], diff = 0;
    lr_hmac_sha256(key, LR_KEY_LEN, buf, body, mac);
    for (size_t i = 0; i < LR_MAC_LEN; i++) diff |= (uint8_t)(mac[i] ^ buf[body + i]);
    if (diff) return LR_BAD_MAC;

    lr_msg_t m = { .type = buf[0], .rid = buf[1] };
    size_t n = 2;
    if (m.type == LR_CMD) {
        m.gate = buf[n++];
        m.cmd = buf[n++];
        if (m.gate > LR_GATE_BACK || m.cmd > LR_CMD_PARTIAL) return LR_BAD_FIELD;
    }
    if (m.type == LR_REPLY) {
        m.stage = buf[n++];
        m.result = buf[n++];
        if (m.stage > LR_STAGE_FINAL || m.result < LR_RES_MOVING || m.result > LR_RES_FAULT) return LR_BAD_FIELD;
    }
    if (m.type == LR_HELLO || m.type == LR_NONCE) { memcpy(m.chal, buf + n, LR_NONCE_LEN); n += LR_NONCE_LEN; }
    if (m.type != LR_HELLO) { memcpy(m.nonce, buf + n, LR_NONCE_LEN); n += LR_NONCE_LEN; }
    if (m.type == LR_HELLO) { m.batt_mv = get16(buf + n); m.sver = buf[n + 2]; memcpy(m.fw, buf + n + 3, 4); m.nver = buf[n + 7]; }
    if (m.type == LR_REPLY) {
        m.sver = buf[n];
        m.s_tx_dbm = (int8_t)buf[n + 1];
        m.s_dclick_ms = get16(buf + n + 2);
        m.nver = buf[n + 4];
    }
    *out = m;
    return LR_OK;
}

int lr_peek_rid(const uint8_t *buf, size_t len)
{
    return len < 2 ? -1 : buf[1];
}

size_t lr_nets_encode(const lr_nets_t *p, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_NETS_MAX])
{
    size_t n = 0;
    out[n++] = LR_NETS;
    out[n++] = p->rid;
    memcpy(out + n, p->nonce, LR_NONCE_LEN);
    n += LR_NONCE_LEN;
    out[n++] = p->ver;
    out[n++] = p->part;
    out[n++] = p->count;
    memcpy(out + n, p->ct, p->ct_len);
    n += p->ct_len;

    uint8_t mac[32];
    lr_hmac_sha256(key, LR_KEY_LEN, out, n, mac);
    memcpy(out + n, mac, LR_MAC_LEN);
    return n + LR_MAC_LEN;
}

lr_err_t lr_nets_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_nets_t *out)
{
    if (len < 1 || buf[0] != LR_NETS) return len < 1 ? LR_BAD_LEN : LR_BAD_TYPE;
    if (len < LR_NETS_HDR + 1 + LR_MAC_LEN || len > LR_NETS_MAX) return LR_BAD_LEN;

    size_t body = len - LR_MAC_LEN;
    uint8_t mac[32], diff = 0;
    lr_hmac_sha256(key, LR_KEY_LEN, buf, body, mac);
    for (size_t i = 0; i < LR_MAC_LEN; i++) diff |= (uint8_t)(mac[i] ^ buf[body + i]);
    if (diff) return LR_BAD_MAC;

    lr_nets_t p = { .rid = buf[1], .ver = buf[10], .part = buf[11], .count = buf[12], .ct_len = body - LR_NETS_HDR };
    if (p.count < 1 || p.count > LR_NETS_PARTS_MAX || p.part >= p.count || p.ver == 0) return LR_BAD_FIELD;
    memcpy(p.nonce, buf + 2, LR_NONCE_LEN);
    memcpy(p.ct, buf + LR_NETS_HDR, p.ct_len);
    *out = p;
    return LR_OK;
}
