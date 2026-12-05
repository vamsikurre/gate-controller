/*
 * Copy to secrets.h (gitignored) and fill in. Never commit secrets.h.
 * Make each remote key with:  python -c "import os;print(', '.join(hex(b) for b in os.urandom(16)))"
 */
#pragma once
#include <stdint.h>
#include "proto.h"

/* Relay only: password for the relay's web page and its fallback hotspot (>= 8 chars) */
#define RELAY_PAGE_PASS "change-me-123"

/* Remote only: password of a remote's setup hotspot GateRemote-XXXX (8-63 chars).
 * Use a different password from RELAY_PAGE_PASS: every remote's firmware carries this one. */
#define REMOTE_SETUP_PASS "change-me-456"

/* Relay only: house Wi-Fi */
#define WIFI_SSID "your-ssid"
#define WIFI_PASS "your-password"

/* Relay only: gates and their /go link keys (32 hex, from each gate's status page) */
static const char *const GATE_IP[2] = {
    [LR_GATE_FRONT] = "192.168.2.13",
    [LR_GATE_BACK]  = "192.168.2.12",
};
static const char *const GATE_KEY[2] = {
    [LR_GATE_FRONT] = "00000000000000000000000000000000",
    [LR_GATE_BACK]  = "00000000000000000000000000000000",
};

/* Both roles: one key per remote, index = remote id - 1. A remote only uses its own;
 * the relay holds all. These are first-boot defaults: once the relay has run, its web page
 * wins. To revoke a lost remote use the page (Disable or New key). `config reset` does not
 * touch remote keys or enable flags, so a revoked remote stays revoked. */
static const uint8_t REMOTE_KEYS[2][LR_KEY_LEN] = {
    { 0 },
    { 0 },
};
