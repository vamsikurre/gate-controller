# LoRa Relay Config Page Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A password-protected web page on the LoRa relay that shows each remote's battery, signal and last use, and edits remote keys, gate IPs/keys, Wi-Fi and TX power, with settings kept in NVS and a fallback hotspot; plus per-remote settings (TX power, double-click window) delivered to the remote in the reply to its next press.

**Architecture:** Remotes add their battery voltage to the signed HELLO. The relay keeps settings and per-remote records in NVS behind a small config module (defaults from `secrets.h`, stored values win), serves one HTML page with esp_http_server (Basic auth + per-boot CSRF token), syncs time over SNTP and opens a `LoRa-Relay` AP when Wi-Fi is down. All parsing/validation/escaping is pure C, host-tested.

**Tech Stack:** ESP-IDF v5.4.4, C11, esp_http_server, NVS, esp_netif_sntp, existing `lora/` project (branch `lora-remote`), MinGW gcc host tests.

**Spec:** `docs/superpowers/specs/2026-11-20-relay-config-page-design.md` (builds on `2026-11-19-lora-remote-design.md`)

## Global Constraints

- HELLO = `[type][rid][chal8][batt_mv u16 LE][sver u8][mac8]` = 21 B; REPLY = `[type][rid][stage][result][nonce8][sver u8][tx_dbm i8][dclick_ms u16 LE][mac8]` = 24 B (`sver` 0 = no change); `LR_MAX_PKT` stays 26.
- Remote settings: TX power 2–22 dBm (default `LORA_POWER_DBM`), double-click 200–1000 ms (default 400), version 1–255 (0 = never set); remote ignores an out-of-range block and applies a valid one from its next press.
- Settings in NVS namespace `relay`; any missing key filled from `secrets.h`; stored values win; reset erases settings only (not remote records).
- Password: `RELAY_PAGE_PASS` in `secrets.h`, ≥ 8 chars, HTTP Basic auth (any user name) on every URL; POSTs need the per-boot token; keys never rendered except once right after "New key", as the direct POST reply.
- Validation: IP = dotted quad with optional `:port`; gate link key = 32 hex; remote key = 32 hex; SSID 1–32; Wi-Fi password empty or 8–63; TX power 2–22 dBm. Everything echoed is HTML-escaped.
- Apply: gate + remote changes immediately; Wi-Fi and TX power after reboot.
- Fallback AP: SSID `LoRa-Relay`, WPA2, password `RELAY_PAGE_PASS`, when no IP for 60 s; off again once connected. Reconnect attempts every 30 s while the AP is up.
- Time: SNTP `pool.ntp.org`, `TZ=IST-5:30`; before sync show uptime-relative "x min ago".
- Battery labels: < 1000 mV "no reading", < 3300 cutoff, < 3500 LOW (same thresholds as `rm_batt_classify`).
- TX power setting affects the relay only.

## Review Focus

1. **Malformed `Authorization` headers** (missing `Basic `, bad base64, no colon, password containing `:`) — must give 401, never crash or accept. Test: `test_auth_malformed` (Task 2).
2. **Form values with `%xx`, `+` and over-long input** — decoded exactly or rejected, never silently truncated into a different valid value (e.g. an SSID cut short). Test: `test_url_decode_and_overflow` (Task 2).
3. **HTML injection through SSID or gate IP** echoed on the page — escaped. Test: `test_html_escape` (Task 2).
4. **Clock not yet synced, or a record newer than "now"** — "time ago" shows "just now"/uptime text, never a negative or huge number. Test: `test_ago_edges` (Task 2).
5. **Pasted remote key with spaces, `0x`, commas or wrong length** — rejected with a message, not half-parsed. Test: `test_parse_key_rejects` (Task 2).
6. **A reply carrying out-of-range remote settings** (tx 30 dBm, double-click 0) — remote keeps its current settings. Test: `test_settings_out_of_range_ignored` (Task 6).

---

## File Structure

```
lora/main/proto.h/.c          MOD  batt_mv in HELLO
lora/main/radio.h, radio.cpp  MOD  radio_snr(), radio_set_power()
lora/main/remote_main.c       MOD  send batt_mv + settings version in HELLO; apply/store settings
lora/main/remote_logic.h/.c   MOD  rm_settings_t, rm_settings_valid()
lora/main/web_util.h/.c       NEW  pure: Basic auth, url-decode, validators, HTML escape, key hex, time-ago
lora/main/relay_config.h/.c   NEW  NVS settings + remote records, mutex, defaults, reset
lora/main/relay_web.h/.c      NEW  esp_http_server page + handlers
lora/main/relay_main.c        MOD  use config, record remotes, fallback AP, SNTP, `config reset`
lora/main/secrets.example.h   MOD  RELAY_PAGE_PASS, revoke wording
lora/main/CMakeLists.txt      MOD  new sources, esp_http_server
lora/test_host/run.sh         MOD  include web_util.c
lora/test_host/test_proto.c, test_web_util.c
docs/LORA_REMOTE.md           MOD  relay page section, revoke via page
```

---

### Task 1: Battery and settings version in HELLO, settings block in REPLY, SNR and TX power on the radio

**Files:**
- Modify: `lora/main/proto.h`, `lora/main/proto.c`, `lora/test_host/test_proto.c`, `lora/main/radio.h`, `lora/main/radio.cpp`, `lora/main/remote_main.c`

**Interfaces:**
- Produces: `lr_msg_t` fields `uint16_t batt_mv` and `uint8_t sver` (HELLO), `uint8_t sver`, `int8_t s_tx_dbm`, `uint16_t s_dclick_ms` (REPLY); `float radio_snr(void);` (last packet); `bool radio_set_power(int dbm);`
- HELLO wire: `[1][rid][chal8][batt lo][batt hi][sver][mac8]` (21 B). REPLY wire: `[4][rid][stage][result][nonce8][sver][tx][dc lo][dc hi][mac8]` (24 B). Decode does not range-check the settings block (Task 6 does).

- [ ] **Step 1: Failing tests** in `test_proto.c`:
  - `test_hello_carries_battery`: HELLO with `batt_mv = 3921, sver = 7` encodes to 21 B and decodes with both equal; `batt_mv = 0` and `65535` round-trip.
  - `test_reply_carries_settings`: REPLY with `sver = 4, s_tx_dbm = 14, s_dclick_ms = 600` encodes to 24 B and round-trips; `s_tx_dbm = -3` round-trips as -3.
  - update `test_each_packet_type_roundtrip`: HELLO 21 B, REPLY 24 B.
  - `test_any_flipped_byte_rejected` extended to a HELLO and a REPLY (flip each byte incl. new fields → not `LR_OK`).
- [ ] **Step 2: Run** `sh lora/test_host/run.sh` — Expected: FAIL (`batt_mv` not a member / length 18).
- [ ] **Step 3: Implement** in `proto.c` (HELLO body 2+8+2+1, REPLY body 4+8+4), little-endian.
- [ ] **Step 4: Run** `sh lora/test_host/run.sh` — Expected: all OK.
- [ ] **Step 5: Radio + remote:** `radio_snr()` → `getSNR()`; `radio_set_power(dbm)` → `setOutputPower(dbm)`, false on error. `remote_main.c`: keep the `batt_mv()` reading and put it (clamped to 0..65535) in the HELLO built in `exchange()` (pass it in), `sver = 0` for now (Task 6 fills it). Relay sends `sver = 0` in every REPLY for now.
- [ ] **Step 6: Build** relay + remote1 (`idf.py -B build_<role> ... build`, see `docs/LORA_REMOTE.md`) — Expected: exit 0, no warnings.
- [ ] **Step 7: Commit** `Battery and settings version in HELLO, settings block in REPLY; SNR and TX power`.

### Task 2: Web helpers (pure)

**Files:**
- Create: `lora/main/web_util.h`, `lora/main/web_util.c`, `lora/test_host/test_web_util.c`
- Modify: `lora/test_host/run.sh` (add `../main/web_util.c` to the optional sources)

**Interfaces:**
- Produces:
  ```c
  bool   wu_auth_ok(const char *authorization, const char *password);  /* "Basic base64(user:pass)", any user; pass may contain ':' after the first */
  bool   wu_form_get(const char *body, const char *key, char *out, size_t cap); /* url-decoded; false if missing or value would not fit */
  bool   wu_valid_ip(const char *s);           /* a.b.c.d (0-255 each) optional :port 1-65535 */
  bool   wu_valid_link_key(const char *s);     /* exactly 32 hex chars */
  bool   wu_parse_key(const char *s, uint8_t out[16]);   /* exactly 32 hex chars, either case */
  void   wu_key_hex(const uint8_t key[16], char out[33]);
  void   wu_key_c_array(const uint8_t key[16], char *out, size_t cap); /* "{ 0x1a, 0x2b, ... }" */
  bool   wu_valid_ssid(const char *s);         /* 1..32 bytes */
  bool   wu_valid_wifi_pass(const char *s);    /* "" or 8..63 */
  bool   wu_valid_power(int dbm);              /* 2..22 */
  size_t wu_html_escape(const char *in, char *out, size_t cap); /* & < > " ' ; always terminated; returns full length */
  void   wu_ago(int64_t then_s, int64_t now_s, char *out, size_t cap); /* "just now", "5 min ago", "3 h ago", "2 days ago" */
  ```
- [ ] **Step 1: Failing tests** in `test_web_util.c`:
  - `test_auth_ok`: `"Basic YWRtaW46c2VjcmV0MTIz"` (admin:secret123) with `"secret123"` → true; wrong password → false; user `x:` with password `a:b` (`"Basic eDphOmI="`) vs `"a:b"` → true.
  - `test_auth_malformed`: NULL, `""`, `"Bearer YWRtaW46c2VjcmV0MTIz"`, `"Basic"`, `"Basic !!!"`, `"Basic YWRtaW4="` (no colon) → false.
  - `test_url_decode_and_overflow`: `"ssid=My%20Home+Net&x=1"` → `"My Home Net"`; missing key → false; value longer than `cap-1` → false; `%zz` → false.
  - `test_validators`: IPs `192.168.2.13` ✓, `192.168.2.13:8080` ✓, `256.1.1.1` ✗, `1.2.3` ✗, `1.2.3.4:0` ✗, `1.2.3.4:` ✗; link key 32 hex ✓ / 31 ✗ / `g` ✗; SSID `""` ✗ 32 ✓ 33 ✗; pass `""` ✓ `"1234567"` ✗ 63 ✓ 64 ✗; power 1 ✗ 2 ✓ 22 ✓ 23 ✗.
  - `test_parse_key_rejects`: valid upper/lower 32 hex → bytes match; `"0x..."`, with spaces, with commas, 31/33 chars → false.
  - `test_key_formats`: `wu_key_hex` / `wu_key_c_array` of `{0x00,0x1a,...}` match exact strings.
  - `test_html_escape`: `<script>"a"&'b'` → `&lt;script&gt;&quot;a&quot;&amp;&#39;b&#39;`; small `cap` → terminated, return = full length.
  - `test_ago_edges`: `then > now` → `"just now"`; 0..59 s → `"just now"`; 300 s → `"5 min ago"`; 3 h; 2 days.
- [ ] **Step 2: Run** `sh lora/test_host/run.sh` — Expected: FAIL (no `web_util.h`).
- [ ] **Step 3: Implement** `web_util.c` (own base64 decoder; no ESP includes).
- [ ] **Step 4: Run** — Expected: all OK.
- [ ] **Step 5: Commit** `Add pure web helpers for the relay page`.

### Task 3: Relay settings and remote records in NVS

**Files:**
- Create: `lora/main/relay_config.h`, `lora/main/relay_config.c`
- Modify: `lora/main/relay_main.c`, `lora/main/secrets.example.h`, `lora/main/CMakeLists.txt`

**Interfaces:**
- Produces:
  ```c
  typedef struct {
      char    wifi_ssid[33], wifi_pass[64];
      char    gate_ip[2][40], gate_key[2][33];
      uint8_t rkey[2][LR_KEY_LEN];
      bool    renabled[2];
      int8_t  tx_dbm;
  } relay_cfg_t;
  typedef struct {
      bool     seen;
      int64_t  last_time;      /* unix seconds; 0 if clock was not synced */
      int64_t  last_uptime_s;  /* esp_timer seconds at that moment */
      uint16_t batt_mv;
      int16_t  rssi;           /* dBm */
      int8_t   snr;            /* dB */
      uint8_t  gate, cmd, result;   /* result 0 = none yet */
  } remote_rec_t;
  void cfg_init(void);                    /* nvs_flash_init done by caller; load, fill missing from secrets.h */
  void cfg_get(relay_cfg_t *out);         /* snapshot under mutex */
  bool cfg_set(const relay_cfg_t *in);    /* validate (web_util), save, swap in; false = rejected */
  void cfg_reset(void);                   /* erase settings keys only; caller reboots */
  void rec_hello(int rid, uint16_t batt_mv, float rssi, float snr);
  void rec_cmd(int rid, uint8_t gate, uint8_t cmd);
  void rec_result(int rid, uint8_t result);   /* also persists the record to NVS */
  void rec_get(int rid, remote_rec_t *out);
  ```
- `secrets.example.h`: add `#define RELAY_PAGE_PASS "change-me-123"` (≥ 8 chars); revoke comment → "use the relay page (or `config reset` + reflash)".

- [ ] **Step 1: Implement** `relay_config.c`: NVS keys (`ssid`, `pass`, `gip0/1`, `gkey0/1`, `rkey0/1` blob, `ren0/1` u8, `txdbm` i8, `rec0/1` blob); a FreeRTOS mutex; `cfg_set` re-validates every field with `web_util` and refuses the whole set if any field fails; `last_time` from `time()` only when the year ≥ 2025.
- [ ] **Step 2: Wire into `relay_main.c`:** `key_for(rid)` returns NULL when the remote is disabled; gate HTTP uses `cfg_get` IP/key per request; `wifi_start` uses stored SSID/password; after `radio_init`, `radio_set_power(cfg.tx_dbm)`. Record: valid HELLO → `rec_hello(rid, m.batt_mv, radio_rssi(), radio_snr())`; fresh CMD → `rec_cmd`; every reply sent with stage FINAL, or ACK with a result other than MOVING → `rec_result`. Console: `config reset` → `cfg_reset()` then `esp_restart()`.
- [ ] **Step 3: Build** relay — Expected: exit 0, no warnings.
- [ ] **Step 4: Commit** `Keep relay settings and remote records in NVS`.

### Task 4: Fallback hotspot and clock

**Files:**
- Modify: `lora/main/relay_main.c`

**Interfaces:**
- Consumes: `cfg_get` (Wi-Fi + `RELAY_PAGE_PASS`).
- Produces: `bool relay_wifi_connected(void);` and `bool relay_ap_active(void);` (for the page header).

- [ ] **Step 1: Implement:** create both default netifs (STA + AP). One-shot `esp_timer` 60 s after start and after each disconnect: if still no IP → `esp_wifi_set_mode(WIFI_MODE_APSTA)` with AP `LoRa-Relay`, WPA2-PSK, password `RELAY_PAGE_PASS`, channel = current STA channel or 1, max 2 clients. While AP is up, reconnect STA every 30 s (periodic timer) instead of on every disconnect event. On `IP_EVENT_STA_GOT_IP` → back to `WIFI_MODE_STA`. SNTP: `esp_netif_sntp_init` with `pool.ntp.org` after first IP; `setenv("TZ","IST-5:30",1); tzset();`.
- [ ] **Step 2: Build** relay — Expected: exit 0, no warnings.
- [ ] **Step 3: Bench check (needs relay hardware):** wrong SSID set → after ~60 s phone sees `LoRa-Relay`, page loads at `http://192.168.4.1/`; fix SSID, reboot → joins house Wi-Fi, AP gone; log shows SNTP time.
- [ ] **Step 4: Commit** `Relay: fallback hotspot and SNTP clock`.

### Task 5: The page

**Files:**
- Create: `lora/main/relay_web.h`, `lora/main/relay_web.c`
- Modify: `lora/main/relay_main.c` (call `web_start()` after Wi-Fi start), `lora/main/CMakeLists.txt` (`esp_http_server`), `docs/LORA_REMOTE.md`

**Interfaces:**
- Consumes: `web_util.h`, `relay_config.h`, `relay_wifi_connected()`, `relay_ap_active()`, `rm_batt_classify`, a gate-test helper exported from `relay_main.c`: `bool relay_gate_test(int gate, char *body, size_t cap);` (GET `/status`, true on HTTP 200).
- Produces: `void web_start(void);`
- URLs (all behind Basic auth; every POST checks field `t` == per-boot token, else 403; all POSTs except "new key" answer `303` to `/`):
  - `GET /` page (layout per spec sketch; header shows Wi-Fi/AP state and current time).
  - `POST /remote` fields `r` (1|2), `a` (`enable|disable|newkey|setkey`), `k` (for setkey). `newkey` replies `200` with a page showing `wu_key_c_array` once + "reflash remote r with this key" + link back.
  - `POST /gate` fields `g` (0|1), `ip`, `key` (empty `key` = keep current).
  - `POST /gatetest` field `g` → runs `relay_gate_test`, stores the line (escaped) to show on `/` once.
  - `POST /wifi` `ssid`, `pass` (empty = keep); `POST /radio` `dbm`; `POST /reboot`; `POST /reset` (confirm checkbox `c=1`) → `cfg_reset()` + reboot.
  - Invalid input → page redisplayed with a red message naming the field; nothing saved.

- [ ] **Step 1: Implement** `relay_web.c`. `max_uri_handlers` ≥ 9; 401 sets `WWW-Authenticate: Basic realm="LoRa Relay"`; responses `Cache-Control: no-store`.
- [ ] **Step 2: Build** relay — Expected: exit 0, no warnings, app partition still has free space.
- [ ] **Step 3: Bench check (needs relay hardware):** browser without password → login prompt; wrong password → 401; page shows both remotes ("never" before any press); press remote 1 → reload shows time, battery, RSSI/SNR, gate/command/result; New key → shown once, reload never shows it, remote 1 now gets red-long until reflashed; Disable remote 2 → its presses get red-long; Enable → works again without reboot; Gate test with mock and real gate; Reset to defaults → values back to `secrets.h`; a POST copied without the token → 403.
- [ ] **Step 4: Docs:** relay page section in `docs/LORA_REMOTE.md` (URL, password, hotspot fallback, what each control does, that settings on the page win over `secrets.h`, revoke = Disable or New key).
- [ ] **Step 5: Commit** `Relay config page: remotes, keys, gates, Wi-Fi, radio`.

### Task 6: Remote settings over the air

**Files:**
- Modify: `lora/main/remote_logic.h/.c`, `lora/test_host/test_remote_logic.c`, `lora/main/remote_main.c`, `lora/main/relay_config.h/.c`, `lora/main/relay_main.c`, `lora/main/relay_web.c`, `docs/LORA_REMOTE.md`

**Interfaces:**
- Produces (`remote_logic.h`):
  ```c
  typedef struct { uint8_t ver; int8_t tx_dbm; uint16_t dclick_ms; } rm_settings_t;
  #define RM_SETTINGS_DEFAULT { 0, 20, 400 }               /* LORA_POWER_DBM, DOUBLE_CLICK_MS */
  bool rm_settings_valid(const rm_settings_t *s);           /* ver 1..255, tx 2..22, dclick 200..1000 */
  ```
- Produces (`relay_config.h`): `relay_cfg_t` gains `rm_settings_t rset[2];` (NVS `rset0/1` blob, default `{0, 20, 400}`); `remote_rec_t` gains `uint8_t sver;` (reported by the last HELLO); `void rec_hello(int rid, uint16_t batt_mv, uint8_t sver, float rssi, float snr);` (signature change from Task 3).
- Remote NVS: namespace `remote`, blob `set` = `rm_settings_t`.

- [ ] **Step 1: Failing tests** in `test_remote_logic.c`:
  - `test_settings_valid`: `{1,20,400}` valid, `{255,2,200}` valid, `{255,22,1000}` valid.
  - `test_settings_out_of_range_ignored`: `{0,20,400}` (ver 0), `{1,1,400}`, `{1,23,400}`, `{1,-3,400}`, `{1,20,199}`, `{1,20,1001}` all invalid.
- [ ] **Step 2: Run** `sh lora/test_host/run.sh` — Expected: FAIL (no `rm_settings_t`).
- [ ] **Step 3: Implement** `rm_settings_valid`.
- [ ] **Step 4: Run** — Expected: all OK.
- [ ] **Step 5: Remote:** at wake load `set` from NVS (default if missing or invalid); double-click sampling uses `dclick_ms` (sample buffer sized for 1000 ms); after `radio_init`, `radio_set_power(tx_dbm)`; HELLO `sver = set.ver`; on the accepted ACK or FINAL reply, if `sver != 0 && sver != set.ver` and `rm_settings_valid` → save to NVS (used from the next press).
- [ ] **Step 6: Relay:** on HELLO record `sver`; when building any REPLY for a remote whose last reported `sver` differs from `cfg.rset[rid-1].ver` and that version is non-zero → fill the block from `cfg.rset[rid-1]`, else `sver = 0`.
- [ ] **Step 7: Page:** per remote, fields TX power and double-click ms with Save (`POST /rset` fields `r`, `dbm`, `dc`; validated with `wu_valid_power` and 200..1000; on save `ver` = previous + 1, wrapping 255 → 1) and status text: "not set" (ver 0), "pending" (reported differs from wanted), "applied".
- [ ] **Step 8: Build** relay, remote1, remote2 — Expected: exit 0, no warnings.
- [ ] **Step 9: Bench check (needs hardware):** set remote 1 TX power 10 dBm → page "pending"; press remote 1 twice → "applied"; relay log RSSI from remote 1 drops by roughly 10 dB vs before; set double-click 700 ms → a slower double-click now gives partial open.
- [ ] **Step 10: Docs + commit** `Deliver per-remote settings in replies`.
