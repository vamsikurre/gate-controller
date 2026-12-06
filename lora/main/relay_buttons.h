/* relay_buttons.h — the relay's case buttons, slide switch and LED (same wiring as a remote). */
#pragma once

#include <stdbool.h>
#include "proto.h"

/* Starts the button and LED tasks. send(gate, cmd) runs a gate command; both_hold() is
 * called when OPEN + CLOSE are held for FLASH_HOLD_MS (never a gate command). */
void relay_buttons_start(void (*send)(int gate, lr_cmd_t cmd), void (*both_hold)(void));

/* A reply to a command (local or from a remote): shown on the LED with the remote's colours. */
void relay_buttons_result(lr_stage_t stage, lr_result_t res);

/* Hotspot state: steady cyan between blink patterns while on. */
void relay_buttons_set_ap(bool on);
