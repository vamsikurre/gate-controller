# Multi-remote pairing Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** One remote firmware for every remote; the relay page lists named remotes (up to 16), adds/renames/disables/removes them and issues a pairing code that a remote takes through its own setup hotspot.

**Architecture:** Pure logic (pairing-code parse/format, slot allocation, both-buttons detection, LED pattern) goes in the host-tested files (`web_util.c`, `relay_logic.c`, `remote_logic.c`). The relay's config grows from 2 to 16 slots with a name and an in-use flag; the page gets a list + Add form. The remote reads its id/key from NVS and, in the both-buttons window, runs a SoftAP + one-page HTTP server (new `remote_setup.c`) that saves them.

**Tech Stack:** ESP-IDF 5.4.5 (C), ESP32-S3, RadioLib via existing `radio.cpp`, esp_wifi SoftAP, esp_http_server, NVS; host tests with gcc (`sh lora/test_host/run.sh`).

**Spec:** `docs/superpowers/specs/2026-12-05-multi-remote-pairing-design.md`

## Global Constraints

- Max remotes: `RELAY_MAX_REMOTES 16`; rid 1..16; rid 0 stays the relay console (`CONSOLE_RID`).
- Pairing code: `<rid>-<32 hex>` (e.g. `3-9f1c…`); accepted with surrounding whitespace trimmed, hex either case; rid 1..16.
- Names: 1..24 bytes, HTML-escaped on output (`wu_html_escape`).
- Both-buttons window: hold 3 s (`FLASH_HOLD_MS`), awake **120 s** (`FLASH_AWAKE_MS 120000`); a both-buttons attempt never sends a command.
- Hotspot: SSID `GateRemote-XXXX` (last 2 MAC bytes, 4 upper-case hex), WPA2 password `REMOTE_SETUP_PASS` from `secrets.h` (8..63 chars, `_Static_assert`ed), page at `http://192.168.4.1/`.
- The remote's page never shows the stored key. A remote without stored id/key never transmits.
- No change to packet formats, HMAC, nonces (`proto.c/.h` untouched).
- NVS: relay keeps `rkey%d`/`ren%d`/`rset%d`/`rec%d`, adds `rnm%d` (name), `ruse%d` (u8 in use); remote namespace `remote` adds `rid` (u8), `key` (16-byte blob), keeps `set`.
- Builds: one remote build `build_remote` from `sdkconfig.defaults;sdkconfig.remote`; relay build unchanged.

## Review Focus

1. Pairing code pasted from a phone with a trailing newline/space, or upper-case hex → accepted (test in Task 1).
2. Removing remote 1 or 2, then rebooting the relay → stays removed, not re-seeded from `REMOTE_KEYS` (test in Task 2: `slot_migrate` only when `ruse` absent; bench check in Task 6).
3. Name with `<`, `"`, `&` or multi-byte UTF-8 → shown escaped, never breaks the page; >24 bytes rejected (test in Task 1 for `wu_valid_name`).
4. Both buttons pressed with a gap of up to ~250 ms, or released before 3 s → no command sent (test in Task 1 for `rm_both_pressed`; bench check in Task 6 via mock-gate log).
5. Setup window where nobody saves → Wi-Fi stops and the remote sleeps after 120 s (bench check in Task 6).

---

### Task 1: Pure helpers with host tests

**Files:**
- Modify: `lora/main/web_util.h`, `lora/main/web_util.c`
- Modify: `lora/main/relay_logic.h`, `lora/main/relay_logic.c`
- Modify: `lora/main/remote_logic.h`, `lora/main/remote_logic.c`
- Test: `lora/test_host/test_web_util.c`, `lora/test_host/test_relay_logic.c`, `lora/test_host/test_remote_logic.c`

**Interfaces:**
- Produces:
  - `bool wu_parse_pairing(const char *s, uint8_t *rid, uint8_t key[16]);` — trims ASCII whitespace both ends; `N-<32hex>`, N 1..16 (no leading zeros, no sign).
  - `void wu_pairing_code(uint8_t rid, const uint8_t key[16], char out[WU_PAIRING_LEN]);` with `#define WU_PAIRING_LEN 36` (2-digit rid + '-' + 32 + NUL).
  - `bool wu_valid_name(const char *s);` — 1..24 bytes, no control chars (< 0x20).
  - `int rl_slot_lowest_free(const bool in_use[], int n);` — lowest index with `!in_use[i]`, or -1.
  - `bool rl_slot_migrate(const uint8_t key[16]);` — true if key is not all zeros (old slot counts as in use).
  - `RL_MAX_REQ` raised 2 → 8 in `relay_logic.h`.
  - `bool rm_both_pressed(const bool *other, size_t n, size_t debounce);` — true if `other` holds pressed for `debounce` consecutive samples anywhere in `n`.
  - `RM_NOT_SET_UP` outcome in `remote_logic.h` (next free value after `RM_BATT_CUTOFF`); `rm_led_for(RM_NOT_SET_UP)` = `{ LED_PURPLE, 2, 600, 300 }`.

- [ ] **Step 1: Write the failing tests**

```c
/* test_web_util.c */
uint8_t rid, k[16];
assert(wu_parse_pairing("3-000102030405060708090a0b0c0d0e0f", &rid, k) && rid == 3 && k[15] == 0x0f);
assert(wu_parse_pairing("  16-000102030405060708090A0B0C0D0E0F\r\n", &rid, k) && rid == 16);
assert(!wu_parse_pairing("0-000102030405060708090a0b0c0d0e0f", &rid, k));
assert(!wu_parse_pairing("17-000102030405060708090a0b0c0d0e0f", &rid, k));
assert(!wu_parse_pairing("03-000102030405060708090a0b0c0d0e0f", &rid, k));
assert(!wu_parse_pairing("3-000102030405060708090a0b0c0d0e0", &rid, k));     /* 31 hex */
assert(!wu_parse_pairing("3-000102030405060708090a0b0c0d0e0f0", &rid, k));   /* 33 hex */
assert(!wu_parse_pairing("3-00010203040506070809xa0b0c0d0e0f", &rid, k));
assert(!wu_parse_pairing("3 000102030405060708090a0b0c0d0e0f", &rid, k));
char code[WU_PAIRING_LEN];
wu_pairing_code(12, k, code);
uint8_t r2, k2[16];
assert(wu_parse_pairing(code, &r2, k2) && r2 == 12 && memcmp(k, k2, 16) == 0);
assert(wu_valid_name("Amma") && wu_valid_name("Ravi's car <2> & \"x\"") && wu_valid_name("అమ్మ"));
assert(!wu_valid_name("") && !wu_valid_name("1234567890123456789012345") && !wu_valid_name("a\tb"));

/* test_relay_logic.c */
bool use[4] = { true, false, true, false };
assert(rl_slot_lowest_free(use, 4) == 1);
bool full[2] = { true, true };
assert(rl_slot_lowest_free(full, 2) == -1);
uint8_t zero[16] = { 0 }, some[16] = { 0 }; some[7] = 1;
assert(!rl_slot_migrate(zero) && rl_slot_migrate(some));
/* three remotes join one move */
rl_job_t j = { 0 }; uint8_t n[LR_NONCE_LEN] = { 0 };
rl_job_add(&j, 1, n, 0, LR_CMD_OPEN); rl_job_add(&j, 2, n, 0, LR_CMD_OPEN); rl_job_add(&j, 3, n, 0, LR_CMD_OPEN);
assert(j.n == 3);

/* test_remote_logic.c */
bool late[60] = { 0 }; for (int i = 50; i < 60; i++) late[i] = true;   /* second button at 250 ms (5 ms samples) */
assert(rm_both_pressed(late, 60, 3));
bool blip[60] = { 0 }; blip[10] = true;                                /* 5 ms bounce */
assert(!rm_both_pressed(blip, 60, 3));
led_blink_t b = rm_led_for(RM_NOT_SET_UP);
assert(b.color == LED_PURPLE && b.count == 2 && b.on_ms == 600);
```

- [ ] **Step 2: Run tests to verify they fail**

Run: `sh lora/test_host/run.sh`
Expected: compile error, undefined `wu_parse_pairing` (and the others).

- [ ] **Step 3: Implement the functions listed under Interfaces** in the files named; `RL_MAX_REQ` → 8.

- [ ] **Step 4: Run tests to verify they pass**

Run: `sh lora/test_host/run.sh`
Expected: `test_proto OK`, `test_relay_logic OK`, `test_remote_logic OK`, `test_web_util OK`.

- [ ] **Step 5: Commit** — `git commit -m "LoRa: pairing code, name, slot and both-buttons helpers"`

---

### Task 2: Relay config — 16 named slots

**Files:**
- Modify: `lora/main/relay_config.h`, `lora/main/relay_config.c`
- Modify: `lora/main/relay_main.c` (`NUM_REMOTES` → `RELAY_MAX_REMOTES`, `key_for()`)

**Interfaces:**
- Consumes: `rl_slot_migrate`, `wu_valid_name` (Task 1).
- Produces (relay_config.h):
  - `#define RELAY_MAX_REMOTES 16`
  - `relay_cfg_t`: `rkey[RELAY_MAX_REMOTES][LR_KEY_LEN]`, `renabled[RELAY_MAX_REMOTES]`, `rset[RELAY_MAX_REMOTES]`, new `bool ruse[RELAY_MAX_REMOTES]`, new `char rname[RELAY_MAX_REMOTES][25]`. Gate arrays stay `[2]`.
  - `void rec_clear(int rid);` — zeroes and persists slot rid's record.
  - `rec_*` and all loops use `RELAY_MAX_REMOTES`.

- [ ] **Step 1: Load.** Per slot i: `rkey%d` falls back to `REMOTE_KEYS[i]` only for i < 2 (zeros otherwise). `ruse%d`: if present use it; if absent → `rl_slot_migrate(key)` and, when true, name `"Remote <i+1>"` (and persist both on first save). `rnm%d` defaults to `""`. `ren%d` default 1.
- [ ] **Step 2: Save/validate.** `cfg_set` writes `rnm%d`, `ruse%d` for every slot; `valid()` rejects a changed name failing `wu_valid_name` on an in-use slot. Removal = caller sets `ruse=false`, zero key, `rname=""`, `rset` default — written as values, never `nvs_erase_key`. `cfg_reset()` still keeps keys, names, in-use, enabled, records.
- [ ] **Step 3: Radio side.** `relay_main.c`: nonce slots, last-ACK buffers sized `RELAY_MAX_REMOTES`; `key_for(rid)` returns false unless `1 <= rid <= RELAY_MAX_REMOTES && ruse && renabled`.
- [ ] **Step 4: Build the relay.** Run (PowerShell, env per `docs/DEV_SETUP.md`): `idf.py -B build_relay build`. Expected: `Project build complete`. Then `sh lora/test_host/run.sh` → all OK.
- [ ] **Step 5: Commit** — `git commit -m "Relay: 16 remote slots with names and in-use flag"`

---

### Task 3: Relay page — list, add, rename, remove, pairing code

**Files:**
- Modify: `lora/main/relay_web.c`

**Interfaces:**
- Consumes: `relay_cfg_t` fields and `rec_clear` (Task 2); `rl_slot_lowest_free`, `wu_pairing_code`, `wu_parse_pairing`, `wu_valid_name`, `wu_html_escape` (Task 1).
- Produces: `POST /remote` actions `a=add` (field `n` name), `rename` (`r`, `n`), `remove` (`r`), `enable`, `disable`, `newkey`, `setkey` (`k` = pairing code, its rid must equal `r`). `form_int(body, "r", 1, RELAY_MAX_REMOTES, 0)`.

- [ ] **Step 1: Remotes card.** Render one block per slot with `ruse` (name escaped, existing last-used/battery/signal/firmware lines, Enable/Disable, Rename form, New key, Set key, Remove with `confirm()`, settings form). Under it an **Add remote** form (name input, `maxlength=24`). No slots in use → one line "No remotes yet".
- [ ] **Step 2: Actions.** `add`: `wu_valid_name` else flash error; `rl_slot_lowest_free(ruse, 16)`, -1 → "All 16 remote slots are in use."; fresh `esp_fill_random` key, `ruse/renabled=true`, name, default `rset`, `rec_clear`, `cfg_set`, then the pairing page. `remove`: clear as in Task 2 Step 2 + `rec_clear`. `newkey`: as today but the page shows the pairing code. `setkey`: parse with `wu_parse_pairing`, rid mismatch → error.
- [ ] **Step 3: Pairing page copy.** Exact text: heading "Pairing code for <name>", the code in a read-only `<input>` + **Copy** button (select + `document.execCommand('copy')`), "Shown only this once.", and steps: "1. On the remote, hold OPEN and CLOSE together until the light turns cyan. 2. On your phone, join Wi-Fi GateRemote-XXXX. 3. Open http://192.168.4.1 and paste this code." Remove all "edit REMOTE_KEYS and reflash" text and confirm()s.
- [ ] **Step 4: Stack.** `hc.stack_size = 8192` (a `relay_cfg_t` copy is now ~1 KB per handler).
- [ ] **Step 5: Build + host tests.** `idf.py -B build_relay build` → complete; `sh lora/test_host/run.sh` → all OK.
- [ ] **Step 6: Commit** — `git commit -m "Relay page: named remote list, add/rename/remove, pairing codes"`

---

### Task 4: Remote setup hotspot and stored credentials

**Files:**
- Create: `lora/main/remote_setup.h`, `lora/main/remote_setup.c`
- Modify: `lora/main/CMakeLists.txt` (add `remote_setup.c`)
- Modify: `lora/main/secrets.example.h` (add `REMOTE_SETUP_PASS`, with `_Static_assert(sizeof REMOTE_SETUP_PASS - 1 >= 8 && sizeof REMOTE_SETUP_PASS - 1 <= 63, ...)`)

**Interfaces:**
- Consumes: `wu_parse_pairing`, `wu_form_get`, `wu_html_escape`, `wu_fw_hex`/`wu_fw_from_version` (Task 1 / existing).
- Produces (remote_setup.h):
  - `bool remote_creds_load(uint8_t *rid, uint8_t key[16]);` — NVS `remote`/`rid`,`key`; false if missing or rid outside 1..16.
  - `bool remote_creds_save(uint8_t rid, const uint8_t key[16]);` — writes both, erases `set`, commits.
  - `void remote_setup_run(uint32_t window_ms, uint32_t batt_mv);` — starts SoftAP (`GateRemote-XXXX`, WPA2 `REMOTE_SETUP_PASS`, channel 1, max 2 clients) and HTTP server; `GET /` page, `POST /save` (field `code`); returns when the window ends or 3 s after a successful save; stops HTTP and Wi-Fi before returning.

- [ ] **Step 1: Page content.** `GET /`: firmware (`wu_fw_hex`), battery `X.XX V`, "Set up as remote N" or "Not set up yet", form with one text field "Pairing code" (`autocomplete=off`) + Save. Never print the key. `POST /save`: `wu_parse_pairing` fail → page "That code is not valid. Copy it again from the relay page." ; success → `remote_creds_save`, page "Saved as remote N. The remote will go to sleep — then press a button to test."
- [ ] **Step 2: Build.** `idf.py -B build_relay build` (same component) → complete. `secrets.h` must gain `REMOTE_SETUP_PASS` (owner's copy; tell the owner).
- [ ] **Step 3: Commit** — `git commit -m "Remote: setup hotspot page and stored id/key"`

---

### Task 5: Remote — one firmware, not-set-up, both-buttons, 120 s

**Files:**
- Modify: `lora/main/remote_main.c`
- Modify: `lora/main/Kconfig.projbuild` (remove `LORA_REMOTE_ID`)
- Create: `lora/sdkconfig.remote` (`CONFIG_LORA_ROLE_REMOTE=y`); Delete: `lora/sdkconfig.remote1`, `lora/sdkconfig.remote2`

**Interfaces:**
- Consumes: `remote_creds_load`, `remote_setup_run` (Task 4); `rm_both_pressed`, `RM_NOT_SET_UP` (Task 1).
- Produces: `s_rid`, `s_key[16]` statics replacing `RID`/`KEY` macros; `FLASH_AWAKE_MS 120000`.

- [ ] **Step 1: Credentials.** Load at wake after `settings_load()`. Not loaded → power-on/reset shows `rm_led_for(RM_NOT_SET_UP)` instead of the green "ready"; a press (not both-buttons) shows it and sleeps without `radio_init()`.
- [ ] **Step 2: Both-buttons.** During the existing OPEN double-click sampling also sample CLOSE; after a CLOSE wake sample both for 300 ms (`60` samples at `SAMPLE_MS 5`). If `rm_both_pressed(other, n, 3)` → both-buttons attempt: wait for the 3 s hold as today; held → cyan, `remote_setup_run(FLASH_AWAKE_MS, mv)`, sleep; released early → sleep, nothing sent. Both-buttons works when not set up.
- [ ] **Step 3: Build the one remote image.** `idf.py -B build_remote -D SDKCONFIG=build_remote/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.remote" build` → complete; relay build still completes; `sh lora/test_host/run.sh` → all OK.
- [ ] **Step 4: Commit** — `git commit -m "Remote: one firmware, id/key from setup page, safe both-buttons, 120 s window"`

---

### Task 6: Docs and bench test

**Files:**
- Modify: `docs/LORA_REMOTE.md` (build: one remote image; pairing steps; revoking/removing; not-set-up purple ×2; 120 s window)
- Modify: `docs/TEST_REMOTE_BUILD.md` (flash `build_remote`), `docs/DEV_SETUP.md` (build commands)

- [ ] **Step 1: Docs** as listed; remove every `remote1`/`remote2`/`CONFIG_LORA_REMOTE_ID`/"edit REMOTE_KEYS and reflash" instruction (`grep -rn "remote1\|remote2\|REMOTE_ID\|REMOTE_KEYS" docs lora/main` shows only `secrets*.h` seeding and the relay's slot-1/2 fallback).
- [ ] **Step 2: Bench (with the owner, test board + relay + `lora/tools/mock_gate.py`).** Flash relay and `build_remote`. Expect, in order:
  1. Remote press before pairing → purple ×2, mock log shows no `/go`.
  2. Relay page Add "Test" → pairing code; remote both-buttons → cyan, phone joins `GateRemote-XXXX`, paste, Saved; OPEN/CLOSE work with the usual colours.
  3. Both buttons with a slight gap, released at ~1 s → mock log shows no `/go`.
  4. Disable → red long (no reply); Enable → works. Remove → press gives red; Add again reuses the same number.
  5. Remove remote 1 (migrated slot), reboot relay → still absent.
  6. Leave the setup window untouched → Wi-Fi gone and remote asleep after 120 s.
  7. USB flash during the cyan window still works.
- [ ] **Step 3: Commit** — `git commit -m "Docs: pairing remotes from the relay page"`
