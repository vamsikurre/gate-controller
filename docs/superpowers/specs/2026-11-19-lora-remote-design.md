# LoRa Gate Remote — Design

Date: 2026-11-19

## Intent

A handheld remote that opens and closes the two gates (front, back) without a phone,
without RainMaker and without internet. LoRa gives range well beyond Wi-Fi so it works
from the car or the road. The remote's LED must make it obvious, without looking at the
gate, whether the command got through and where the gate ended up.

## Goals

- Two remotes, one relay node near the gates.
- Remote controls: OPEN button, CLOSE button, slide switch to pick Front / Back gate,
  one RGB status LED.
- Single OPEN = open; double-click OPEN = partial open; CLOSE = close.
- Pressing the opposite button while the gate is moving stops it
  (CLOSE while opening → stop, OPEN while closing → stop).
- LED reports both comms result and final gate state (table below).
- Low-battery warning.
- Battery life of months on a 400 mAh LiPo.
- Commands cannot be replayed by someone recording the radio.

## Non-goals

- No changes to how the gates move or to RainMaker. The gates keep working exactly as now.
- No dedicated STOP button (stop is the "opposite button while moving" rule).
- No display, no pairing UI, no OTA for the remotes (USB flashing is fine for 2 devices).
- No mesh / Meshtastic. Point-to-point only.

## Anti-goals (failure even if it "works")

- A recorded packet that opens the gate when replayed.
- An LED pattern that looks like success when the gate never moved.
- A retry that makes the gate move twice.
- A remote that drains its battery in weeks.

## Hardware (decided)

| Node | Hardware |
|---|---|
| Remote ×2 | Seeed XIAO ESP32S3 + Wio-SX1262 kit, 400 mAh LiPo (with protection), 2× tactile buttons, SPDT slide switch, 6-pin RGB LED SMD5050 (Everlight 61-238/RSGCBKC-B02/ET) + 3 resistors, 2× 220 kΩ battery divider, SMA–IPEX pigtail + 865–868 MHz rubber-duck antenna, case remixed from Thingiverse thing:7192889 |
| Relay ×1 | Same XIAO ESP32S3 + Wio-SX1262 kit, powered by HLK-10M05 (5 V) in the junction box near the gates (fused + MOV on mains side), SMA pigtail + rubber-duck antenna, optional WS2812B status LED |
| Gates ×2 | Existing ESP32 gate controllers at 192.168.2.12 (back) and 192.168.2.13 (front), unchanged hardware |

All three LoRa nodes are identical hardware → one pin map.

Band: 865–867 MHz (India licence-free).

## Approaches considered

1. **Relay calls the gates' existing HTTP `/go` over house Wi-Fi** — *chosen*. The gate
   firmware already authenticates `/go` with a per-gate link key and accepts
   `open|close|stop|partial`. Only gate change needed: a small `/status` endpoint.
2. LoRa module wired into each gate board — rejected: rewiring two installed gates and
   two more radios for no range benefit (the relay already sits near the gates).
3. Relay → gates over ESP-NOW — rejected: needs new gate firmware for the transport,
   channel-locking with the STA Wi-Fi, and buys nothing over HTTP on the LAN.
4. Plain ESP32 devkit + standalone Wio-SX1262 for the relay — rejected: cost was within
   ₹54 of a third kit, plus 10 hand-wired SPI/control jumpers in an outdoor box.

## System flow

```
Remote --LoRa--> Relay --HTTP (LAN)--> Gate
Remote <--LoRa-- Relay <--HTTP poll---- Gate /status
```

1. Remote wakes from deep sleep on a button press and immediately sends a signed
   **hello** (asks for a nonce). This overlaps the double-click wait, so the extra round
   trip costs little.
2. Relay answers with a fresh random **nonce** (MAC'd), valid ~3 s, single use.
3. OPEN: wait ~400 ms for a second press (double-click → `partial`). CLOSE: no wait.
   Read the slide switch (front/back), build the command signed over the nonce, transmit.
4. Relay verifies MAC + nonce (unused, unexpired, issued to this remote), reads the gate's
   `/status`, decides the action:
   - opposite direction while moving → `stop`
   - same direction while already moving → no command, just report
   - otherwise → the requested command via `/go`
5. Relay replies immediately: *accepted*, *busy/rejected*, or *gate unreachable*.
6. Relay polls `/status` ~1 s until the gate reaches a final state or the gate reports
   timeout/obstruction, then sends the final result.
7. Remote listens until the final result (≤ ~40 s, covers partial-open's close-first
   sequence) or gives up, shows the LED pattern, adds the low-battery blink if needed,
   goes back to deep sleep.

If the remote gets no reply it re-sends the **same** packet up to 2 times (hello or
command). A command carrying an already-used nonce is a duplicate: the relay does not run
it again, it re-sends its last reply for that nonce. If the nonce has expired the remote
starts over with a new hello (once), then gives up with red.

## LED patterns

| Event | LED |
|---|---|
| Relay reached the gate, gate moving | green ×1 |
| Fully open | green ×2 |
| Fully closed | blue ×2 |
| Stopped (opposite button) / partial open finished | cyan ×2 |
| Gate busy, command rejected | amber ×1 |
| Gate did not reach end (timeout / obstruction) | amber ×3 |
| No reply from relay (out of range) | red, one long 2 s |
| Relay in range but cannot reach gate | red ×4 fast |
| Low battery (appended after any of the above) | purple ×1 |

The user does not care about the exact patterns, only that gate state and comms state
are unambiguous. Red is reserved for comms failure; amber for gate trouble.

## Security

- **One key per remote** (≥ 16 bytes each), relay holds a `remote_id → key` table. A lost
  remote is revoked by removing its entry on the relay; the other remote is untouched.
  Keys kept out of git (gitignored header or NVS provisioning — builder's call).
- **Challenge–response (decided: must resist jam-and-record / "RollJam").** A command is
  only valid against a nonce the relay issued seconds earlier and has not yet consumed.
  A recorded command is useless later because its nonce is gone; a counter alone would
  not stop a jammed-then-replayed packet.
  - hello: `remote_id, MAC`
  - nonce reply: `nonce (≥ 8 random bytes from esp_fill_random), MAC`
  - command: `remote_id, gate, cmd, nonce, MAC`
  - MAC = HMAC-SHA256 with that remote's key, truncated (≥ 8 bytes); mbedtls ships with
    ESP-IDF. Messages carry a type byte so one kind can't be passed off as another.
  - Relay keeps one outstanding nonce per remote in RAM; issuing a new one voids the old.
    Nothing to persist, so no NVS counter.
- Relay replies (ack, progress, final) are MAC'd and bound to the nonce, so the LED
  cannot be spoofed by a stale or forged reply.
- Gate link keys (`/go` and `/status`) live on the relay only, never on the remotes.

## Gate firmware change

Add `GET /status?k=<link key>` in `firmware/main/app_diag.c`, same key check and
prefetch guard as `go_get`. Returns a short machine-readable body with: position
(`open|closed|partial|unknown`), movement (`opening|closing|none`), and whether the last
move timed out or hit an obstruction, and whether the gate is busy (state ≠ IDLE).
Position, movement and state already exist (`gate_get_position()`, `gate_get_movement()`,
`gate_get_state()`). Movement timeout is `GATE_MOVE_TIMEOUT_MS` (25 s, `app_priv.h`).

*Builder-check finding (decided):* the end-of-move result does **not** exist in a usable
form today. `s_timed_out` is never set true (a timeout sets `s_stopped`, same as a
STOP), and `s_obstructed` clears as soon as the signal drops, so a 1 s poll can miss it.
`app_gate.c` gets a small latched "last move result" (`reached | stopped | timeout |
obstructed`) plus a getter, reset when a new move starts. It does not change how the gate
moves. `/status` reports it.

**Externally started moves (decided: must handle).** The gates are also moved by the
original gate remote and the hand switch, which the firmware never sees as commands
(RainMaker does go through `gate_command()`, so it is already tracked). The position
monitor (`position_monitor_task` in `app_gate.c`) already sees limit-switch changes.
Add: when no movement is being tracked and the latched position goes
`OPEN → PARTIAL`, start tracking `CLOSING`; `CLOSED → PARTIAL`, start tracking `OPENING`,
with the usual timeout. Then "opposite button stops it" and the final-state LED work for
moves started by anything.

Side effect: RainMaker will also show Opening/Closing for externally started moves.
Accepted (more accurate than today).

Known limit: limit switches only see the ends. If an external remote stops the gate
mid-way and restarts it, the firmware cannot tell it is moving again; it reports
`partial` and the move ends as `timeout`. The relay then sends the requested command
as-is rather than `stop`.

Note: `/go` answers `303` with body `ok` or `rejected`; the relay must not follow the
redirect and must read the body to tell accepted from rejected.

## Remote power

- Deep sleep between presses; wake on OPEN/CLOSE via ext1 (buttons to GND).
- Buttons, slide switch and battery divider on D0–D3 (GPIO1–4: RTC-capable and ADC1).
  LED on D4, D5, D6 (GPIO5, 6, 43). *Correction (planning):* D8–D10 (GPIO7–9) are the
  SX1262's SPI bus on the kit, so they are not free. Builder verifies the kit pin map
  (SPI 7/8/9, NSS 41, RST 42, BUSY 40, DIO1 39, RF switch RXEN 38 + DIO2, TCXO 1.8 V)
  against Seeed's schematic before soldering.
- Slide switch read only while awake (enable pull-up, read, disable) so it draws nothing
  in sleep.
- Battery divider 220 k/220 k from BAT+ costs ~10 µA permanent; accepted. Low-battery
  threshold ~3.5 V under no load (tunable constant).
- SX1262 in sleep between presses.
- Over-discharge guard in firmware (backup to the battery's own protection board):
  below ~3.3 V the remote does not transmit; a press only blinks purple ×3 and it goes
  straight back to sleep. Charging over USB-C clears it.
- Re-flashing: a deep-sleeping S3 drops off USB. Holding OPEN+CLOSE together for ~3 s
  keeps the remote awake (USB serial up) for ~60 s so `idf.py flash` can connect.
  Fallback: BOOT via the lid's pin hole (if it lines up) or open the case.
- No pin headers on the remote's XIAO: wires are soldered to the pads (the case floor's
  header slits are closed).
- While waiting for the relay's final result (up to ~40 s) the ESP32 light-sleeps and
  wakes on the SX1262 DIO1 interrupt rather than busy-waiting. Sized for ~10 presses/day
  giving several months on 400 mAh (my call; no usage figure given).

## Software

- Firmware in ESP-IDF (matches the gate project), one new project in `remote/` with a
  build-time role: `REMOTE` or `RELAY`.
- SX1262 driver: builder's choice (RadioLib with an ESP-IDF HAL, or a small IDF SX126x
  component). Must support sleep and DIO1 interrupt.
- Relay config (Wi-Fi creds, gate IPs, gate link keys, shared secret) outside git.
- Remote ID per remote set at build time or in NVS.

## Left to the builder

- LoRa modem settings (start SF9 / BW125 kHz / ~866 MHz; tune for range vs airtime),
  TX power within the legal limit.
- Exact packet byte layout, MAC truncation length (≥ 8 bytes), nonce lifetime (~3 s).
- Retry timing, double-click window (start 400 ms), listen timeout (start 40 s).
- `/status` body format (plain text or tiny JSON).
- LED resistor values (start red 150 Ω, green/blue 47 Ω; tune by eye).
- Relay's own WS2812B status LED behaviour, if fitted.

## Open hardware item

Case: `hardware/case2/` (Thingiverse thing:7192889). Measured from the STLs: outside
45 × 23 × ~20 mm, inside ~41 × 20.6 × ~17 mm, 1 mm walls. Seeed's case for this kit:
the XIAO lies on the floor, the battery on top of the board stack (measured 9.33 mm).
Our 702030 (30.5 × 19.5 × 6.89 measured) is wider than the lid lip's 18.84 mm gap, so
the lip is cut back from below over the battery. No room for buttons,
switch, LED and wiring: stretch the case ~15 mm in its straight middle section
(→ ~60 mm long); OPEN, CLOSE and LED window on the top face over the new section, slide
switch on the side wall. Hole sizes set from the actual parts once they arrive.
