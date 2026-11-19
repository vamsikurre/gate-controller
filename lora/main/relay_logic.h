/*
 * relay_logic.h — relay decisions, pure C (host-tested in lora/test_host).
 * Nonces, the gate's /status line, what to send the gate, and when a move is over.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "proto.h"

/* ---- one-time codes (one outstanding per remote, RAM only) ---- */
#define RL_NONCE_TTL_MS 3000

typedef struct {
    uint8_t  nonce[LR_NONCE_LEN];   /* outstanding nonce            */
    uint32_t issued_ms;
    bool     live;
    uint8_t  used[LR_NONCE_LEN];    /* last nonce a command consumed */
    bool     has_used;
} rl_nonce_slot_t;

typedef enum { RL_FRESH, RL_DUPLICATE, RL_REJECT } rl_check_t;

/* Issue `fresh` as the remote's only valid nonce (voids any older one). */
void rl_nonce_issue(rl_nonce_slot_t *s, const uint8_t fresh[LR_NONCE_LEN], uint32_t now_ms);

/* FRESH: the live nonce, younger than the TTL (wrap-safe) — consumed now.
 * DUPLICATE: the nonce the last command consumed (a retry: resend the reply).
 * REJECT: anything else. */
rl_check_t rl_nonce_check(rl_nonce_slot_t *s, const uint8_t nonce[LR_NONCE_LEN], uint32_t now_ms);

/* ---- gate /status line ---- */
typedef enum { GS_POS_UNKNOWN, GS_POS_OPEN, GS_POS_CLOSED, GS_POS_PARTIAL } gs_pos_t;
typedef enum { GS_MOVE_NONE, GS_MOVE_OPENING, GS_MOVE_CLOSING } gs_move_t;
typedef enum { GS_RES_NONE, GS_RES_REACHED, GS_RES_STOPPED, GS_RES_TIMEOUT, GS_RES_OBSTRUCTED } gs_res_t;

typedef struct {
    gs_pos_t  pos;
    gs_move_t move;
    gs_res_t  result;
    bool      busy;
} gate_status_t;

/* Parse "pos=.. move=.. result=.. busy=0|1" (gate firmware's gate_format_status).
 * false on any missing key or unknown value. */
bool rl_parse_status(const char *body, gate_status_t *out);

/* ---- what to do with a command ---- */
typedef enum { RL_ACT_NONE, RL_ACT_OPEN, RL_ACT_CLOSE, RL_ACT_PARTIAL, RL_ACT_STOP } rl_action_t;

/* Opposite direction while moving -> STOP. Same direction while moving -> NONE,
 * *immediate = MOVING. OPEN when open / CLOSE when closed -> NONE, *immediate =
 * OPEN / CLOSED. Otherwise the matching action, *immediate untouched.
 * PARTIAL counts as the opening direction. */
rl_action_t rl_decide(lr_cmd_t cmd, const gate_status_t *st, lr_result_t *immediate);

/* Is the move over? false while busy, moving, or result NONE. Then:
 * REACHED+OPEN -> OPEN, REACHED+CLOSED -> CLOSED, REACHED elsewhere -> FAULT,
 * STOPPED -> STOPPED, TIMEOUT / OBSTRUCTED -> FAULT. */
bool rl_final(const gate_status_t *st, lr_result_t *out);

/* ---- who to tell when a gate's move ends (one job per gate) ---- */
#define RL_MAX_REQ 2

typedef struct {
    uint8_t rid;
    uint8_t nonce[LR_NONCE_LEN];
} rl_req_t;

typedef struct {
    bool     active;
    uint32_t started_ms;
    rl_req_t req[RL_MAX_REQ];
    int      n;
} rl_job_t;

/* Start the job if idle; same rid replaces its entry; else append (max RL_MAX_REQ). */
void rl_job_add(rl_job_t *j, uint8_t rid, const uint8_t nonce[LR_NONCE_LEN], uint32_t now_ms);
