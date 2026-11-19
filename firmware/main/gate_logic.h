/*
 * gate_logic.h — pure decision helpers for the gate (no ESP-IDF / FreeRTOS),
 * so they can be unit-tested on the PC (see firmware/test_host).
 */
#pragma once

#include <stdbool.h>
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
