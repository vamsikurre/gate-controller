# Multi-remote pairing: one remote firmware, remotes added from the relay page

Date: 2026-12-05. Status: design, awaiting approval.

## Intent

The gate remotes are for family members: about 5–6 remotes now, more over time.
Today each remote's id and key are compiled in (`sdkconfig.remote1/2`,
`REMOTE_KEYS` in `secrets.h`), so every new remote needs its own build and a relay
reflash, and the relay stops at 2. The owner wants:

- **one remote firmware** for every remote, nothing per-remote at build time;
- the **relay page as the place remotes are managed**: a named list, add, rename,
  disable, remove, and the relay holds each remote's key;
- a remote gets its key over **Wi-Fi**: hold both buttons, the remote opens a hotspot
  and a page, paste in what the relay gave you. The window is **120 s** (was 60 s).

Success: adding a family member's remote takes about a minute with a phone, no laptop,
no reflashing of either board; a lost remote is cut off from the relay page.

## Goals

- Relay keeps up to **16** remotes (owner expects 5–6), each with a **name**, key,
  enabled flag, settings and last-use record.
- Relay page: list (name, last used, battery, signal, firmware), **Add remote** (name →
  next free number + fresh key → pairing code shown once), **Rename**, **Disable/Enable**,
  **Remove**, plus the existing per-remote **New key** and the per-remote settings.
- Remote: id and key live in the remote's NVS, entered through a setup page.
- Both-buttons hold (3 s): cyan, awake **120 s**, USB flashing still works, and a
  **setup hotspot** with the pairing page runs in the same window.
- A both-buttons attempt must not send a gate command (today one button landing first,
  or letting go before 3 s, sends OPEN; it moved the mock gate repeatedly on the bench).

## Non-goals

- Pairing over LoRa / key exchange over the air (option 2, rejected: new protocol,
  harder to secure, ~3x the work).
- The remote making its own key (option 3, rejected: the relay should hand out numbers).
- Changing the radio protocol, packet formats, HMAC or nonce scheme.
- More than 16 remotes; per-person permissions (e.g. back gate only).

## Anti-goals

- The remote's page must **never show** the stored key (overwrite only).
- A remote that is not set up must never transmit with a zero/placeholder key.
- Adding/removing a remote must not disturb the others (their keys and numbers stay).
- No security regression: keys stay 16 random bytes per remote; the pairing code is
  shown only once on the relay, like today's "New key".

## Constraints (from the code as it is)

- Packets carry `rid` (1 byte); the relay picks the key by `rid` (`key_for()`,
  `relay_main.c`), and keeps per-remote nonce slots and last-ACK buffers sized
  `NUM_REMOTES` (2). `rid 0` is the relay's console (`CONSOLE_RID`).
- Relay config (`relay_config.h/.c`): `rkey[2]`, `renabled[2]`, `rset[2]` and records
  `rec%d`, stored in NVS namespace `relay` as `rkey%d`, `ren%d`, `rset%d`, `rec%d`;
  first boot seeds keys from `REMOTE_KEYS`. `cfg_reset()` keeps remote keys/records.
- Relay page (`relay_web.c`, 484 lines): Basic-auth (`RELAY_PAGE_PASS`), per-boot CSRF
  token, `max_uri_handlers = 10` (9 used). Already has per-remote New key / Set key /
  enable and settings forms.
- The relay already runs a fallback hotspot (`LoRa-Relay`, APSTA, page at
  192.168.4.1) — the remote's hotspot can follow the same code shape.
- Remote (`remote_main.c`): `RID` = `CONFIG_LORA_REMOTE_ID`, `KEY` = `REMOTE_KEYS[RID-1]`;
  already uses NVS for relay-delivered settings. Flash mode: `FLASH_HOLD_MS` (3 s) then
  `led_set(LED_CYAN)` for `FLASH_AWAKE_MS` (60 s). `esp_wifi`, `esp_http_server` and
  `web_util.c` (`wu_form_get`, `wu_parse_key`, `wu_key_hex`) are already linked into the
  shared firmware for the relay.
- Battery: Wi-Fi only runs in setup mode; normal presses stay radio-only.

## Approaches considered

1. **Pairing code typed into the remote's hotspot page** — *chosen*. Relay makes the key
   and number; remote just stores them. Reuses existing key handling; no protocol change.
   Cost: one copy-paste of a ~35-character code on a phone.
2. Pairing over LoRa — rejected (see non-goals).
3. Remote generates key, pasted into relay — rejected (relay should assign numbers).

## Design

### Pairing code

`<rid>-<32 hex key>`, e.g. `3-9f1c…` (rid 1–16). Shown once by the relay after Add
remote or New key, with a copy button. The remote's page accepts it with surrounding
spaces trimmed and hex in either case; it rejects anything else with a message.

### Relay

- `NUM_REMOTES` → **16** (one constant used by config, page and radio task).
- Per remote add `name` (up to 24 chars, UTF-8 allowed, HTML-escaped on output) and an
  **in-use** flag. Slots not in use are invisible on the page and `key_for()` rejects them.
- NVS: keep existing `rkey%d`/`ren%d`/`rset%d`/`rec%d` keys (so slots 1–2 survive the
  upgrade); add `rnm%d` (name) and `ruse%d` (in use). Migration on first boot of the new
  firmware: a slot whose key is non-zero and not the all-zero placeholder is marked in use
  and named "Remote N"; other slots start unused.
- `REMOTE_KEYS` in `secrets.h` becomes optional seeding only (kept for slots 1–2 so an
  existing install keeps working); new remotes never need `secrets.h`.
- Page, Remotes card: one row per in-use slot — name, last used, battery, signal,
  firmware, enabled; actions Rename, Disable/Enable, New key, Remove (confirm), and the
  existing per-remote settings. Below: **Add remote** with a name field.
- Add remote: lowest free slot, fresh random key, saved, then a one-off page showing the
  pairing code and "hold both buttons on the new remote, join its hotspot, paste this".
  No free slot → message. Remove: clears key, name, settings and record; frees the number.
- New handlers fold into the existing `POST /remote` action field (`a=add|rename|remove|…`)
  so the URI count stays under the limit.

### Remote

- One build: `sdkconfig.remote` replaces `sdkconfig.remote1/2`; `CONFIG_LORA_REMOTE_ID`
  and the remote's use of `REMOTE_KEYS` go away.
- Id and key read from the remote's NVS at wake (namespace `remote`, keys `rid`, `key`).
- **Not set up** (no id/key stored): a press shows a distinct pattern (proposal: purple ×2
  long) and sends nothing; power-on shows the same instead of the green "ready".
- **Both-buttons hold**: when one button wakes the remote, wait ~300 ms before acting; if
  the other button is down by then, it is a both-buttons attempt and no command is ever
  sent. Held 3 s → cyan, stay awake **120 s**, start the setup hotspot.
- **Setup hotspot**: SSID `GateRemote-XXXX` (last 4 hex of the MAC), WPA2 password
  `REMOTE_SETUP_PASS` from `secrets.h` (8–63 chars, checked at build time), page at
  `http://192.168.4.1/`. Page shows: firmware version, whether it is set up, its number if
  set up (never the key), battery voltage, and one field "Pairing code" + Save.
  Save validates, writes NVS, shows "Saved as remote N — press a button to test", and the
  remote goes to sleep a few seconds later. Wi-Fi stops when the window ends or after save.
- USB flashing keeps working during the window (the cyan window is also flash mode).

### Details found in review (builder calls)

- **Removed stays removed:** `load()` falls back to `REMOTE_KEYS` when `rkey%d` is
  missing, so Remove writes explicit cleared values (zero key, empty name,
  `ruse%d` = 0) instead of erasing keys, and migration runs only when `ruse%d` is absent.
- **Simultaneous presses:** `RL_MAX_REQ` (relay_logic.h) is 2 and separate from
  `NUM_REMOTES`; raise it to 8 so several family members pressing within one gate move
  all get the final result.
- **Re-pairing resets remote settings:** Save on the remote's page clears its stored
  settings blob (`set`), so the slot's settings arrive fresh from the relay.
- **Both-buttons check folds into the double-click sampling** that already runs after an
  OPEN wake (`dclick_ms`, 400 ms default); after a CLOSE wake, sample ~300 ms.
- **Keep "Set key"** on the relay; its input and the New-key screen use the pairing-code
  format `N-<hex>`. The New-key screen and its confirm text drop the "edit
  `REMOTE_KEYS` and reflash" instructions.
- **Copy button** on the plain-HTTP relay page: select-the-text plus `execCommand`
  fallback (`navigator.clipboard` needs HTTPS).

### Docs

`docs/LORA_REMOTE.md` (build, pairing steps, revoking), `docs/TEST_REMOTE_BUILD.md`
(one build), `docs/DEV_SETUP.md` build commands, `secrets.example.h`.

## Testing

- Host tests (`lora/test_host`): pairing-code parser (valid, spaces, upper/lower case,
  bad rid 0/17, short/long/non-hex key); relay slot allocation (lowest free, full, remove
  frees, migration of old slots); name escaping.
- Bench (test board + relay + `mock_gate.py`): pair the test board from scratch, press
  OPEN/CLOSE; add a second slot, check the first still works; disable → red "no reply",
  enable → works; remove → number reused on next add; both-buttons hold never moves the
  gate (mock gate log shows no `/go`); 120 s window; flashing over USB in the window.

## Decided by the owner

Option 1 (pairing code over the remote's hotspot); 120 s window; names per remote;
remotes managed only from the relay page; roughly 5–6 remotes.

## Left to the builder (calls made in this doc, open to the owner)

16-remote cap; pairing code format; name length 24; not-set-up LED pattern; ~300 ms
both-buttons wait; hotspot name and `REMOTE_SETUP_PASS`; migration rule for slots 1–2;
folding new relay actions into `POST /remote`.
