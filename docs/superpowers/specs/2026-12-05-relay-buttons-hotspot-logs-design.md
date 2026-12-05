# Relay buttons, on-demand hotspot, Wi-Fi scan and log page — design

Approved by the owner in conversation on 2026-12-05 ("yes 10 minutes is fine, go ahead").

## Why

The relay lives in the same printed case as the remotes (OPEN, CLOSE, front/back slide
switch, RGB LED), always on USB power. The owner wants it to work as a gate control by
itself, to fix its Wi-Fi from a phone without a cable, and to see what it has been doing
the way the gate nodes' diagnostic page shows a log.

## Goals

1. **Relay buttons** work like a remote's: OPEN, double-click OPEN = partial, CLOSE; the
   other button while the gate moves stops it; the slide switch picks the gate. The LED
   shows the same result colours as a remote (green ×1 moving, green ×2 open, blue ×2
   closed, cyan ×2 stopped/partial, amber busy/failed, red ×4 gate unreachable).
   No battery reading, no sleep.
2. Presses go through the same per-gate queue as LoRa presses (one job per gate), so a
   remote and the relay never fight.
3. **Both buttons held 3 s** toggle the existing **LoRa-Relay** hotspot (password
   `RELAY_PAGE_PASS`, page at http://192.168.4.1/) for **10 minutes**. LED steady cyan while
   it is up. Holding both buttons never moves a gate. The automatic hotspot (no house Wi-Fi
   for 60 s) is unchanged; getting Wi-Fi back does not cut a manual hotspot short.
4. **Wi-Fi from a list**: a Scan page lists the networks the relay sees (strongest first,
   RSSI), each with a password box and Save, posting to the existing Wi-Fi form. Applies
   after Reboot, as now.
5. **Log page** `/log` like the gate nodes': the last ~6 KB of the ESP log in RAM, oldest
   first, escaped, Refresh and opt-in auto-refresh. Keys and pairing codes are never logged.
6. **Relay buttons row** in the remotes table: last local press (time, gate, command,
   result).
7. The page stays served on the house network (already true).

## Non-goals

Battery on the relay; sleep; a setup/flash mode; showing the log on the main page; a
per-remote log; changing the hotspot password from the page.

## Decisions

- **Local id 0.** The console `req` already runs gate jobs as remote id 0. Buttons use the
  same id: a reply to id 0 is logged, recorded, and shown on the relay LED. Its record is a
  17th slot (NVS key `rec16`), never one of the 16 remote slots.
- **Button handling** reuses the remote's tested helpers (`rm_count_presses`,
  `rm_both_pressed`, `rm_both_window_ms`) in a polling task: act on a press edge, sample
  the window, send once, then wait for release (a stuck button sends once).
  Double-click window: 400 ms (remote default).
- **Unwired relay** (bare board): pins use internal pull-ups and read "not pressed".
- **Hotspot** reuses `ap_on()`/`ap_off()` in relay_main.c with a manual flag and a 10 min
  one-shot timer; a second 3 s hold turns it off early.
- **Log ring buffer** is pure C (`wu_ring_*` in web_util.c) so it is host-tested; the
  ESP side tees `esp_log_set_vprintf` into it, as firmware/main/app_diag.c does.
- **Scan** is a blocking `esp_wifi_scan_start`; if it fails (STA busy connecting) the page
  says so and offers Scan again.

## Left to the builder

Exact page wording and layout; task stack sizes (check high-water marks on the bench).
