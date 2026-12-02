# LoRa Gate Remote Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Two handheld LoRa remotes and one LoRa relay that open/close/stop/partial-open the two gates through the gates' existing HTTP API, with a status LED that reports both comms and final gate state, and challenge–response protection against replay.

**Architecture:** One new ESP-IDF project `lora/` (target esp32s3, XIAO ESP32S3 + Wio-SX1262 kit) built in two roles, REMOTE and RELAY, selected by Kconfig. All decision logic (packet format/MAC, nonce handling, relay decisions, LED table, battery thresholds, press counting) lives in pure C files that are unit-tested on the PC with MinGW gcc; hardware glue (RadioLib, Wi-Fi, HTTP, ADC, sleep) is thin and verified on the bench. The existing gate firmware gets a small pure-C module (move result + external-move detection + status text) and a `GET /status` endpoint.

**Tech Stack:** ESP-IDF v5.4.4 (`C:\esp\v5.4.4\esp-idf`), C11, RadioLib 7.4.0 (ESP-IDF component, C++ behind a C wrapper), mbedtls HMAC-SHA256 (in IDF), esp_http_client, host tests with MinGW gcc (`C:\Users\VamsiKurre_z23fe8k\Desktop\mingw64\bin\gcc`), Python 3 for a mock gate.

**Spec:** `docs/superpowers/specs/2026-11-19-lora-remote-design.md`

## Global Constraints

- Gates: front = `192.168.2.13`, back = `192.168.2.12`. Gate firmware is ESP32 (classic), relay/remotes are ESP32-S3.
- Gate `/go` and `/status` take the gate's existing link key `k=`; `/go` answers `303` with body `ok` or `rejected`; relay must **not** follow the redirect.
- Gate movement timeout `GATE_MOVE_TIMEOUT_MS` = 25000 (`firmware/main/app_priv.h:85`). Do not change gate motion behaviour.
- LoRa: 866.0 MHz, BW 125 kHz, SF9, CR 4/7, sync word private (0x12), preamble 8, TX power 20 dBm, TCXO 1.8 V, DIO2 as RF switch, RXEN on GPIO38.
- Kit pins (verify in Task 6 Step 1 before soldering): SPI SCK 7 / MISO 8 / MOSI 9, NSS 41, RST 42, BUSY 40, DIO1 39, RXEN 38.
- Remote pins: OPEN = D0/GPIO1, CLOSE = D1/GPIO2 (buttons to GND), GATE SELECT = D2/GPIO3 (slide switch middle pin, outer pin to GND: GND = FRONT), BATTERY = D3/GPIO4 (220 k/220 k divider from BAT+), LED R/G/B = D4/GPIO5, D5/GPIO6, D6/GPIO43 (common-cathode, GPIO high = on).
- Keys: one 16-byte key per remote; relay holds all; MAC = HMAC-SHA256 truncated to 8 bytes; nonce 8 bytes from `esp_fill_random`, single use, TTL 3000 ms, one outstanding per remote, RAM only.
- Timing: double-click window 400 ms; per-try reply wait 1500 ms; max 3 tries (1 + 2 retries) per packet; remote final wait 45000 ms; relay poll 1000 ms; relay final timeout 40000 ms; HTTP timeout 3000 ms; flash-mode hold 3000 ms → awake 60000 ms; gate external-move debounce 300 ms.
- Battery: < 1000 mV = no divider/unknown (treat as OK); < 3300 mV = cutoff (no TX, purple ×3); < 3500 mV = low (purple ×1 appended).
- Secrets (Wi-Fi, gate link keys, remote keys) only in `lora/main/secrets.h`, which is gitignored; `secrets.example.h` is committed.
- LED table (spec): moving green×1; open green×2; closed blue×2; stopped/partial-done cyan×2; busy amber×1; fault amber×3; no reply red one 2000 ms; gate unreachable red×4 fast; low battery purple×1 appended.

## Review Focus

1. **Limit-switch bounce when the gate leaves an end** — a few ms of OPEN/PARTIAL chatter must not start a phantom "closing" track (it would never latch OPEN again and end as timeout). Test: `test_external_move_needs_debounce` (Task 1).
2. **Divider not fitted / ADC reads ~0** — a remote must still transmit, not lock itself into "cutoff". Test: `test_batt_unknown_is_ok` (Task 5).
3. **Both remotes command the same gate within seconds** — both must get the final result. Test: `test_job_two_requesters_both_notified` (Task 4).
4. **millisecond counter wraparound** on the relay (uint32 `now_ms`) — a nonce issued just before wrap must still be accepted inside 3 s and rejected after. Test: `test_nonce_ttl_across_wrap` (Task 4).
5. **Button pressed when the gate is already at that end** — immediate final (green×2 / blue×2), no relay pulse. Test: `test_decide_already_there` (Task 4).

---

## File Structure

```
firmware/main/gate_logic.h/.c     NEW  pure: move result enum, external-move detector, status line formatter
firmware/main/app_gate.c/.h       MOD  latch move result at every move end; call detector in position monitor
firmware/main/app_diag.c          MOD  GET /status
firmware/main/CMakeLists.txt      MOD  add gate_logic.c
firmware/test_host/               NEW  stub esp_err.h, test_gate_logic.c, run.sh

lora/CMakeLists.txt, sdkconfig.defaults, sdkconfig.remote1, sdkconfig.remote2, sdkconfig.relay
lora/main/CMakeLists.txt, idf_component.yml, Kconfig.projbuild
lora/main/proto.h/.c              pure: packet layout, encode/decode, MAC verify
lora/main/hmac_mbedtls.c          target: lr_hmac_sha256 via mbedtls
lora/main/relay_logic.h/.c        pure: nonce slots, status parse, decide, final mapping, gate jobs
lora/main/remote_logic.h/.c       pure: press counting, LED table, battery classify
lora/main/board.h                 pin + LoRa constants
lora/main/radio.h, radio.cpp      RadioLib wrapper with C API (+ EspHal.h copied from RadioLib example)
lora/main/led.c/.h, batt.c/.h     target drivers
lora/main/relay_main.c            relay role
lora/main/remote_main.c           remote role
lora/main/app_main.c              picks role
lora/main/secrets.example.h       committed template; secrets.h gitignored
lora/test_host/                   fake_hmac.c, test_proto.c, test_relay_logic.c, test_remote_logic.c, run.sh
lora/tools/mock_gate.py           PC stand-in for a gate (/go, /status) for relay bench tests
docs/LORA_REMOTE.md               wiring, build/flash, key setup, LED legend
hardware/remote_case/             already generated (commit in Task 3)
```

---

### Task 1: Gate — move result and external-move detection

**Files:**
- Create: `firmware/main/gate_logic.h`, `firmware/main/gate_logic.c`
- Create: `firmware/test_host/esp_err.h` (stub: `typedef int esp_err_t; #define ESP_OK 0`), `firmware/test_host/test_gate_logic.c`, `firmware/test_host/run.sh`
- Modify: `firmware/main/app_gate.c` (flags near `:71-74`, `start_movement_tracking` `:153`, `gate_command` `:620-629`, position monitor `:830-905`, partial/stop paths `:259-365`, `:436-441`), `firmware/main/app_gate.h`, `firmware/main/CMakeLists.txt`

**Interfaces:**
- Produces (`gate_logic.h`, includes `app_gate.h`):
  - `typedef enum { GATE_RESULT_NONE, GATE_RESULT_REACHED, GATE_RESULT_STOPPED, GATE_RESULT_TIMEOUT, GATE_RESULT_OBSTRUCTED } gate_move_result_t;`
  - `#define EXT_MOVE_DEBOUNCE_MS 300`
  - `gate_movement_t gate_external_move(gate_position_t last_end, gate_position_t raw, uint32_t partial_ms, gate_movement_t tracking, bool busy);` — `OPENING` if `last_end==CLOSED && raw==PARTIAL && partial_ms>=EXT_MOVE_DEBOUNCE_MS && tracking==NONE && !busy`; `CLOSING` for `last_end==OPEN`; else `NONE`.
  - `gate_move_result_t gate_get_move_result(void);` (declared in `app_gate.h`, defined in `app_gate.c`)

- [ ] **Step 1: Write failing host tests** in `firmware/test_host/test_gate_logic.c` (plain `assert`, `main` runs all, prints `OK`):
  - `test_external_move_from_closed`: `gate_external_move(CLOSED, PARTIAL, 300, NONE, false) == OPENING`
  - `test_external_move_from_open`: `(OPEN, PARTIAL, 300, NONE, false) == CLOSING`
  - `test_external_move_needs_debounce`: `(OPEN, PARTIAL, 299, NONE, false) == NONE`
  - `test_external_move_ignored_when_tracking`: `(OPEN, PARTIAL, 1000, CLOSING, false) == NONE`
  - `test_external_move_ignored_when_busy`: `(CLOSED, PARTIAL, 1000, NONE, true) == NONE`
  - `test_external_move_unknown_start`: `(UNKNOWN, PARTIAL, 1000, NONE, false) == NONE` and `(PARTIAL, PARTIAL, 1000, NONE, false) == NONE`
  - `run.sh`: `gcc -std=c11 -Wall -Werror -I. -I../main test_gate_logic.c ../main/gate_logic.c -o t.exe && ./t.exe`
- [ ] **Step 2: Run** `cd firmware/test_host && sh run.sh` — Expected: compile error (no `gate_logic.h`).
- [ ] **Step 3: Implement `gate_external_move`** in `gate_logic.c` (no ESP/FreeRTOS includes).
- [ ] **Step 4: Run** `sh run.sh` — Expected: `OK`.
- [ ] **Step 5: Wire into `app_gate.c`:**
  - `static gate_move_result_t s_move_result = GATE_RESULT_NONE;` + getter.
  - Set `NONE` in `start_movement_tracking` and in `gate_command` for non-STOP commands (synchronously, before returning `ESP_OK`, so a poll right after `/go` never sees the previous move's result).
  - Set `REACHED` where `reached_target` is set; `TIMEOUT` in the timeout branch (`:895`); `OBSTRUCTED` in the obstruction branch (`:885`); `STOPPED` at every `s_stopped = true` that ends a move (STOP command, partial auto-stop `:364`, STOP during cooldown/partial). Latched — never cleared by the obstruction signal dropping.
  - Position monitor: keep `last_end` (last raw `OPEN`/`CLOSED` seen) and `partial_ms` (time raw has been `PARTIAL`, += `POSITION_POLL_MS`, reset on any end). Each poll call `gate_external_move(last_end, raw_pos, partial_ms, s_movement, s_state != GATE_STATE_IDLE)`; on non-`NONE`, log "external move", `start_movement_tracking(result)`, `notify_status()`, and set `last_end = GATE_POS_PARTIAL` so it fires once.
  - Add `"gate_logic.c"` to `firmware/main/CMakeLists.txt` SRCS.
- [ ] **Step 6: Build** gate firmware: in an ESP-IDF v5.4.4 shell, `cd firmware && idf.py build` — Expected: build succeeds, no new warnings.
- [ ] **Step 7: Commit** `git add firmware/main/gate_logic.* firmware/main/app_gate.* firmware/main/CMakeLists.txt firmware/test_host && git commit -m "Track how each gate move ends and detect moves started outside the firmware"`

### Task 2: Gate — `GET /status`

**Files:**
- Modify: `firmware/main/gate_logic.h/.c`, `firmware/main/app_diag.c` (handler next to `go_get` `:774`; URI table `:1208`; `max_uri_handlers` `:1197` → 11)
- Test: `firmware/test_host/test_gate_logic.c`

**Interfaces:**
- Consumes: Task 1 enums, `gate_get_position()`, `gate_get_movement()`, `gate_get_state()`, `gate_get_move_result()`.
- Produces: `int gate_format_status(char *buf, size_t n, gate_position_t pos, gate_movement_t mv, gate_move_result_t res, bool busy);` writing exactly
  `pos=<open|closed|partial|unknown> move=<opening|closing|none> result=<none|reached|stopped|timeout|obstructed> busy=<0|1>\n` and returning the length (snprintf semantics). This line is the contract Task 4 parses.

- [ ] **Step 1: Failing tests:**
  - `test_format_status_open_reached`: `(OPEN, NONE, REACHED, false)` → `"pos=open move=none result=reached busy=0\n"`
  - `test_format_status_closing_busy`: `(PARTIAL, CLOSING, NONE, true)` → `"pos=partial move=closing result=none busy=1\n"`
  - `test_format_status_truncates`: `n=8` → return value equals full length, `buf` NUL-terminated within 8 bytes.
- [ ] **Step 2: Run** `sh run.sh` — Expected: FAIL (undefined `gate_format_status`).
- [ ] **Step 3: Implement** `gate_format_status`.
- [ ] **Step 4: Run** `sh run.sh` — Expected: `OK`.
- [ ] **Step 5: Add `status_get`** in `app_diag.c`: same prefetch guard and constant key check as `go_get` (403 on bad key, log without the key), `Content-Type: text/plain`, `Cache-Control: no-store`, body from `gate_format_status(... busy = gate_get_state() != GATE_STATE_IDLE)`. Register `{ "/status", HTTP_GET, status_get }`, bump `max_uri_handlers` to 11.
- [ ] **Step 6: Build and bench-check** `idf.py build`; OTA/flash one gate (`idf.py -p COMx flash`, never `erase-flash`). Then from a PC on the LAN: `curl "http://192.168.2.13/status?k=<key>"` → one line as above; `curl "http://192.168.2.13/status?k=bad"` → 403. Open the gate with its original remote and poll: `move=opening` appears within ~1 s, then `pos=open move=none result=reached`.
- [ ] **Step 7: Document** `/status` in `docs/DIAGNOSTIC_AP.md` next to `/go` (one short section: URL, key, the exact line format).
- [ ] **Step 8: Commit** `git commit -m "Add /status for machine-readable gate state"` (gate_logic, app_diag.c, test, doc).

### Task 3: LoRa project skeleton and packet protocol

**Files:**
- Create: `lora/CMakeLists.txt` (`project(gate_lora)`), `lora/sdkconfig.defaults` (`CONFIG_IDF_TARGET="esp32s3"`, `CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y`, `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`), `lora/sdkconfig.relay` (`CONFIG_LORA_ROLE_RELAY=y`), `lora/sdkconfig.remote1` / `.remote2` (`CONFIG_LORA_ROLE_REMOTE=y`, `CONFIG_LORA_REMOTE_ID=1`/`2`)
- Create: `lora/main/CMakeLists.txt`, `lora/main/Kconfig.projbuild` (choice `LORA_ROLE` = `LORA_ROLE_REMOTE`/`LORA_ROLE_RELAY`; int `LORA_REMOTE_ID` range 1–2, depends on remote), `lora/main/app_main.c` (calls `remote_main()` or `relay_main()`; stubs log "not yet" for now)
- Create: `lora/main/proto.h`, `lora/main/proto.c`, `lora/main/hmac_mbedtls.c`, `lora/main/secrets.example.h`
- Create: `lora/test_host/fake_hmac.c`, `lora/test_host/test_proto.c`, `lora/test_host/run.sh`
- Modify: `.gitignore` (`lora/build*/`, `lora/sdkconfig`, `lora/sdkconfig.old`, `lora/managed_components/`, `lora/dependencies.lock`, `lora/main/secrets.h`)
- Also commit: `docs/superpowers/specs/2026-11-19-lora-remote-design.md`, this plan, `hardware/case2/`, `hardware/official_case/`, `hardware/remote_case/`

**Interfaces:**
- Produces (`proto.h`):
  ```c
  #define LR_KEY_LEN 16
  #define LR_NONCE_LEN 8
  #define LR_MAC_LEN 8
  #define LR_MAX_PKT 20
  typedef enum { LR_HELLO = 1, LR_NONCE = 2, LR_CMD = 3, LR_REPLY = 4 } lr_type_t;
  typedef enum { LR_GATE_FRONT = 0, LR_GATE_BACK = 1 } lr_gate_t;
  typedef enum { LR_CMD_OPEN = 0, LR_CMD_CLOSE = 1, LR_CMD_PARTIAL = 2 } lr_cmd_t;
  typedef enum { LR_STAGE_ACK = 0, LR_STAGE_FINAL = 1 } lr_stage_t;
  typedef enum { LR_RES_MOVING = 1, LR_RES_BUSY, LR_RES_UNREACHABLE,
                 LR_RES_OPEN, LR_RES_CLOSED, LR_RES_STOPPED, LR_RES_FAULT } lr_result_t;
  typedef enum { LR_OK = 0, LR_BAD_LEN, LR_BAD_TYPE, LR_BAD_FIELD, LR_BAD_MAC } lr_err_t;
  typedef struct { uint8_t type, rid, gate, cmd, stage, result; uint8_t nonce[LR_NONCE_LEN]; } lr_msg_t;
  size_t   lr_encode(const lr_msg_t *m, const uint8_t key[LR_KEY_LEN], uint8_t out[LR_MAX_PKT]);
  lr_err_t lr_decode(const uint8_t *buf, size_t len, const uint8_t key[LR_KEY_LEN], lr_msg_t *out);
  int      lr_peek_rid(const uint8_t *buf, size_t len);   /* -1 if len < 2 */
  void     lr_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len, uint8_t out[32]);
  ```
  Wire layout (MAC = first 8 bytes of HMAC over all preceding bytes, compared in constant time):
  - HELLO `[type][rid][mac8]` = 10 B
  - NONCE `[type][rid][nonce8][mac8]` = 18 B
  - CMD   `[type][rid][gate][cmd][nonce8][mac8]` = 20 B
  - REPLY `[type][rid][stage][result][nonce8][mac8]` = 20 B
  Decode checks length for the type, type range, then MAC, then field ranges (gate ≤ 1, cmd ≤ 2, stage ≤ 1, result 1..7).
- `secrets.example.h`: `WIFI_SSID`, `WIFI_PASS`, `GATE_IP[2]` (`[LR_GATE_FRONT]="192.168.2.13"`, `[LR_GATE_BACK]="192.168.2.12"`), `GATE_KEY[2]` (32-hex link keys), `REMOTE_KEYS[2][LR_KEY_LEN]` (index = remote id − 1), with a comment: generate keys with `python -c "import os;print(os.urandom(16).hex())"`.

- [ ] **Step 1: Failing tests** in `test_proto.c` (`fake_hmac.c`: deterministic keyed mix of key and every message byte into 32 bytes, e.g. FNV-1a per output byte seeded by key — must change if any input byte changes):
  - `test_cmd_roundtrip`: encode CMD (rid 1, BACK, PARTIAL, nonce 0..7) → length 20 → decode with same key → `LR_OK`, all fields equal.
  - `test_each_packet_type_roundtrip`: HELLO 10 B, NONCE 18 B, REPLY 20 B (stage FINAL, result CLOSED) round-trip.
  - `test_any_flipped_byte_rejected`: for every byte index of an encoded CMD, flip one bit → decode ≠ `LR_OK`.
  - `test_wrong_key_rejected`: decode with another key → `LR_BAD_MAC`.
  - `test_truncated_rejected`: CMD bytes with len 19 → `LR_BAD_LEN`; len 0 and 1 → `LR_BAD_LEN`; `lr_peek_rid(buf,1) == -1`.
  - `test_type_confusion_rejected`: a valid NONCE packet with its type byte rewritten to CMD → not `LR_OK`.
  - `test_field_range_rejected`: CMD with gate=2 encoded (bypassing validation) and re-MAC'd → `LR_BAD_FIELD`.
  - `run.sh` builds each `test_*.c` with `fake_hmac.c` and whichever of `../main/proto.c`, `../main/relay_logic.c`, `../main/remote_logic.c` exist (`-std=c11 -Wall -Werror -I../main`), runs them, and exits non-zero on any failure.
- [ ] **Step 2: Run** `cd lora/test_host && sh run.sh` — Expected: FAIL (no `proto.h`).
- [ ] **Step 3: Implement** `proto.c`; `hmac_mbedtls.c` implements `lr_hmac_sha256` with `mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), ...)`.
- [ ] **Step 4: Run** `sh run.sh` — Expected: all `OK`.
- [ ] **Step 5: Build both roles** (IDF 5.4.4 shell, from `lora/`):
  `idf.py -B build_relay -D SDKCONFIG=build_relay/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.relay" build` and the same with `build_remote1`/`sdkconfig.remote1` — Expected: both succeed (copy `secrets.example.h` to `secrets.h` first).
- [ ] **Step 6: Commit** `git commit -m "Add LoRa remote project skeleton and signed packet protocol"` (plus spec, plan, hardware/ folders, .gitignore).

### Task 4: Relay logic (pure)

**Files:**
- Create: `lora/main/relay_logic.h`, `lora/main/relay_logic.c`, `lora/test_host/test_relay_logic.c`

**Interfaces:**
- Consumes: `proto.h` enums.
- Produces:
  ```c
  #define RL_NONCE_TTL_MS 3000
  typedef struct { uint8_t nonce[LR_NONCE_LEN]; uint32_t issued_ms; bool live;
                   uint8_t used[LR_NONCE_LEN]; bool has_used; } rl_nonce_slot_t;
  typedef enum { RL_FRESH, RL_DUPLICATE, RL_REJECT } rl_check_t;
  void       rl_nonce_issue(rl_nonce_slot_t *s, const uint8_t fresh[LR_NONCE_LEN], uint32_t now_ms);
  rl_check_t rl_nonce_check(rl_nonce_slot_t *s, const uint8_t nonce[LR_NONCE_LEN], uint32_t now_ms);
      /* FRESH: matches live nonce, (now-issued) < TTL using unsigned subtraction; consumes it (live=false, used=nonce).
         DUPLICATE: equals `used`. REJECT: anything else. */

  typedef enum { GS_POS_UNKNOWN, GS_POS_OPEN, GS_POS_CLOSED, GS_POS_PARTIAL } gs_pos_t;
  typedef enum { GS_MOVE_NONE, GS_MOVE_OPENING, GS_MOVE_CLOSING } gs_move_t;
  typedef enum { GS_RES_NONE, GS_RES_REACHED, GS_RES_STOPPED, GS_RES_TIMEOUT, GS_RES_OBSTRUCTED } gs_res_t;
  typedef struct { gs_pos_t pos; gs_move_t move; gs_res_t result; bool busy; } gate_status_t;
  bool rl_parse_status(const char *body, gate_status_t *out);   /* Task 2 line format; false if any key missing/unknown */

  typedef enum { RL_ACT_NONE, RL_ACT_OPEN, RL_ACT_CLOSE, RL_ACT_PARTIAL, RL_ACT_STOP } rl_action_t;
  rl_action_t rl_decide(lr_cmd_t cmd, const gate_status_t *st, lr_result_t *immediate);
      /* opposite direction while moving -> STOP; same direction while moving -> NONE, *immediate=MOVING;
         OPEN at pos OPEN (not moving) -> NONE, *immediate=OPEN; CLOSE at CLOSED -> NONE, *immediate=CLOSED;
         otherwise the matching action, *immediate untouched. PARTIAL counts as opening direction. */
  bool rl_final(const gate_status_t *st, lr_result_t *out);
      /* false while busy, moving, or result NONE. REACHED+OPEN->OPEN, REACHED+CLOSED->CLOSED,
         REACHED+other->FAULT, STOPPED->STOPPED, TIMEOUT/OBSTRUCTED->FAULT. */

  #define RL_MAX_REQ 2
  typedef struct { uint8_t rid; uint8_t nonce[LR_NONCE_LEN]; } rl_req_t;
  typedef struct { bool active; uint32_t started_ms; rl_req_t req[RL_MAX_REQ]; int n; } rl_job_t;   /* one per gate */
  void rl_job_add(rl_job_t *j, uint8_t rid, const uint8_t nonce[LR_NONCE_LEN], uint32_t now_ms);
      /* starts the job if inactive; same rid replaces its entry; otherwise appends (max RL_MAX_REQ). */
  ```

- [ ] **Step 1: Failing tests:**
  - `test_nonce_fresh_then_duplicate`: issue, check → `RL_FRESH`; check same → `RL_DUPLICATE`.
  - `test_nonce_expired`: issue at 1000, check at 4000 → `RL_REJECT`; at 3999 → `RL_FRESH`.
  - `test_nonce_reissue_voids_old`: issue A, issue B, check A → `RL_REJECT`, check B → `RL_FRESH`.
  - `test_nonce_zeroed_slot_rejects`: `rl_nonce_slot_t s = {0}`, check all-zero nonce → `RL_REJECT` (relay just rebooted).
  - `test_nonce_ttl_across_wrap`: issue at `0xFFFFFF00`, check at `0x00000500` (1536 ms later) → `RL_FRESH`; issue at `0xFFFFF000`, check at `0x00000100` (4352 ms later) → `RL_REJECT`.
  - `test_parse_status_ok`: `"pos=closed move=none result=reached busy=0\n"` → fields; `test_parse_status_bad`: `""`, `"pos=open"`, `"pos=sideways move=none result=none busy=0"` → false.
  - `test_decide_matrix`: table over (cmd × {open/closed/partial pos} × {none/opening/closing}) asserting the action and `immediate` per the rules above, including `test_decide_already_there` (OPEN at OPEN → NONE/OPEN; CLOSE at CLOSED → NONE/CLOSED) and CLOSE while OPENING → STOP, PARTIAL while CLOSING → STOP.
  - `test_final_mapping`: each row of the `rl_final` rule; busy=1 with REACHED → false.
  - `test_job_two_requesters_both_notified`: add rid 1, add rid 2 → `n == 2`; add rid 1 again with new nonce → `n == 2`, rid 1 entry has new nonce.
- [ ] **Step 2: Run** `sh run.sh` — Expected: FAIL (missing symbols).
- [ ] **Step 3: Implement** `relay_logic.c`.
- [ ] **Step 4: Run** `sh run.sh` — Expected: all `OK`.
- [ ] **Step 5: Commit** `git commit -m "Add relay decision logic with nonce handling"`

### Task 5: Remote logic (pure)

**Files:**
- Create: `lora/main/remote_logic.h`, `lora/main/remote_logic.c`, `lora/test_host/test_remote_logic.c`

**Interfaces:**
- Consumes: `lr_result_t`.
- Produces:
  ```c
  typedef enum { LED_OFF = 0, LED_R = 1, LED_G = 2, LED_B = 4,
                 LED_AMBER = 3, LED_CYAN = 6, LED_PURPLE = 5 } led_color_t;
  typedef struct { led_color_t color; uint8_t count; uint16_t on_ms, off_ms; } led_blink_t;
  #define RM_NO_REPLY 100            /* local outcome, outside lr_result_t range */
  #define RM_BATT_LOW 101
  #define RM_BATT_CUTOFF 102
  led_blink_t rm_led_for(int outcome);
      /* MOVING G×1 150/150; OPEN G×2 150/150; CLOSED B×2; STOPPED CYAN×2; BUSY AMBER×1 300/0;
         FAULT AMBER×3 150/150; UNREACHABLE R×4 80/80; RM_NO_REPLY R×1 2000/0;
         RM_BATT_LOW PURPLE×1 300/0; RM_BATT_CUTOFF PURPLE×3 150/150. */
  typedef enum { RM_BATT_OK, RM_BATT_LOW_STATE, RM_BATT_CUTOFF_STATE } rm_batt_t;
  rm_batt_t rm_batt_classify(uint32_t mv);    /* <1000 OK (no divider); <3300 CUTOFF; <3500 LOW; else OK */
  int rm_count_presses(const bool *pressed, size_t n, size_t debounce);
      /* number of released->pressed transitions where the new level holds >= debounce samples;
         the sample array starts with the wake press already held (counts as press 1). */
  ```

- [ ] **Step 1: Failing tests:**
  - `test_led_table`: every outcome above returns the exact colour/count; no two of {MOVING, OPEN, CLOSED, STOPPED, BUSY, FAULT, UNREACHABLE, NO_REPLY} share (color,count).
  - `test_batt_unknown_is_ok`: `rm_batt_classify(0) == RM_BATT_OK`, `(999) == OK`.
  - `test_batt_thresholds`: 3299 → CUTOFF, 3300 → LOW, 3499 → LOW, 3500 → OK, 4200 → OK.
  - `test_presses_single`: held 20 samples then released → 1.
  - `test_presses_double`: held 10, released 10, held 10 → 2.
  - `test_presses_bounce_ignored`: held 10, released 1, held 10 (debounce 3) → 1.
- [ ] **Step 2: Run** `sh run.sh` — Expected: FAIL.
- [ ] **Step 3: Implement** `remote_logic.c`.
- [ ] **Step 4: Run** `sh run.sh` — Expected: all `OK`.
- [ ] **Step 5: Commit** `git commit -m "Add remote LED table, battery thresholds and press counting"`

### Task 6: Radio, LED and battery drivers + bench link test (needs hardware)

**Files:**
- Create: `lora/main/board.h` (all pin numbers and LoRa constants from Global Constraints), `lora/main/radio.h`, `lora/main/radio.cpp`, `lora/main/EspHal.h` (copied from RadioLib 7.4.0 `examples/NonArduino/ESP-IDF/main/EspHal.h`), `lora/main/idf_component.yml` (RadioLib dependency as in that example, pinned to `7.4.0`), `lora/main/led.h/.c`, `lora/main/batt.h/.c`
- Create: `docs/LORA_REMOTE.md` (wiring table for the remote, photo-free ASCII of the case layout, build/flash commands from Task 3 Step 5)

**Interfaces:**
- Produces:
  ```c
  /* radio.h — extern "C" */
  bool radio_init(void);                                    /* begin + all Global Constraints LoRa settings */
  bool radio_send(const uint8_t *buf, size_t len);          /* blocking TX, returns to RX */
  int  radio_recv(uint8_t *buf, size_t cap, uint32_t timeout_ms);  /* bytes or 0 on timeout; waits on DIO1 */
  void radio_sleep(void);                                   /* SX1262 warm sleep */
  int  radio_dio1_gpio(void);                               /* for light-sleep wake config */
  /* led.h */  void led_init(void); void led_play(led_blink_t b); void led_off(void);
  /* batt.h */ uint32_t batt_mv(void);   /* adc_oneshot ADC1 + curve-fit calibration, ×2 for divider, median of 5 */
  ```

- [ ] **Step 1: Verify the kit pin map** against Seeed's XIAO ESP32S3 + Wio-SX1262 kit schematic / wiki; if any pin in Global Constraints differs, fix `board.h` *and* the spec's Remote power section before continuing.
- [ ] **Step 2: Implement** drivers. `radio.cpp`: RadioLib `SX1262` on `EspHal`, `begin(866.0, 125.0, 9, 7, 0x12, 20, 8, 1.8, false)`, `setDio2AsRfSwitch(true)`, `setRfSwitchPins(38, RADIOLIB_NC)`, `setCRC(2)`. `led.c`: plain GPIO outputs (no PWM). `batt.c`: GPIO4 = ADC1_CH3, 12 dB attenuation.
- [ ] **Step 3: Temporary bench app** (guarded by `#ifdef CONFIG_LORA_BENCH`, Kconfig bool default n): relay role prints every received packet + RSSI; remote role sends a counter every 2 s and blinks green on each echoed reply. Flash two kits with antennas attached.
- [ ] **Step 4: Verify on the bench:** relay log shows counters with RSSI; remote blinks green each time. Then walk the remote to the farthest point you expect to use it (car at the road) and confirm packets still arrive; note RSSI/SNR in `docs/LORA_REMOTE.md`.
- [ ] **Step 5: Verify battery reading:** remote on LiPo, log `batt_mv()`; compare with a multimeter on BAT+ — within ±100 mV, otherwise add a fixed correction constant in `batt.c` with a `ponytail:` comment.
- [ ] **Step 6: Commit** `git commit -m "Add SX1262, LED and battery drivers with bench link test"`

### Task 7: Relay firmware

**Files:**
- Create: `lora/main/relay_main.c`, `lora/tools/mock_gate.py`
- Modify: `lora/main/app_main.c`, `docs/LORA_REMOTE.md` (relay install + mock-gate testing)

**Interfaces:**
- Consumes: `proto.h`, `relay_logic.h`, `radio.h`, `secrets.h`.
- Produces: `void relay_main(void);`
- `mock_gate.py`: `python mock_gate.py --port 8080 --key test` serves `/go?c=&k=` (303 + `ok`/`rejected`; `rejected` while moving except `stop`) and `/status?k=` in the Task 2 line format; simulates 8 s travel; `--fail-move` makes moves end in `timeout`.

- [ ] **Step 1: Implement `relay_main`:**
  - Wi-Fi STA from `secrets.h`, auto-reconnect.
  - **Radio task** owns the radio: on HELLO (valid MAC for `REMOTE_KEYS[rid-1]`) → `esp_fill_random` nonce, `rl_nonce_issue`, send NONCE. On CMD → `rl_nonce_check`: `RL_REJECT` drop silently; `RL_DUPLICATE` resend cached ACK for that rid; `RL_FRESH` → post `{rid, gate, cmd, nonce}` to that gate's job queue. Sends anything the gate tasks queue for TX.
  - **One gate task per gate:** GET `/status` → `rl_decide`. Action → GET `/go?c=open|close|partial|stop&k=` with `disable_auto_redirect = true`, 3000 ms timeout; connect/timeout/non-303 → ACK `UNREACHABLE`; body `rejected` → ACK `BUSY`; `ok` (or `NONE` + `immediate`) → ACK (`MOVING` or the immediate final as a FINAL-stage reply), cache the ACK bytes per rid, `rl_job_add`. While the job is active poll `/status` every 1000 ms; `rl_final` true → send FINAL to every requester (each with its own key and nonce), end job; 40000 ms without final → FINAL `FAULT`.
  - Serial console hook (`esp_console`, only in relay builds): `req <front|back> <open|close|partial>` posts a job as if from remote id 1 with a dummy nonce and logs, instead of transmitting, every reply it would send. This tests the gate side without a remote.
- [ ] **Step 2: Bench test against the mock gate:** point `GATE_IP[LR_GATE_FRONT]` at the PC running `mock_gate.py --key test` (and `GATE_KEY` = `test`). In `idf.py monitor`: `req front open` → log shows `/go ok` → reply ACK MOVING → polls → reply FINAL OPEN. `req front close` during the 8 s travel of an open → `/go c=stop` → FINAL STOPPED. Restart mock with `--fail-move` → FINAL FAULT. Stop the mock → ACK UNREACHABLE. `req front open` when already open → FINAL OPEN with no `/go` in the mock log.
- [ ] **Step 3: Commit** `git commit -m "Add LoRa relay: verifies remotes, drives gates over /go and /status"`

### Task 8: Remote firmware + end-to-end

**Files:**
- Create: `lora/main/remote_main.c`
- Modify: `lora/main/app_main.c`, `docs/LORA_REMOTE.md` (LED legend, charging, flash-mode, adding/revoking a remote key)

**Interfaces:**
- Consumes: everything above. Produces: `void remote_main(void);`

- [ ] **Step 1: Implement `remote_main`** (one press = one pass, then deep sleep):
  1. On wake: `batt_mv()` before any TX → `rm_batt_classify`; CUTOFF → `led_play(rm_led_for(RM_BATT_CUTOFF))`, sleep.
  2. If OPEN and CLOSE both held ≥ 3000 ms → flash mode: LED cyan solid, stay awake 60000 ms, then sleep.
  3. `radio_init`, send HELLO immediately; sample OPEN (if it was the wake source) every 5 ms for 400 ms → `rm_count_presses(..., debounce 3)`: 1 → OPEN, ≥2 → PARTIAL; CLOSE → CLOSE with no window. Read gate select (enable pull-up, read, disable): low = FRONT.
  4. Wait NONCE (1500 ms/try, resend HELLO, max 3 tries; none → `RM_NO_REPLY`). Send CMD; wait ACK (1500 ms/try, resend **identical** CMD bytes, max 3) → none → `RM_NO_REPLY`; NONCE expired (no ACK, relay rejected) after 3 tries → one fresh HELLO round, then `RM_NO_REPLY`.
  5. Only accept replies whose MAC verifies and whose nonce equals the one sent. ACK stage → `led_play` its result; if result is MOVING keep listening (light sleep, wake on DIO1, `radio_recv` total ≤ 45000 ms) for FINAL → `led_play`; lost FINAL → `RM_NO_REPLY`.
  6. Append `RM_BATT_LOW` blink if LOW. `radio_sleep()`, enable RTC pull-ups on GPIO1/2, `esp_sleep_enable_ext1_wakeup(BIT(1)|BIT(2), ESP_EXT1_WAKEUP_ANY_LOW)`, deep sleep. Presses during a pass are ignored.
- [ ] **Step 2: Flash** remote 1 (`build_remote1`) and relay (mock gate first). Verify each LED row of the spec table by forcing it with the mock: open, closed, stopped (press CLOSE while mock opening), busy, fault (`--fail-move`), unreachable (mock stopped), no reply (relay unplugged), double-click → mock logs `c=partial`.
- [ ] **Step 3: Replay check:** add a temporary log of the last CMD packet bytes in the relay; re-send those exact bytes 10 s later from the Task 6 bench app → relay logs `RL_REJECT`, sends nothing, mock gate sees no `/go`. Remove the temporary code.
- [ ] **Step 3b: Sleep current:** measure remote current in deep sleep with a multimeter in series with the battery → expect well under 100 µA; record it in `docs/LORA_REMOTE.md`.
- [ ] **Step 4: Real gates:** point `GATE_IP`/`GATE_KEY` at the real gates (Task 2 firmware installed), reflash relay, install in the junction box. From the car at the road: OPEN → green×1 then green×2 when open; CLOSE → blue×2; CLOSE while opening → cyan×2 and the gate stops; open the gate with its original remote, then press CLOSE on the LoRa remote while it moves → gate stops.
- [ ] **Step 5: Flash remote 2** (`build_remote2`) and repeat one open/close.
- [ ] **Step 6: Commit** `git commit -m "Add LoRa remote firmware"`
