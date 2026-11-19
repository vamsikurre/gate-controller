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
