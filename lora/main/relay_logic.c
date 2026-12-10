#include <stdio.h>
#include <string.h>
#include "relay_logic.h"

void rl_nonce_issue(rl_nonce_slot_t *s, const uint8_t fresh[LR_NONCE_LEN], uint64_t now_ms)
{
    memcpy(s->nonce, fresh, LR_NONCE_LEN);
    s->issued_ms = now_ms;
    s->first_ms = now_ms;
    memset(s->chal, 0, LR_NONCE_LEN);
    s->live = true;
    s->udp_issued = false;
}

rl_check_t rl_nonce_check(rl_nonce_slot_t *s, const uint8_t nonce[LR_NONCE_LEN], uint64_t now_ms)
{
    if (s->live && memcmp(s->nonce, nonce, LR_NONCE_LEN) == 0 &&
        now_ms >= s->issued_ms && now_ms - s->issued_ms < RL_NONCE_TTL_MS &&
        now_ms - s->first_ms < RL_NONCE_CAP_MS) {
        s->live = false;
        memcpy(s->used, nonce, LR_NONCE_LEN);
        memcpy(s->used_chal, s->chal, LR_NONCE_LEN);
        s->has_used = true;
        return RL_FRESH;
    }
    if (s->has_used && memcmp(s->used, nonce, LR_NONCE_LEN) == 0) {
        return RL_DUPLICATE;
    }
    return RL_REJECT;
}

rl_hello_t rl_nonce_hello(rl_nonce_slot_t *s, const uint8_t chal[LR_NONCE_LEN], const uint8_t fresh[LR_NONCE_LEN],
                          uint64_t now_ms, uint8_t out[LR_NONCE_LEN], bool from_udp)
{
    if (s->live && memcmp(s->chal, chal, LR_NONCE_LEN) == 0 &&
        now_ms >= s->first_ms && now_ms - s->first_ms < RL_NONCE_CAP_MS) {
        s->issued_ms = now_ms;
        memcpy(out, s->nonce, LR_NONCE_LEN);
        return RL_HELLO_REPEAT;
    }
    /* a LAN replay must not void a LoRa press in flight */
    if (from_udp && s->live && !s->udp_issued && now_ms >= s->issued_ms && now_ms - s->issued_ms < RL_NONCE_TTL_MS) {
        return RL_HELLO_IGNORE;
    }
    /* has_used: a zeroed slot must not read a zero challenge as already used */
    if (s->has_used && memcmp(s->used_chal, chal, LR_NONCE_LEN) == 0) {
        return RL_HELLO_IGNORE;
    }
    rl_nonce_issue(s, fresh, now_ms);
    memcpy(s->chal, chal, LR_NONCE_LEN);
    s->udp_issued = from_udp;
    memcpy(out, fresh, LR_NONCE_LEN);
    return RL_HELLO_NEW;
}

void rl_path_note(rl_path_t *rec, rl_check_t chk, const rl_path_t *from)
{
    if (chk == RL_FRESH) *rec = *from;
}

static int lookup(const char *v, const char *const *names, int count)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(v, names[i]) == 0) return i;
    }
    return -1;
}

bool rl_parse_status(const char *body, gate_status_t *out)
{
    static const char *const pos_s[] = { "unknown", "open", "closed", "partial" };
    static const char *const mv_s[]  = { "none", "opening", "closing" };
    static const char *const res_s[] = { "none", "reached", "stopped", "timeout", "obstructed" };
    char p[16], m[16], r[16], b[4];
    if (sscanf(body, "pos=%15[a-z] move=%15[a-z] result=%15[a-z] busy=%3[0-9]", p, m, r, b) != 4) {
        return false;
    }
    int pi = lookup(p, pos_s, 4), mi = lookup(m, mv_s, 3), ri = lookup(r, res_s, 5);
    if (pi < 0 || mi < 0 || ri < 0 || (strcmp(b, "0") != 0 && strcmp(b, "1") != 0)) {
        return false;
    }
    out->pos = (gs_pos_t)pi;
    out->move = (gs_move_t)mi;
    out->result = (gs_res_t)ri;
    out->busy = b[0] == '1';
    return true;
}

rl_action_t rl_decide(lr_cmd_t cmd, const gate_status_t *st, lr_result_t *immediate)
{
    bool opening_cmd = cmd != LR_CMD_CLOSE;

    if (st->move == GS_MOVE_OPENING || st->move == GS_MOVE_CLOSING) {
        bool moving_open = st->move == GS_MOVE_OPENING;
        if (opening_cmd != moving_open) return RL_ACT_STOP;
        *immediate = LR_RES_MOVING;
        return RL_ACT_NONE;
    }
    if (!st->busy && cmd == LR_CMD_OPEN && st->pos == GS_POS_OPEN) {
        *immediate = LR_RES_OPEN;
        return RL_ACT_NONE;
    }
    if (!st->busy && cmd == LR_CMD_CLOSE && st->pos == GS_POS_CLOSED) {
        *immediate = LR_RES_CLOSED;
        return RL_ACT_NONE;
    }
    return cmd == LR_CMD_OPEN ? RL_ACT_OPEN : cmd == LR_CMD_CLOSE ? RL_ACT_CLOSE : RL_ACT_PARTIAL;
}

bool rl_final(const gate_status_t *st, lr_result_t *out)
{
    if (st->busy || st->move != GS_MOVE_NONE || st->result == GS_RES_NONE) return false;
    switch (st->result) {
    case GS_RES_REACHED:
        *out = st->pos == GS_POS_OPEN ? LR_RES_OPEN : st->pos == GS_POS_CLOSED ? LR_RES_CLOSED : LR_RES_FAULT;
        break;
    case GS_RES_STOPPED:
        *out = LR_RES_STOPPED;
        break;
    default:
        *out = LR_RES_FAULT;
        break;
    }
    return true;
}

void rl_job_add(rl_job_t *j, uint8_t rid, const uint8_t nonce[LR_NONCE_LEN], uint64_t now_ms, lr_cmd_t cmd)
{
    if (!j->active) {
        j->active = true;
        j->cmd = (uint8_t)cmd;
        j->started_ms = now_ms;
        j->n = 0;
    }
    for (int i = 0; i < j->n; i++) {
        if (j->req[i].rid == rid) {
            memcpy(j->req[i].nonce, nonce, LR_NONCE_LEN);
            return;
        }
    }
    if (j->n < RL_MAX_REQ) {
        j->req[j->n].rid = rid;
        memcpy(j->req[j->n].nonce, nonce, LR_NONCE_LEN);
        j->n++;
    }
}

bool rl_job_joins(const rl_job_t *j, lr_cmd_t cmd)
{
    return j->active && j->cmd == (uint8_t)cmd;
}

int rl_slot_lowest_free(const bool in_use[], int n)
{
    for (int i = 0; i < n; i++) {
        if (!in_use[i]) return i;
    }
    return -1;
}

bool rl_slot_migrate(const uint8_t key[16])
{
    for (int i = 0; i < 16; i++) {
        if (key[i]) return true;
    }
    return false;
}

int rl_rec_index(int rid)
{
    return rid == 0 ? 16 : rid >= 1 && rid <= 16 ? rid - 1 : -1;
}
