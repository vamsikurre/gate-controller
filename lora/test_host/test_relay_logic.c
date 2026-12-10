#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "relay_logic.h"

static void nonce_of(uint8_t n[LR_NONCE_LEN], uint8_t v) { memset(n, v, LR_NONCE_LEN); }

static void test_nonce_fresh_then_duplicate(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t a[LR_NONCE_LEN];
    nonce_of(a, 0x11);
    rl_nonce_issue(&s, a, 1000);
    assert(rl_nonce_check(&s, a, 1500) == RL_FRESH);
    assert(rl_nonce_check(&s, a, 1600) == RL_DUPLICATE);
}

static void test_nonce_expired(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t a[LR_NONCE_LEN];
    nonce_of(a, 0x22);
    rl_nonce_issue(&s, a, 1000);
    assert(rl_nonce_check(&s, a, 11000) == RL_REJECT);
    rl_nonce_issue(&s, a, 1000);
    assert(rl_nonce_check(&s, a, 10999) == RL_FRESH);
}

static void test_nonce_reissue_voids_old(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t a[LR_NONCE_LEN], b[LR_NONCE_LEN];
    nonce_of(a, 0x33);
    nonce_of(b, 0x44);
    rl_nonce_issue(&s, a, 0);
    rl_nonce_issue(&s, b, 10);
    assert(rl_nonce_check(&s, a, 20) == RL_REJECT);
    assert(rl_nonce_check(&s, b, 20) == RL_FRESH);
}

static void test_nonce_zeroed_slot_rejects(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t z[LR_NONCE_LEN] = {0};
    assert(rl_nonce_check(&s, z, 0) == RL_REJECT);
}

static void test_nonce_ttl_across_wrap(void)
{
    /* an unused nonce must never come back to life when a 32-bit ms counter would wrap */
    rl_nonce_slot_t s = {0};
    uint8_t a[LR_NONCE_LEN];
    nonce_of(a, 0x55);
    rl_nonce_issue(&s, a, 1000);
    assert(rl_nonce_check(&s, a, 1000ULL + (1ULL << 32) + 100) == RL_REJECT);
    rl_nonce_issue(&s, a, 0xFFFFFF00ULL);
    assert(rl_nonce_check(&s, a, 0x100000500ULL) == RL_FRESH);   /* 1536 ms later */
}

static void test_parse_status_ok(void)
{
    gate_status_t st;
    assert(rl_parse_status("pos=closed move=none result=reached busy=0\n", &st));
    assert(st.pos == GS_POS_CLOSED && st.move == GS_MOVE_NONE && st.result == GS_RES_REACHED && !st.busy);
    assert(rl_parse_status("pos=partial move=opening result=none busy=1\n", &st));
    assert(st.pos == GS_POS_PARTIAL && st.move == GS_MOVE_OPENING && st.result == GS_RES_NONE && st.busy);
}

static void test_parse_status_bad(void)
{
    gate_status_t st;
    assert(!rl_parse_status("", &st));
    assert(!rl_parse_status("pos=open", &st));
    assert(!rl_parse_status("pos=sideways move=none result=none busy=0", &st));
    assert(!rl_parse_status("pos=open move=none result=none busy=7", &st));
}

static gate_status_t gs(gs_pos_t p, gs_move_t m)
{
    gate_status_t st = { .pos = p, .move = m, .result = GS_RES_NONE, .busy = false };
    return st;
}

static void expect(lr_cmd_t cmd, gate_status_t st, rl_action_t act, int imm)
{
    lr_result_t r = (lr_result_t)0;
    assert(rl_decide(cmd, &st, &r) == act);
    assert((int)r == imm);
}

static void test_decide_already_there(void)
{
    expect(LR_CMD_OPEN,  gs(GS_POS_OPEN,   GS_MOVE_NONE), RL_ACT_NONE, LR_RES_OPEN);
    expect(LR_CMD_CLOSE, gs(GS_POS_CLOSED, GS_MOVE_NONE), RL_ACT_NONE, LR_RES_CLOSED);
}

static void test_decide_matrix(void)
{
    /* not moving: send the command (partial at open still sent: gate closes first) */
    expect(LR_CMD_OPEN,    gs(GS_POS_CLOSED,  GS_MOVE_NONE), RL_ACT_OPEN, 0);
    expect(LR_CMD_OPEN,    gs(GS_POS_PARTIAL, GS_MOVE_NONE), RL_ACT_OPEN, 0);
    expect(LR_CMD_CLOSE,   gs(GS_POS_OPEN,    GS_MOVE_NONE), RL_ACT_CLOSE, 0);
    expect(LR_CMD_CLOSE,   gs(GS_POS_PARTIAL, GS_MOVE_NONE), RL_ACT_CLOSE, 0);
    expect(LR_CMD_PARTIAL, gs(GS_POS_CLOSED,  GS_MOVE_NONE), RL_ACT_PARTIAL, 0);
    expect(LR_CMD_PARTIAL, gs(GS_POS_OPEN,    GS_MOVE_NONE), RL_ACT_PARTIAL, 0);
    expect(LR_CMD_OPEN,    gs(GS_POS_UNKNOWN, GS_MOVE_NONE), RL_ACT_OPEN, 0);
    /* opposite direction while moving: stop */
    expect(LR_CMD_CLOSE,   gs(GS_POS_PARTIAL, GS_MOVE_OPENING), RL_ACT_STOP, 0);
    expect(LR_CMD_OPEN,    gs(GS_POS_PARTIAL, GS_MOVE_CLOSING), RL_ACT_STOP, 0);
    expect(LR_CMD_PARTIAL, gs(GS_POS_PARTIAL, GS_MOVE_CLOSING), RL_ACT_STOP, 0);
    /* same direction while moving: nothing to send, report moving */
    expect(LR_CMD_OPEN,    gs(GS_POS_PARTIAL, GS_MOVE_OPENING), RL_ACT_NONE, LR_RES_MOVING);
    expect(LR_CMD_PARTIAL, gs(GS_POS_PARTIAL, GS_MOVE_OPENING), RL_ACT_NONE, LR_RES_MOVING);
    expect(LR_CMD_CLOSE,   gs(GS_POS_PARTIAL, GS_MOVE_CLOSING), RL_ACT_NONE, LR_RES_MOVING);
}

static void test_decide_busy_never_already_there(void)
{
    /* busy at an end (e.g. a CLOSE pulse just started at pos=open): send, let the gate decide */
    gate_status_t st = { .pos = GS_POS_OPEN, .move = GS_MOVE_NONE, .result = GS_RES_NONE, .busy = true };
    lr_result_t r = (lr_result_t)0;
    assert(rl_decide(LR_CMD_OPEN, &st, &r) == RL_ACT_OPEN);
    assert(r == 0);
}

static void test_job_same_command_joins(void)
{
    rl_job_t j = {0};
    uint8_t a[LR_NONCE_LEN];
    nonce_of(a, 9);
    assert(!rl_job_joins(&j, LR_CMD_OPEN));
    rl_job_add(&j, 1, a, 100, LR_CMD_OPEN);
    assert(rl_job_joins(&j, LR_CMD_OPEN));
    assert(!rl_job_joins(&j, LR_CMD_CLOSE));
}

static void final_is(gs_pos_t p, gs_res_t res, bool busy, gs_move_t m, bool done, int want)
{
    gate_status_t st = { .pos = p, .move = m, .result = res, .busy = busy };
    lr_result_t r = (lr_result_t)0;
    assert(rl_final(&st, &r) == done);
    if (done) assert((int)r == want);
}

static void test_final_mapping(void)
{
    final_is(GS_POS_OPEN,    GS_RES_REACHED,    false, GS_MOVE_NONE, true, LR_RES_OPEN);
    final_is(GS_POS_CLOSED,  GS_RES_REACHED,    false, GS_MOVE_NONE, true, LR_RES_CLOSED);
    final_is(GS_POS_PARTIAL, GS_RES_REACHED,    false, GS_MOVE_NONE, true, LR_RES_FAULT);
    final_is(GS_POS_PARTIAL, GS_RES_STOPPED,    false, GS_MOVE_NONE, true, LR_RES_STOPPED);
    final_is(GS_POS_PARTIAL, GS_RES_TIMEOUT,    false, GS_MOVE_NONE, true, LR_RES_FAULT);
    final_is(GS_POS_PARTIAL, GS_RES_OBSTRUCTED, false, GS_MOVE_NONE, true, LR_RES_FAULT);
    final_is(GS_POS_PARTIAL, GS_RES_NONE,       false, GS_MOVE_NONE, false, 0);
    final_is(GS_POS_CLOSED,  GS_RES_REACHED,    true,  GS_MOVE_NONE, false, 0);   /* partial's close-first phase */
    final_is(GS_POS_PARTIAL, GS_RES_REACHED,    false, GS_MOVE_OPENING, false, 0);
}

static void test_job_two_requesters_both_notified(void)
{
    rl_job_t j = {0};
    uint8_t a[LR_NONCE_LEN], b[LR_NONCE_LEN], c[LR_NONCE_LEN];
    nonce_of(a, 1); nonce_of(b, 2); nonce_of(c, 3);
    rl_job_add(&j, 1, a, 100, LR_CMD_OPEN);
    assert(j.active && j.started_ms == 100 && j.n == 1);
    rl_job_add(&j, 2, b, 200, LR_CMD_OPEN);
    assert(j.n == 2 && j.started_ms == 100);
    rl_job_add(&j, 1, c, 300, LR_CMD_OPEN);
    assert(j.n == 2);
    int found = 0;
    for (int i = 0; i < j.n; i++) {
        if (j.req[i].rid == 1) { assert(memcmp(j.req[i].nonce, c, LR_NONCE_LEN) == 0); found++; }
        if (j.req[i].rid == 2) { assert(memcmp(j.req[i].nonce, b, LR_NONCE_LEN) == 0); found++; }
    }
    assert(found == 2);
}

static void test_slots(void)
{
    bool use[4] = { true, false, true, false };
    assert(rl_slot_lowest_free(use, 4) == 1);
    bool full[2] = { true, true };
    assert(rl_slot_lowest_free(full, 2) == -1);
    uint8_t zero[16] = { 0 }, some[16] = { 0 };
    some[7] = 1;
    assert(!rl_slot_migrate(zero) && rl_slot_migrate(some));
}

static void test_job_three_remotes(void)
{
    rl_job_t j = { 0 };
    uint8_t n[LR_NONCE_LEN] = { 0 };
    rl_job_add(&j, 1, n, 0, LR_CMD_OPEN);
    rl_job_add(&j, 2, n, 0, LR_CMD_OPEN);
    rl_job_add(&j, 3, n, 0, LR_CMD_OPEN);
    assert(j.n == 3);
}

/* Record slot: local id 0 (buttons/console) after the 16 remotes. */
static void test_rec_index(void)
{
    assert(rl_rec_index(0) == 16);
    assert(rl_rec_index(1) == 0);
    assert(rl_rec_index(16) == 15);
    assert(rl_rec_index(17) == -1);
    assert(rl_rec_index(-1) == -1);
}

static void test_hello_repeat_same_nonce(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    assert(rl_nonce_hello(&s, ch, f1, 0, out, false) == RL_HELLO_NEW && memcmp(out, f1, 8) == 0);
    assert(rl_nonce_hello(&s, ch, f2, 6000, out, false) == RL_HELLO_REPEAT && memcmp(out, f1, 8) == 0);
    assert(rl_nonce_check(&s, f1, 15000) == RL_FRESH);          /* TTL restarted at 6000 */
}

static void test_hello_repeat_cap(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, ch, f1, 0, out, false);
    rl_nonce_hello(&s, ch, f2, 9000, out, false);
    rl_nonce_hello(&s, ch, f2, 18000, out, false);
    assert(rl_nonce_check(&s, f1, 20000) == RL_REJECT);         /* 20 s cap from the first issue */
    assert(rl_nonce_hello(&s, ch, f2, 21000, out, false) == RL_HELLO_NEW && memcmp(out, f2, 8) == 0);
}

static void test_hello_after_use_ignored(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t ch[8], f1[8], f2[8], out[8];
    nonce_of(ch, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, ch, f1, 0, out, false);
    assert(rl_nonce_check(&s, f1, 500) == RL_FRESH);
    nonce_of(out, 0x77);
    assert(rl_nonce_hello(&s, ch, f2, 900, out, false) == RL_HELLO_IGNORE && out[0] == 0x77);
    assert(rl_nonce_check(&s, f1, 950) == RL_DUPLICATE);        /* used nonce still answers retries */
}

static void test_hello_other_chal_new(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, false);
    assert(rl_nonce_hello(&s, c2, f2, 100, out, false) == RL_HELLO_NEW);
    assert(rl_nonce_check(&s, f1, 200) == RL_REJECT);
}

static void test_hello_udp_cannot_void_lora_nonce(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, false);
    assert(rl_nonce_hello(&s, c2, f2, 1000, out, true) == RL_HELLO_IGNORE);
    assert(rl_nonce_check(&s, f1, 1100) == RL_FRESH);
}

static void test_hello_udp_after_ttl_new(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, false);
    assert(rl_nonce_hello(&s, c2, f2, 11000, out, true) == RL_HELLO_NEW);
}

static void test_hello_udp_over_udp_new(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, true);
    assert(rl_nonce_hello(&s, c2, f2, 1000, out, true) == RL_HELLO_NEW);
}

static void test_hello_lora_over_lora_new(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], c2[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(c2, 9); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, false);
    assert(rl_nonce_hello(&s, c2, f2, 1000, out, false) == RL_HELLO_NEW);
}

static void test_hello_udp_same_chal_repeat(void)
{
    rl_nonce_slot_t s = {0};
    uint8_t c1[8], f1[8], f2[8], out[8];
    nonce_of(c1, 1); nonce_of(f1, 2); nonce_of(f2, 3);
    rl_nonce_hello(&s, c1, f1, 0, out, false);
    assert(rl_nonce_hello(&s, c1, f2, 1000, out, true) == RL_HELLO_REPEAT && memcmp(out, f1, 8) == 0);
}

static void test_path_only_fresh_cmd_moves(void)
{
    rl_path_t rec = { 0 }, udp = { 1, 0x0A01A8C0, 5000 };
    rl_path_note(&rec, RL_DUPLICATE, &udp); assert(rec.udp == 0);
    rl_path_note(&rec, RL_REJECT, &udp);    assert(rec.udp == 0);
    rl_path_note(&rec, RL_FRESH, &udp);     assert(rec.udp == 1 && rec.ip == udp.ip && rec.port == 5000);
}

int main(void)
{
    test_hello_repeat_same_nonce();
    test_hello_repeat_cap();
    test_hello_after_use_ignored();
    test_hello_other_chal_new();
    test_hello_udp_cannot_void_lora_nonce();
    test_hello_udp_after_ttl_new();
    test_hello_udp_over_udp_new();
    test_hello_lora_over_lora_new();
    test_hello_udp_same_chal_repeat();
    test_path_only_fresh_cmd_moves();
    test_nonce_fresh_then_duplicate();
    test_rec_index();
    test_nonce_expired();
    test_nonce_reissue_voids_old();
    test_nonce_zeroed_slot_rejects();
    test_nonce_ttl_across_wrap();
    test_parse_status_ok();
    test_parse_status_bad();
    test_decide_already_there();
    test_decide_matrix();
    test_final_mapping();
    test_job_two_requesters_both_notified();
    test_decide_busy_never_already_there();
    test_job_same_command_joins();
    test_slots();
    test_job_three_remotes();
    puts("test_relay_logic OK");
    return 0;
}
