# Relay buttons, hotspot, Wi-Fi scan and log page — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. Steps use checkbox (`- [ ]`) syntax.

**Goal:** The relay's case buttons drive the gates like a remote, a both-buttons hold opens its hotspot for 10 min, its page can pick Wi-Fi from a scan and shows a log.

**Architecture:** Buttons become gate jobs as local id 0 in the existing per-gate queues; replies to id 0 light the relay LED and fill a 17th record. Hotspot reuses `ap_on/ap_off`. Log is a pure ring buffer in web_util.c teed from `esp_log_set_vprintf`.

**Tech Stack:** ESP-IDF 5.4.5, C, host tests with gcc (`sh lora/test_host/run.sh`).

**Spec:** docs/superpowers/specs/2026-12-05-relay-buttons-hotspot-logs-design.md

## Global Constraints

- Hotspot window: 10 min (600 s). Both-buttons hold: 3 s (`FLASH_HOLD_MS`). Double-click window on the relay: 400 ms.
- Local id: 0 (`LOCAL_RID`), record NVS key `rec16`. Remote ids stay 1..16.
- Log buffer: 6144 bytes. Keys and pairing codes never logged.
- Build: `idf.py -B build_relay -D SDKCONFIG=build_relay/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.relay" build` (and `build_remote`), from `lora/` in an ESP-IDF shell.

## Review Focus

1. Unwired relay (bare board): no phantom presses, no hotspot toggling.
2. House Wi-Fi coming back while the manual hotspot is up → hotspot stays until 10 min; Wi-Fi lost while manual hotspot times out → automatic fallback still runs.
3. A remote and the relay buttons pressing the same gate together → one job, both get results.
4. Log lines with `<`, SSIDs with quotes → escaped on /log and /scan.
5. Scan while STA is connecting / AP-only → page says it failed, no crash.

---

### Task 1: Relay buttons and local record

**Files:** Create `lora/main/relay_buttons.c/.h`; modify `remote_logic.h/.c`, `remote_main.c`, `relay_logic.h/.c`, `relay_config.c/.h`, `relay_main.c`, `relay_web.c`, `CMakeLists.txt`; tests `lora/test_host/test_remote_logic.c`, `test_relay_logic.c`.

**Interfaces:**
- Produces: `lr_cmd_t rm_cmd_for(bool open_btn, int presses);` (remote_logic) — CLOSE if !open_btn, PARTIAL if presses >= 2, else OPEN.
- Produces: `int rl_rec_index(int rid);` (relay_logic) — 0 → 16, 1..16 → rid-1, else -1.
- Produces: `#define LOCAL_RID 0` (relay_config.h); `rec_cmd/rec_result/rec_get(0, …)` work.
- Produces: `void relay_buttons_start(void (*send)(int gate, lr_cmd_t cmd), void (*both_hold)(void));` and `void relay_buttons_result(lr_stage_t stage, lr_result_t res);` and `void relay_buttons_set_ap(bool on);` (relay_buttons.h).

- [ ] Step 1: tests `test_cmd_for` (false,1→CLOSE; true,1→OPEN; true,2→PARTIAL; true,3→PARTIAL) and `test_rec_index` (0→16, 1→0, 16→15, 17→-1, -1→-1). Run → FAIL (undeclared).
- [ ] Step 2: implement both; `remote_main.c` uses `rm_cmd_for`. Run → PASS.
- [ ] Step 3: relay_config: `s_rec[RELAY_MAX_REMOTES + 1]`, all `rec_*` index via `rl_rec_index`, NVS key `rec%d` of the index (load loop covers 17).
- [ ] Step 4: relay_buttons.c: `led_init`, buttons with pull-ups, slide switch read per press; 5 ms poll task: on a debounced press edge sample `rm_both_window_ms(open, 400)`; both → hold 3 s → `both_hold()`; else `send(gate, rm_cmd_for(...))`; wait for release. `relay_buttons_result` queues the LED pattern (`rm_led_for`); ACK MOVING = green ×1; after a pattern, restore steady cyan if the AP flag is set.
- [ ] Step 5: relay_main: `CONSOLE_RID` → `LOCAL_RID`; `send_reply` for id 0: log, `rec_result(0, …)`, `relay_buttons_result`; button `send` does `rec_cmd(0, gate, cmd)` and queues a `gate_req_t` with id 0; start buttons in `relay_main` (both_hold = Task 2's toggle; until then a log line).
- [ ] Step 6: relay_web: a "Relay buttons" row first in the remotes table from `rec_get(0)` (no status/firmware/signal), shown once it has been used.
- [ ] Step 7: build relay + remote → both exit 0. Commit "Relay: case buttons drive the gates (local id 0)".

### Task 2: Both-buttons hotspot for 10 minutes

**Files:** `lora/main/relay_main.c`, `relay_web.c` (banner text).

**Interfaces:** Consumes `relay_buttons_set_ap(bool)`. Produces `void relay_ap_toggle(void);` used as `both_hold`.

- [ ] Step 1: `s_ap_manual` + one-shot `s_manual_timer` (600 s). `relay_ap_toggle`: off→`ap_on()` (logs "hotspot on for 10 min (buttons)"), start timer; on→stop timer, manual off, `ap_off()` only if connected. Timer expiry: manual off; `ap_off()` if connected, else leave the fallback AP. GOT_IP: `ap_off()` only if not manual. `ap_on/ap_off` call `relay_buttons_set_ap`.
- [ ] Step 2: page header shows "hotspot LoRa-Relay on (buttons, until HH:MM / N min left)" when manual.
- [ ] Step 3: build → exit 0. Commit "Relay: hold both buttons for the hotspot (10 min)". (No host test: ESP-only Wi-Fi state; bench check in Task 5.)

### Task 3: Pick Wi-Fi from a scan

**Files:** `lora/main/relay_web.c`; `max_uri_handlers` +1.

- [ ] Step 1: `GET /scan` (auth): blocking `esp_wifi_scan_start(NULL, true)`, up to 20 records sorted by RSSI (driver order), dedupe by SSID, skip hidden. Each row: escaped SSID, RSSI, lock if secured, a form POST `/wifi` with token, hidden `ssid`, password box, Save. Failure → "Scan failed (Wi-Fi busy connecting). Try again." Links Scan again / Back.
- [ ] Step 2: Wi-Fi card gets a "Scan for networks" link.
- [ ] Step 3: build → exit 0. Commit "Relay page: pick Wi-Fi from a scan".

### Task 4: Log page

**Files:** `lora/main/web_util.h/.c`, `relay_main.c`, `relay_web.c`; test `lora/test_host/test_web_util.c`.

**Interfaces:** Produces `typedef struct { char *buf; size_t cap, head; bool wrapped; } wu_ring_t;`, `void wu_ring_write(wu_ring_t *r, const char *s, size_t n);`, `size_t wu_ring_read(const wu_ring_t *r, char *out, size_t cap);` (oldest first, returns bytes).

- [ ] Step 1: test `test_ring`: cap 8; write "abc" → read "abc"; write "defghij" → read "cdefghij" (wrapped, oldest first); read into a smaller out (cap 4) → newest 4 bytes "ghij". Run → FAIL.
- [ ] Step 2: implement. Run → PASS.
- [ ] Step 3: relay_main: 6144-byte ring under a spinlock, `esp_log_set_vprintf` tee (vsnprintf to a 256-byte line, write to ring, then the previous vprintf), installed first thing in `relay_main`.
- [ ] Step 4: `GET /log` (auth): snapshot under lock, escaped in `<pre>`, Refresh, `?auto=1` adds `<meta http-equiv=refresh content=3>`. Header gets a "Log" link.
- [ ] Step 5: grep that no `ESP_LOG*` prints a key, password or pairing code. Build → exit 0. Commit "Relay page: log".

### Task 5: Docs and bench test

- [ ] Step 1: docs/LORA_REMOTE.md Relay section: buttons, both-buttons hotspot (10 min, cyan), Scan, Log, Relay buttons row. Commit "Docs: relay buttons, hotspot, scan, log".
- [ ] Step 2 (owner's hands, using the test remote board flashed with the relay image): presses open/close/partial/stop the mock gate with the right LED; both-buttons → cyan, LoRa-Relay visible, page at 192.168.4.1, Scan lists networks, off after 10 min or a second hold; /log shows the presses; bare relay board has no phantom presses.
