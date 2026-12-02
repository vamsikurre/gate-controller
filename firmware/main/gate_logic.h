/*
 * gate_logic.h — pure decision helpers for the gate (no ESP-IDF / FreeRTOS),
 * so they can be unit-tested on the PC (see firmware/test_host).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_gate.h"

/* A gate must be off its limit switch this long before a move nobody
 * commanded (original remote, hand switch) is believed. Filters switch chatter. */
#define EXT_MOVE_DEBOUNCE_MS 300

/**
 * Detect a move started outside this firmware.
 *   last_end   last raw end position seen (OPEN/CLOSED), PARTIAL once consumed
 *   raw        current raw limit-switch reading
 *   partial_ms how long raw has continuously read PARTIAL
 *   tracking   movement this firmware is already tracking
 *   busy       relay state machine not idle
 * Returns OPENING (left CLOSED), CLOSING (left OPEN) or NONE.
 */
gate_movement_t gate_external_move(gate_position_t last_end, gate_position_t raw,
                                   uint32_t partial_ms, gate_movement_t tracking, bool busy);

/**
 * The /status body — the contract the LoRa relay parses. Exactly:
 *   pos=<open|closed|partial|unknown> move=<opening|closing|none>
 *   result=<none|reached|stopped|timeout|obstructed> busy=<0|1>\n
 * (one line). snprintf semantics: returns the full length, buf always terminated.
 */
int gate_format_status(char *buf, size_t n, gate_position_t pos, gate_movement_t mv,
                       gate_move_result_t res, bool busy);

/**
 * Update the "last end the gate left from" marker used by gate_external_move().
 * While this firmware owns a move (tracking or state machine busy) the marker is
 * consumed (PARTIAL), so a move we started and then stopped mid-travel is never
 * mistaken for an external one. An end reading re-arms it when idle.
 */
gate_position_t gate_track_last_end(gate_position_t last_end, gate_position_t raw,
                                    gate_movement_t tracking, bool busy);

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
} autoclose_cfg_t;

typedef struct {
    uint32_t open_s;      /* seconds the gate has stood open and still */
    uint8_t  tries;       /* closes sent this spell */
} autoclose_state_t;

/* now_min inside [start, end). start == end means all day. */
bool autoclose_in_window(int now_min, int start_min, int end_min);

/**
 * Call every tick_s seconds. Returns true when CLOSE should be sent now.
 *   now_min  local minutes after midnight, or -1 while the clock is not set
 *   pos      limit-switch position
 *   still    no relay sequence, no movement, no obstruction signal
 * The open time counts outside the window too, so a gate left open in the
 * evening closes as the window starts. Any movement restarts the count.
 */
bool autoclose_step(autoclose_state_t *st, const autoclose_cfg_t *cfg, int now_min,
                    gate_position_t pos, bool still, uint32_t tick_s);
