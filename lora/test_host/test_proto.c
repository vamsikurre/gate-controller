#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "proto.h"

static const uint8_t KEY[LR_KEY_LEN]   = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const uint8_t OTHER[LR_KEY_LEN] = { 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1 };

static lr_msg_t cmd_msg(void)
{
    lr_msg_t m = { .type = LR_CMD, .rid = 1, .gate = LR_GATE_BACK, .cmd = LR_CMD_PARTIAL };
    for (int i = 0; i < LR_NONCE_LEN; i++) m.nonce[i] = (uint8_t)i;
    return m;
}

static void test_cmd_roundtrip(void)
{
    lr_msg_t m = cmd_msg(), d;
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&m, KEY, buf);
    assert(n == 20);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK);
    assert(d.type == LR_CMD && d.rid == 1 && d.gate == LR_GATE_BACK && d.cmd == LR_CMD_PARTIAL);
    assert(memcmp(d.nonce, m.nonce, LR_NONCE_LEN) == 0);
}

static void test_each_packet_type_roundtrip(void)
{
    uint8_t buf[LR_MAX_PKT];
    lr_msg_t d;

    lr_msg_t h = { .type = LR_HELLO, .rid = 2 };
    memset(h.chal, 0x5A, LR_NONCE_LEN);
    size_t n = lr_encode(&h, KEY, buf);
    assert(n == 25);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK && d.type == LR_HELLO && d.rid == 2 && d.chal[3] == 0x5A);

    lr_msg_t nn = { .type = LR_NONCE, .rid = 2 };
    memset(nn.chal, 0x5A, LR_NONCE_LEN);
    memset(nn.nonce, 0xA5, LR_NONCE_LEN);
    n = lr_encode(&nn, KEY, buf);
    assert(n == 26);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK && d.type == LR_NONCE && d.nonce[7] == 0xA5 && d.chal[0] == 0x5A);

    lr_msg_t r = { .type = LR_REPLY, .rid = 1, .stage = LR_STAGE_FINAL, .result = LR_RES_CLOSED };
    memset(r.nonce, 0x3C, LR_NONCE_LEN);
    n = lr_encode(&r, KEY, buf);
    assert(n == 24);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK);
    assert(d.type == LR_REPLY && d.stage == LR_STAGE_FINAL && d.result == LR_RES_CLOSED && d.nonce[0] == 0x3C);
}

static void test_hello_carries_battery(void)
{
    uint8_t buf[LR_MAX_PKT];
    lr_msg_t d;
    const uint16_t mv[] = { 3921, 0, 65535 };
    for (int i = 0; i < 3; i++) {
        lr_msg_t h = { .type = LR_HELLO, .rid = 1, .batt_mv = mv[i], .sver = 7, .fw = { 0x64, 0xda, 0x11, 0xa0 } };
        size_t n = lr_encode(&h, KEY, buf);
        assert(n == 25);
        assert(lr_decode(buf, n, KEY, &d) == LR_OK && d.batt_mv == mv[i] && d.sver == 7);
        assert(d.fw[0] == 0x64 && d.fw[1] == 0xda && d.fw[2] == 0x11 && d.fw[3] == 0xa0);
    }
}

static void test_reply_carries_settings(void)
{
    uint8_t buf[LR_MAX_PKT];
    lr_msg_t d;
    lr_msg_t r = { .type = LR_REPLY, .rid = 2, .stage = LR_STAGE_ACK, .result = LR_RES_MOVING,
                   .sver = 4, .s_tx_dbm = 14, .s_dclick_ms = 600 };
    size_t n = lr_encode(&r, KEY, buf);
    assert(n == 24);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK && d.sver == 4 && d.s_tx_dbm == 14 && d.s_dclick_ms == 600);
    r.s_tx_dbm = -3;
    n = lr_encode(&r, KEY, buf);
    assert(lr_decode(buf, n, KEY, &d) == LR_OK && d.s_tx_dbm == -3);
}

static void assert_every_flip_rejected(const lr_msg_t *m)
{
    lr_msg_t d;
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(m, KEY, buf);
    for (size_t i = 0; i < n; i++) {
        uint8_t t[LR_MAX_PKT];
        memcpy(t, buf, n);
        t[i] ^= 0x01;
        assert(lr_decode(t, n, KEY, &d) != LR_OK);
    }
}

static void test_any_flipped_byte_rejected(void)
{
    lr_msg_t m = cmd_msg();
    assert_every_flip_rejected(&m);
    lr_msg_t h = { .type = LR_HELLO, .rid = 1, .batt_mv = 3800, .sver = 2, .fw = { 1, 2, 3, 4 } };
    assert_every_flip_rejected(&h);
    lr_msg_t r = { .type = LR_REPLY, .rid = 1, .stage = LR_STAGE_FINAL, .result = LR_RES_OPEN,
                   .sver = 3, .s_tx_dbm = 10, .s_dclick_ms = 500 };
    assert_every_flip_rejected(&r);
}

static void test_wrong_key_rejected(void)
{
    lr_msg_t m = cmd_msg(), d;
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&m, KEY, buf);
    assert(lr_decode(buf, n, OTHER, &d) == LR_BAD_MAC);
}

static void test_truncated_rejected(void)
{
    lr_msg_t m = cmd_msg(), d;
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&m, KEY, buf);
    assert(lr_decode(buf, n - 1, KEY, &d) == LR_BAD_LEN);
    assert(lr_decode(buf, 0, KEY, &d) == LR_BAD_LEN);
    assert(lr_decode(buf, 1, KEY, &d) == LR_BAD_LEN);
    assert(lr_peek_rid(buf, 1) == -1);
    assert(lr_peek_rid(buf, n) == 1);
}

static void test_type_confusion_rejected(void)
{
    lr_msg_t nn = { .type = LR_NONCE, .rid = 1 }, d;
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&nn, KEY, buf);
    buf[0] = LR_CMD;
    assert(lr_decode(buf, n, KEY, &d) != LR_OK);
    buf[0] = 0x7F;
    assert(lr_decode(buf, n, KEY, &d) == LR_BAD_TYPE);
}

static void test_nonce_challenge_is_signed(void)
{
    /* the NONCE echoes the HELLO's challenge under the MAC: changing it breaks the MAC */
    lr_msg_t nn = { .type = LR_NONCE, .rid = 1 }, d;
    memset(nn.chal, 0x11, LR_NONCE_LEN);
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&nn, KEY, buf);
    buf[2] ^= 0xFF;                      /* first challenge byte */
    assert(lr_decode(buf, n, KEY, &d) == LR_BAD_MAC);
}

static void test_field_range_rejected(void)
{
    lr_msg_t m = cmd_msg(), d;
    m.gate = 2;                         /* lr_encode does not validate */
    uint8_t buf[LR_MAX_PKT];
    size_t n = lr_encode(&m, KEY, buf);
    assert(lr_decode(buf, n, KEY, &d) == LR_BAD_FIELD);

    lr_msg_t r = { .type = LR_REPLY, .rid = 1, .stage = LR_STAGE_ACK, .result = 0 };
    n = lr_encode(&r, KEY, buf);
    assert(lr_decode(buf, n, KEY, &d) == LR_BAD_FIELD);
}

int main(void)
{
    test_cmd_roundtrip();
    test_each_packet_type_roundtrip();
    test_hello_carries_battery();
    test_reply_carries_settings();
    test_any_flipped_byte_rejected();
    test_wrong_key_rejected();
    test_truncated_rejected();
    test_type_confusion_rejected();
    test_nonce_challenge_is_signed();
    test_field_range_rejected();
    puts("test_proto OK");
    return 0;
}
