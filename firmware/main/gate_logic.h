/*
 * gate_logic.h — pure decision helpers for the gate (no ESP-IDF / FreeRTOS),
 * so they can be unit-tested on the PC (see firmware/test_host).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_gate.h"

/**
 * The /status body — the contract the LoRa relay parses. Exactly:
 *   pos=<open|closed|partial|unknown> move=<opening|closing|none>
 *   result=<none|reached|stopped|timeout|obstructed> busy=<0|1>\n
 * (one line). snprintf semantics: returns the full length, buf always terminated.
 */
int gate_format_status(char *buf, size_t n, gate_position_t pos, gate_movement_t mv,
                       gate_move_result_t res, bool busy);

/**
 * Movement as /status reports it: a partial open's timed opening phase runs
 * without movement tracking, so report it as opening.
 */
gate_movement_t gate_reported_move(gate_movement_t tracking, gate_state_t state);

/* ---------------------------------------------------------------
 * Night auto-close
 * --------------------------------------------------------------- */

/* Close attempts per open spell. An obstruction makes the gate reverse back
 * open, so without a cap it would try again every delay all night. The count
 * resets when the gate closes or the window ends; an all-day window never
 * ends, so there only a close (by anyone) re-arms it. */
#define AUTOCLOSE_MAX_TRIES 3

typedef struct {
    bool     enabled;
    uint16_t start_min;   /* window start, minutes after local midnight (0-1439) */
    uint16_t end_min;     /* window end; may be earlier than start (crosses midnight) */
    uint16_t delay_min;   /* how long the gate stays open before it is closed */
    uint16_t day_delay_min; /* the same outside the window; 0 = never closes there.
                             * Last field: an older stored blob lacks it (reads as 0). */
} autoclose_cfg_t;

typedef struct {
    uint32_t open_s;      /* seconds the gate has stood open and still */
    uint8_t  tries;       /* closes sent this spell */
} autoclose_state_t;

/* now_min inside [start, end). start == end means all day. */
bool autoclose_in_window(int now_min, int start_min, int end_min);

/* The delay that applies at now_min: delay_min in the window, else day_delay_min. */
uint16_t autoclose_delay(const autoclose_cfg_t *cfg, int now_min);

/**
 * Call every tick_s seconds. Returns true when CLOSE should be sent now.
 *   now_min  local minutes after midnight, or -1 while the clock is not set
 *   pos      limit-switch position
 *   still    no relay sequence, no movement, no obstruction signal
 * The open time counts across the window edge, so a gate left open in the
 * evening closes as the window starts if it is already past the night delay.
 * Any movement restarts the count.
 */
bool autoclose_step(autoclose_state_t *st, const autoclose_cfg_t *cfg, int now_min,
                    gate_position_t pos, bool still, uint32_t tick_s);

/* ---------------------------------------------------------------
 * Close-switch watch: notice the gate moved by its own button or remote
 * --------------------------------------------------------------- */

/* How long the close switch must hold one level before a change counts. Longer
 * than the front gate's ~0.5 s overshoot pulse as it arrives closed. */
#define CLOSE_WATCH_SETTLE_MS   2000
/* A new level must last this long (one 10 ms poll glitch is not an edge). */
#define CLOSE_WATCH_DEBOUNCE_MS 30

typedef struct {
    int      level;       /* debounced close-switch level (0 = magnet at sensor) */
    uint32_t stable_ms;   /* how long it has held that level (saturates) */
    uint32_t pend_ms;     /* how long a different level has been seen */
    bool     pend_moved;  /* that level, when first seen, meant a move */
    bool     pend_short;  /* that level ends a short press while closed */
    bool     short_low;   /* the switch let go right after the gate arrived */
    bool     overshoots;  /* seen: this gate rolls past its magnet and rests free */
} close_watch_t;

/**
 * Call every poll with the raw close-switch level. Returns true when the switch
 * changes while the gate reads closed, nobody here is moving it, and the switch
 * had settled: the gate's own control board is moving it (wall button, its own
 * remote). Works both where the switch stays pressed while shut (release = leaving)
 * and where the gate rolls past the magnet (a fresh pulse = rolling back out).
 */
bool close_watch_step(close_watch_t *w, int level, bool latched_closed, bool idle,
                      uint32_t dt_ms);

/**
 * Our CLOSE timed out. On a gate that rests past its magnet (overshoots), a close
 * that never changed the close switch and leaves it free means the gate was
 * already shut: it never had to pass the magnet. Elsewhere it is a real failure.
 */
bool close_timeout_means_shut(bool overshoots, bool switch_changed, int level, bool pos_unknown);
