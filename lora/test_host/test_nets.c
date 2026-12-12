#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nets.h"

static const uint8_t KEY[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const uint8_t NA[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
static const uint8_t NB[8] = { 2, 2, 2, 2, 2, 2, 2, 2 };

static rn_list_t small_list(void)
{
    rn_list_t l;
    memset(&l, 0, sizeof l);
    l.ver = 3; l.n = 3;
    l.relay_ip[0] = 192; l.relay_ip[1] = 168; l.relay_ip[2] = 1; l.relay_ip[3] = 217;
    strcpy(l.net[0].ssid, "home");   strcpy(l.net[0].pass, "secretpw1");
    strcpy(l.net[1].ssid, "gate");   strcpy(l.net[1].pass, "");
    strcpy(l.net[2].ssid, "phone");  strcpy(l.net[2].pass, "hotspot99");
    return l;
}

static rn_list_t big_list(void)
{
    rn_list_t l;
    memset(&l, 0, sizeof l);
    l.ver = 9; l.n = RN_MAX;
    for (int i = 0; i < RN_MAX; i++) {
        memset(l.net[i].ssid, 'a' + i, 32);
        memset(l.net[i].pass, 'A' + i, 63);
    }
    return l;
}

static void test_nets_roundtrip_one_part(void)
{
    rn_list_t l = small_list(), o;
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    assert(rn_make_parts(&l, 1, NA, KEY, parts) == 1);
    rn_asm_start(&a, NA, l.ver);
    assert(rn_asm_add(&a, &parts[0], KEY, &o));
    assert(o.ver == 3 && o.n == 3 && memcmp(o.relay_ip, l.relay_ip, 4) == 0);
    for (int i = 0; i < 3; i++) {
        assert(strcmp(o.net[i].ssid, l.net[i].ssid) == 0);
        assert(strcmp(o.net[i].pass, l.net[i].pass) == 0);
    }
}

static void test_nets_worst_case_parts(void)
{
    rn_list_t l = big_list(), o;
    uint8_t buf[800];
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    static const int order[4] = { 3, 1, 0, 2 };
    assert(rn_serialize(&l, buf, sizeof buf) == 781);
    assert(rn_make_parts(&l, 1, NA, KEY, parts) == 4);
    rn_asm_start(&a, NA, l.ver);
    for (int i = 0; i < 4; i++) {
        assert(parts[i].ct_len <= LR_NETS_CT_MAX);
        bool done = rn_asm_add(&a, &parts[order[i]], KEY, &o);
        assert(done == (i == 3));
    }
    assert(o.n == RN_MAX && memcmp(o.net[7].pass, l.net[7].pass, 63) == 0 && o.ver == 9);
}

static void test_nets_encrypted(void)
{
    rn_list_t l = small_list();
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    assert(rn_make_parts(&l, 1, NA, KEY, parts) == 1);
    size_t pl = strlen(l.net[0].pass);
    for (size_t i = 0; i + pl <= parts[0].ct_len; i++)
        assert(memcmp(parts[0].ct + i, l.net[0].pass, pl) != 0);
}

static void test_nets_empty_list_roundtrip(void)
{
    rn_list_t l, o;
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    memset(&l, 0, sizeof l);
    l.ver = 7;
    assert(rn_make_parts(&l, 1, NA, KEY, parts) == 1);
    rn_asm_start(&a, NA, 7);
    assert(rn_asm_add(&a, &parts[0], KEY, &o));
    assert(o.n == 0 && o.ver == 7);
}

static void test_asm_missing_part(void)
{
    rn_list_t l = big_list(), o, sentinel;
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    memset(&o, 0x77, sizeof o);
    sentinel = o;
    assert(rn_make_parts(&l, 1, NA, KEY, parts) > 1);
    rn_asm_start(&a, NA, l.ver);
    assert(!rn_asm_add(&a, &parts[0], KEY, &o));
    assert(memcmp(&o, &sentinel, sizeof o) == 0);
}

static void test_asm_other_nonce_ignored(void)
{
    rn_list_t l = small_list(), o;
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    assert(rn_make_parts(&l, 1, NB, KEY, parts) == 1);
    rn_asm_start(&a, NA, l.ver);
    assert(!rn_asm_add(&a, &parts[0], KEY, &o));
    assert(a.have == 0);
}

static void test_asm_duplicate_part(void)
{
    rn_list_t l = big_list(), o;
    lr_nets_t parts[LR_NETS_PARTS_MAX];
    rn_asm_t a;
    assert(rn_make_parts(&l, 1, NA, KEY, parts) > 1);
    rn_asm_start(&a, NA, l.ver);
    assert(!rn_asm_add(&a, &parts[0], KEY, &o));
    assert(!rn_asm_add(&a, &parts[0], KEY, &o));
}

static void test_parse_rejects_overrun(void)
{
    rn_list_t l = small_list(), o;
    uint8_t buf[800];
    size_t n = rn_serialize(&l, buf, sizeof buf);
    assert(rn_parse(buf, n, 3, &o));
    assert(!rn_parse(buf, n - 1, 3, &o));
    buf[5] = 33;
    assert(!rn_parse(buf, n, 3, &o));
}

static void test_rank_strongest_first(void)
{
    rn_list_t l;
    rn_seen_t seen[4] = { { "B", -70 }, { "X", -40 }, { "A", -60 }, { "B", -55 } };
    int order[RN_MAX];
    memset(&l, 0, sizeof l);
    l.n = 3;
    strcpy(l.net[0].ssid, "A"); strcpy(l.net[1].ssid, "B"); strcpy(l.net[2].ssid, "C");
    assert(rn_rank(&l, seen, 4, order) == 2);
    assert(order[0] == 1 && order[1] == 0);
}

static void test_learn(void)
{
    rn_list_t l;
    memset(&l, 0, sizeof l);
    assert(rn_learn(&l, "A", "password1") && l.n == 1);
    assert(!rn_learn(&l, "A", "password1"));                       /* identical: no change */
    assert(rn_learn(&l, "A", "password2") && l.n == 1 && strcmp(l.net[0].pass, "password2") == 0);
    for (int i = 1; i < RN_MAX; i++) { char s[4] = { 'B', (char)('0' + i), 0 }; assert(rn_learn(&l, s, "")); }
    assert(l.n == RN_MAX && !rn_learn(&l, "Z", "password1"));      /* full */
}

int main(void)
{
    test_nets_roundtrip_one_part();
    test_nets_worst_case_parts();
    test_nets_encrypted();
    test_nets_empty_list_roundtrip();
    test_asm_missing_part();
    test_asm_other_nonce_ignored();
    test_asm_duplicate_part();
    test_parse_rejects_overrun();
    test_rank_strongest_first();
    test_learn();
    printf("test_nets: all passed\n");
    return 0;
}
