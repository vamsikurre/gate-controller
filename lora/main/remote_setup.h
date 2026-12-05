/* remote_setup.h — the remote's stored id/key and its setup hotspot (pairing page). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* id 1..16 and key from NVS (namespace "remote"); false if not set up. */
bool remote_creds_load(uint8_t *rid, uint8_t key[16]);
/* Saves id and key, and drops the relay-delivered settings ("set") so the slot's arrive fresh. */
bool remote_creds_save(uint8_t rid, const uint8_t key[16]);

/* Hotspot GateRemote-XXXX + page at http://192.168.4.1/ for pasting a pairing code.
 * Returns when window_ms ends, or 3 s after a successful save; Wi-Fi is off on return. */
void remote_setup_run(uint32_t window_ms, uint32_t batt_mv);
