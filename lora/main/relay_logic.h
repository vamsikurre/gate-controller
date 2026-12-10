/*
 * relay_logic.h — relay decisions, pure C (host-tested in lora/test_host).
 * Nonces, the gate's /status line, what to send the gate, and when a move is over.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "proto.h"

/* ---- one-time codes (one outstanding per remote, RAM only) ---- */
/* Covers HELLO -> NONCE -> up to 3 CMD tries of ACK_WAIT_MS (2.5 s) each. */
#define RL_NONCE_TTL_MS 10000
/* Repeat HELLOs may restart the TTL, but never past this from the first issue. */
#define RL_NONCE_CAP_MS 20000

typedef struct {
    uint8_t  nonce[LR_NONCE_LEN];   /* outstanding nonce            */
    uint64_t issued_ms;            /* 64-bit: an unused nonce must never revive on wrap */
    bool     live;
    uint8_t  used[LR_NONCE_LEN];    /* last nonce a command consumed */
    bool     has_used;
    uint8_t  chal[LR_NONCE_LEN];    /* HELLO challenge that got the live nonce (zero for local issue) */
    uint64_t first_ms;             /* when this nonce was first issued (cap anchor) */
    uint8_t  used_chal[LR_NONCE_LEN]; /* challenge of the HELLO whose nonce a CMD consumed */
    bool     udp_issued;           /* the live nonce came from a UDP HELLO */
} rl_nonce_slot_t;

typedef enum { RL_FRESH, RL_DUPLICATE, RL_REJECT } rl_check_t;

/* Issue `fresh` as the remote's only valid nonce (voids any older one). */
void rl_nonce_issue(rl_nonce_slot_t *s, const uint8_t fresh[LR_NONCE_LEN], uint64_t now_ms);

/* FRESH: the live nonce, younger than the TTL — consumed now.
 * DUPLICATE: the nonce the last command consumed (a retry: resend the reply).
 * REJECT: anything else. */
rl_check_t rl_nonce_check(rl_nonce_slot_t *s, const uint8_t nonce[LR_NONCE_LEN], uint64_t now_ms);

typedef enum { RL_HELLO_NEW, RL_HELLO_REPEAT, RL_HELLO_IGNORE } rl_hello_t;
/* Same chal as the live, unused nonce and under the cap: copy that nonce to out, restart its TTL -> REPEAT.
 * Same chal as the nonce a CMD already used -> IGNORE (out untouched).
 * A UDP HELLO with another chal while a LoRa-issued nonce is live, unused and inside the TTL -> IGNORE (a LAN host
 * must not void a LoRa press; a real remote's UDP HELLO repeats its LoRa chal).
 * Otherwise issue `fresh` (voids the old one), out = fresh -> NEW. */
rl_hello_t rl_nonce_hello(rl_nonce_slot_t *s, const uint8_t chal[LR_NONCE_LEN], const uint8_t fresh[LR_NONCE_LEN],
                          uint64_t now_ms, uint8_t out[LR_NONCE_LEN], bool from_udp);

typedef struct { uint8_t udp; uint32_t ip; uint16_t port; } rl_path_t;   /* udp 0 = LoRa; ip/port network order */
/* Record `from` as the remote's reply path only for a fresh CMD. */
void rl_path_note(rl_path_t *rec, rl_check_t chk, const rl_path_t *from);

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
 * OPEN / CLOSED (only when not busy: mid-pulse the position is stale).
 * Otherwise the matching action, *immediate untouched.
 * PARTIAL counts as the opening direction. */
rl_action_t rl_decide(lr_cmd_t cmd, const gate_status_t *st, lr_result_t *immediate);

/* Is the move over? false while busy, moving, or result NONE. Then:
 * REACHED+OPEN -> OPEN, REACHED+CLOSED -> CLOSED, REACHED elsewhere -> FAULT,
 * STOPPED -> STOPPED, TIMEOUT / OBSTRUCTED -> FAULT. */
bool rl_final(const gate_status_t *st, lr_result_t *out);

/* ---- who to tell when a gate's move ends (one job per gate) ---- */
#define RL_MAX_REQ 8

typedef struct {
    uint8_t rid;
    uint8_t nonce[LR_NONCE_LEN];
} rl_req_t;

typedef struct {
    bool     active;
    uint8_t  cmd;                  /* command that started the job */
    uint64_t started_ms;
    rl_req_t req[RL_MAX_REQ];
    int      n;
} rl_job_t;

/* Start the job (with cmd) if idle; same rid replaces its entry; else append (max RL_MAX_REQ). */
void rl_job_add(rl_job_t *j, uint8_t rid, const uint8_t nonce[LR_NONCE_LEN], uint64_t now_ms, lr_cmd_t cmd);

/* A running job for the same command: a second remote just joins it (no new /go,
 * which the gate would refuse as busy mid-pulse). */
bool rl_job_joins(const rl_job_t *j, lr_cmd_t cmd);

/* Remote slots: lowest index not in use, or -1 when all are. */
int rl_slot_lowest_free(const bool in_use[], int n);
/* Upgrade from the 2-slot relay: a slot with a non-zero key was in use. */
bool rl_slot_migrate(const uint8_t key[16]);

/* Record slot for an id: remotes 1..16 -> 0..15, local id 0 (relay buttons/console) -> 16;
 * anything else -> -1. */
int rl_rec_index(int rid);
