# LoRa Relay Config Page — Design

Date: 2026-11-20. Builds on `2026-11-19-lora-remote-design.md` (branch `lora-remote`).

## Intent

Manage the LoRa system from a phone without reflashing: see each remote's
health (battery, signal, last use), change or revoke remote keys, set the gates'
IP addresses and link keys, Wi-Fi and radio settings. One place, on the relay,
behind a fixed password.

The gates' own diagnostic pages stay as they are: they remain the fallback for
opening a gate over its hotspot when the house network is down. The relay keeps
using each gate's `/go` and `/status` on the house network.

## Goals

- Relay serves a web page on the house network, password protected.
- Remotes table: per remote — last used (wall-clock time, gate, command, result),
  battery voltage with a LOW flag, signal (RSSI and SNR of its last packet),
  enabled/disabled.
- Remote keys: generate a new random key (shown once so it can be copied into
  `secrets.h` for reflashing that remote) or paste one; disable/enable a remote.
- Gates: IP and link key per gate, and a "test" button that calls `/status` and
  shows the answer.
- Settings: Wi-Fi SSID/password, LoRa TX power. Reboot button.
- Per-remote settings (TX power, double-click window) delivered to the remote in
  the reply to its next press.
- Settings survive reboots; first boot takes them from `secrets.h`.
- If the relay cannot join Wi-Fi, it opens its own hotspot so the page is still
  reachable to fix the Wi-Fi.

## Non-goals

- Pinging a remote on demand (remotes sleep with the radio off; the page shows
  what the last press reported, and remote settings apply after its next press).
- Changing a remote's key, frequency or spreading factor over the air.
- Changing the page password from the page (static, `secrets.h`).
- HTTPS, user accounts, OTA updates for the relay.
- Any change to the gates' diagnostic pages.

## Anti-goals

- The page or any settings action works without the password.
- A key is ever displayed again after the moment it was generated.
- A wrong Wi-Fi setting leaves the relay unreachable with no way back short of USB.
- A malicious web page in the user's browser can change settings (CSRF).

## Constraints

- Hardware and firmware from the LoRa remote design (XIAO ESP32S3 relay, ESP-IDF
  5.4.4, `lora/` project). App partition has ~37 % free on the relay build.
- Remote keys must match the key compiled into each remote: changing a key on the
  page disconnects that remote until it is reflashed with the new key (intended
  for revoking a lost remote).
- Remotes are asleep except for about a second per press.

## Approaches

- **A. Page served by the relay itself (chosen).** Settings in the relay's NVS,
  defaults from `secrets.h`; same pattern as the gates' existing diagnostic page.
- B. Show remote status on the gates' diagnostic pages, relay pushing data to them
  — rejected: splits settings across devices and the relay's own settings still
  need a page.
- C. USB console only — rejected: needs a laptop at the junction box; not a page.

## Decided (user)

- Approach A.
- Page shows battery level, signal strength and last time used for each remote.
- Static password.
- Gate diagnostic pages unchanged; they are the hotspot fallback.

## Design (my calls unless marked above)

### Protocol change: battery in HELLO

HELLO gains the battery voltage (2 bytes, little endian) and, see below, the
remote's settings version — final layout 21 B, all inside the MAC. The remote sends the voltage it measured at wake (0 if no
divider). `LR_MAX_PKT` stays 26. Remotes and relay must be flashed together
(old/new HELLO lengths don't decode against each other — acceptable, nothing is
deployed yet).

### Remote settings over the air (user-approved addition)

Remotes sleep, so settings ride on the replies to a remote's own press.

- Settings per remote: **TX power** (2–22 dBm, default `LORA_POWER_DBM`) and
  **double-click window** (200–1000 ms, default 400). Nothing else: frequency/SF
  mismatches would cut the link with no way back but USB, and keys over the air
  risk a half-delivered key locking the remote out.
- The relay keeps the wanted settings per remote with a version (1–255, 0 = never
  set) in NVS; saving on the page bumps the version.
- HELLO also carries the remote's current settings version:
  `[type][rid][chal8][batt_mv u16 LE][sver u8][mac8]` = 21 B.
- REPLY always carries a settings block:
  `[type][rid][stage][result][nonce8][sver u8][tx_dbm i8][dclick_ms u16 LE][mac8]` = 24 B.
  `sver = 0` means "no change". The relay fills it with the wanted settings when the
  remote's HELLO reported a different version, else 0.
- The remote accepts settings only from a reply that passed the MAC and nonce
  checks, only if every value is in range (else ignores the block), stores them in
  its NVS, and uses them from its next press (TX power after `radio_init`,
  double-click window when counting presses at wake).
- Page per remote: TX power and double-click fields, Save, and status
  **pending** (remote's last reported version differs) / **applied ✓**. A lost
  reply just means it is sent again on the next press.

### What the relay records per remote

On each valid HELLO: time, battery mV, RSSI, SNR. On each fresh CMD: gate and
command. On each FINAL (or terminal ACK) sent to it: result. Kept in RAM and
written to NVS (namespace `relay`) on each press so "last used" survives a relay
reboot. Wall-clock time from SNTP (`pool.ntp.org`, timezone IST); before time is
synced, store uptime and show "x min ago (since boot)".

Battery LOW on the page uses the remote's own thresholds (< 3.5 V low, < 3.3 V
cutoff, < 1.0 V "no reading").

### Settings storage

NVS namespace `relay`: Wi-Fi SSID/password, gate IP ×2, gate link key ×2, remote
key ×2 (16-byte blobs), remote enabled ×2, TX power (dBm, 2–22). Any key missing
on boot is filled from `secrets.h`. Gate and remote changes apply immediately
(the radio and gate tasks read the current values); Wi-Fi and TX power apply on
reboot (the page says so and offers the reboot).

A disabled remote is treated exactly like an unknown one: its packets are dropped.

**Stored settings win over `secrets.h` after first boot** (my call). Editing
`secrets.h` and reflashing the relay does not change a configured relay. To go
back to `secrets.h`: a "Reset to defaults" button on the page (confirm, then
reboot) and a USB console command `config reset` next to the existing `req`
command. The revoke instructions in `secrets.example.h` and `docs/LORA_REMOTE.md`
change to "use the page" (or reset + reflash).

Remote records (last used, battery, signal) are not settings: reset keeps them.
Remote keys and enable flags are also kept by reset (security review): a remote
revoked on the page must not come back because its old key is still in `secrets.h`.

### Access

- HTTP Basic auth on every URL; any user name, password = `RELAY_PAGE_PASS` from
  `secrets.h` (static). Wrong/missing → 401 with the browser login prompt.
- Every POST carries a per-boot random token embedded in the page's forms;
  mismatch → 403 (CSRF). POST-redirect-GET so reloads don't repeat actions.
- Keys are never rendered. "New key" shows the generated key once, as the direct
  reply to its POST (not a redirect, so it can never be shown again), in the
  `secrets.h` array format, with a warning that the remote must be reflashed with it.
- TX power on the page is the relay's only; remotes keep `LORA_POWER_DBM`.
- A remote below cutoff never transmits, so its last battery shown is the last
  reading above cutoff.
- Inputs validated: IP as dotted quad (optional `:port` for the mock gate), gate
  link key 32 hex chars, pasted remote key 32 hex chars, SSID 1–32, password 8–63
  or empty, TX power 2–22. All echoed values HTML-escaped.

### Fallback hotspot

If the relay has no IP 60 s after boot, or loses Wi-Fi for 60 s, it switches to
AP+STA with SSID `LoRa-Relay`, WPA2 password = `RELAY_PAGE_PASS` (must be ≥ 8
chars), page at `http://192.168.4.1/`. It keeps trying the house Wi-Fi; the AP
turns off once connected again. LoRa keeps working throughout (only gate HTTP
needs the house network).

### Page

One page, plain HTML (no external assets), works on a phone:

```
 LoRa Relay                                   [Reboot]
 Remotes   last used                         battery        signal
  #1 ✓  Today 08:41  front OPEN → open        3.92 V         -97 dBm / 6 dB   [Disable] [New key] [Set key]
  #2 ✓  Yesterday 19:10 back CLOSE → closed   3.41 V LOW     -110 dBm / -3 dB
 Gates   front  [192.168.2.13]  key [••••  change]  [Test] → ok: pos=closed move=none
         back   [192.168.2.12]  ...
 Wi-Fi   SSID [....] password [....]   (applies after reboot)
 Radio   TX power [20] dBm            (applies after reboot)
```

### Code shape (builder may adjust)

- New pure, host-tested module for: HELLO battery field (in `proto.c`), input
  validation (IP, hex keys, SSID/password, power), Basic-auth header check, HTML
  escaping, "time ago" formatting.
- `relay_config.c`: NVS load/save with `secrets.h` defaults; accessors used by the
  radio and gate tasks (guarded by a mutex).
- `relay_web.c`: esp_http_server handlers.
- `relay_main.c`: records remote info; Wi-Fi fallback AP; SNTP.
- `remote_main.c`: puts `batt_mv()` in HELLO.

## Left to the builder

- Exact HTML/CSS, form field names, URL paths.
- NVS key names.
- How the mutex/snapshot of config is shared between tasks.
- Whether SNTP server is configurable (not required).
