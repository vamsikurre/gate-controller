# LoRa Gate Remote

Handheld remotes (up to 16, one per family member) talk LoRa (866 MHz) to one relay near the gates. The relay
drives the gates over the house Wi-Fi through each gate's `/go` and `/status`
(see `DIAGNOSTIC_AP.md`). Design: `docs/superpowers/specs/2026-11-19-lora-remote-design.md`.
Where LoRa does not reach (e.g. other floors), a remote can fall back to the building Wi-Fi:
[Wi-Fi fallback](#wi-fi-fallback-for-remotes).

All boards are **XIAO ESP32S3 + Wio-SX1262 kits**. Same firmware
(`lora/`), built in two roles: `relay` and `remote`. Every remote runs the same image;
which remote it is (number and key) is set by pairing it from the relay page.

---

## Remote wiring

Never power a board without the 860–930 MHz antenna plugged into the Wio-SX1262's U.FL
socket (the 2.4 GHz one goes on the XIAO's own U.FL: relay only, remotes use the board's own
Wi-Fi antenna, see [Wi-Fi fallback](#wi-fi-fallback-for-remotes)).

| XIAO pad | GPIO | Connect to |
|---|---|---|
| D0 | 1 | OPEN button → GND (diagonal legs of the 6×6 switch). OPEN is the button nearer the slide switch, marked ◄\|► on the lid |
| D1 | 2 | CLOSE button → GND (the other one, marked ►\|◄) |
| D2 | 3 | Slide switch middle pin; one outer pin → GND (GND side = **front** gate). The wall is marked **F** (lever towards the USB-C end) and **B**: with the lever at F, the middle pin must beep to GND; if not, move GND to the other outer pin |
| D3 | 4 | Battery divider midpoint: BAT+ → 220 kΩ → D3 → 220 kΩ → GND |
| D4 | 5 | LED red via 150 Ω (~8 mA) |
| D5 | 6 | LED green via 220 Ω (~2-3 mA: green is 2-4x brighter than blue) |
| D6 | 43 | LED blue via 47 Ω (~10 mA; flickers once at boot: harmless) |
| GND | — | LED cathodes: the 5050 RGB (Everlight 61-238/RSGCBKC-B02/ET) has 6 pads: anodes 4 = green, 5 = red, 6 = blue; cathodes 1/2/3 (cut corner = pad 3) all to GND. Drawing in [TEST_REMOTE_BUILD.md](TEST_REMOTE_BUILD.md#led-pinout-everlight-61-238rsgcbkc-b02et-the-5050). Confirm with a multimeter on diode test (or a 3 V coin cell): it lights when red probe = anode. Resistors above are for the 61-238: retune by eye if one colour dominates |
| BAT+ / BAT− | — | Protected 702030 LiPo, red to + (check twice: reversed kills the board) |

D7–D10 stay free: D8–D10 are the LoRa module's SPI bus. The kit XIAOs come with pin
headers pre-soldered and the case floor has no slots for them: pry the black spacer off and
clip the pins **flush** with flush cutters (file any burr): the XIAO lies flat on the
floor and the USB-C opening has only ~0.2 mm to spare. Don't desolder them (lifted
pads). Solder the wires to the castellated pads from the top side. The battery lies on
top of the board stack, its far end on the floor post. The Wio-SX1262 plugs onto the XIAO's top via the B2B
connector, held by its double-sided tape pad.

The Wio-SX1262 board also carries a small **user button** (K1, GPIO21 to GND, 10 kΩ pull-up)
and a green LED (GPIO48), both reached through the B2B connector, not the D pads. Our
firmware uses neither, so pressing K1 does nothing (GPIO21 is probably also the XIAO's own
user LED, so it may glow while pressed). The battery covers K1, and our lid has no hole for it.
It is free for a hidden button later, e.g. a recessed setup button.

```
 lid, antenna end up          side wall
 ┌───────────────┐
 │       ◦       │  LED window
 │  ( O )  ( C ) │  OPEN / CLOSE caps       B ▭ F  slide switch (back/front)
 │  ◄|►    ►|◄   │  engraved symbols
 │   board +     │
 │   battery     │
 └──USB-C────────┘
```

Antenna: SMA jack through the end-wall hole, inner nut in its slot inside with two flats
against the slot sides (so it can't turn), tighten the outer nut from outside.

LED: drop the 5050 face down into the square rim under the lid's LED window and glue it
(hot glue also fills the window and diffuses the light).

Slide switch: push the SS-12D00 into the printed pocket from inside, lever through the
slot, pins facing into the case (a dab of glue is optional). Lid: snaps on (two
bumps click into grooves in the side walls); lever it off with a fingernail at the
antenna end.

Case: `hardware/remote_case/` (`remote_bottom.stl`, `remote_lid.stl`, 2× `button_cap.stl`).
Re-generate after measuring parts: `python hardware/remote_case/make_case.py`, then
`python hardware/remote_case/check_fit.py`. The source lid's button hole and light hole sit
over the battery, so the lid has them filled and its diagonal lines run straight through.
`hardware/official_case/` and `hardware/case2/` are reference only: don't print or edit them.

## Keys and secrets

1. `cp lora/main/secrets.example.h lora/main/secrets.h` (gitignored).
2. Wi-Fi SSID/password (relay only).
3. Gate link keys: from each gate's status page (One-tap links, the `k=` value).
   Front = 192.168.2.13, back = 192.168.2.12.
4. `REMOTE_SETUP_PASS`: the Wi-Fi password of each remote's setup hotspot, 8-63
   characters, **not** the same as `RELAY_PAGE_PASS` (a stolen remote gives it away).
5. Build both roles from the same `secrets.h`. Remote keys are not in `secrets.h`:
   the relay makes them when you add a remote (see [Pairing a remote](#pairing-a-remote)).
   (`REMOTE_KEYS` only seeds remotes 1 and 2 on a relay's first boot, from older
   setups; leave it zero for a new one.)

Lost a remote: on the relay page press **Disable**, **New key** or **Remove** for it.
The other remotes keep working.

## Build and flash

From an ESP-IDF **v6.1.1** shell (see [DEV_SETUP.md](DEV_SETUP.md)), in `lora/`:

```
idf.py -B build_relay   -D SDKCONFIG=build_relay/sdkconfig   -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.relay"   build
idf.py -B build_remote  -D SDKCONFIG=build_remote/sdkconfig  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.remote"  build
idf.py -B build_remote -p COMx flash monitor
```

A remote sleeps almost all the time and then is not on USB. To flash it: hold
**OPEN + CLOSE for 3 s** — the LED goes cyan and it stays awake for 120 s (the same
window runs the setup hotspot, see below). Flashing keeps the remote's pairing.
Stuck firmware: open the case, hold BOOT while plugging in USB.

Range test before mounting: add `;sdkconfig.bench` to the defaults of a relay and a
remote build. The relay logs each packet with RSSI; the remote sends every 2 s and
blinks green on each echo. Walk to where you will use it.

## Relay

Same XIAO kit as the remotes in its own window case (below), **without a battery**,
powered all the time through USB-C from any decent 5 V phone charger (1 A or more).
No Hi-Link, fuse or varistor needed: the charger is the certified mains part.
Wire its buttons, slide switch and LED exactly like a remote (see [Remote wiring](#remote-wiring),
no battery or divider): the relay then works as a gate control by itself.
The XIAO's charge LED may flicker with no battery fitted: harmless.

**Relay case** (`hardware/relay_case/`): `relay_front.stl` + `relay_back.stl`, plus 2×
`hardware/remote_case/button_cap.stl`. Print in PETG or ASA (PLA sags in a sunny window):
front face down, back plate outer face down, no supports. To re-generate after measuring parts:
`python hardware/relay_case/make_relay_case.py`, then `python hardware/relay_case/check_fit.py`
(it must print `ALL FITS OK`). It reuses the remote case's part measurements, so a fix in
`make_case.py` reaches both.

Extra parts: a U.FL (IPEX-1) to RP-SMA female bulkhead pigtail, 10-15 cm; a 2.4 GHz RP-SMA
antenna; 4× M3 × 12 socket- or pan-head screws; VHB tape or 2 mushroom-head suction cups
(30-35 mm, head about 6 mm). Caliper the RP-SMA jack's hex before printing: the slot is
sized for the LoRa SMA jack's (8.0 mm across flats). Also check the USB-C plug position
against the board (`USB_Y` in the script comes from Seeed's drawing).

Assembly:
1. Board stack into the cradle on the back plate, USB-C down.
2. Pigtails up to the top. Seen from the room, LoRa (SMA) is the left jack and Wi-Fi
   (RP-SMA) the right one. Each jack's hex goes into its slot under the top wall.
3. Tactile switches onto the two pillars (OPEN is the upper one), the LED into its rim behind
   the window (a dab of glue), and the slide switch into its pocket in the right-hand wall.
   F (lever down, towards USB-C) is engraved on the USB side.
4. Fit the front. Four M3 screws go in from the front, into the back plate's bosses.
5. Antennas on, both pointing straight up.

Mount it with VHB on the glass or a frame, or hang it on two suction cups through the
keyholes: push it onto the heads, then let it drop. To get at the board (BOOT, USB), undo
the four front screws: the front lifts off and the back plate stays on the glass.

**Relay buttons.** Same as a remote: OPEN, double-click OPEN = partial, CLOSE; the other
button while the gate moves stops it; the slide switch picks the gate; same LED colours.
A press joins the same queue as remote presses, so a remote and the relay never fight.
The relay's LED also shows every remote's command: green ×1 when it is accepted, then the
result colour once the move ends (once per move, however many remotes wait on it).
A relay with no buttons wired works as before (the pins read "not pressed").

**Hold OPEN + CLOSE for 3 s**: the relay turns on its hotspot **LoRa-Relay** (password: the
page password) for 10 minutes, LED steady cyan. Join it and open
`http://192.168.4.1/`, e.g. to pick a new Wi-Fi. Hold both again to turn it off early.
Holding both buttons never moves a gate.

Put it **anywhere with house Wi-Fi** (it reaches the gates over Wi-Fi), as high as
practical and towards the road/gates, with the antenna vertical: the remotes need
LoRa range to it from where you press, e.g. the car at the road. Check with the
range test below before settling on a spot.

Bench test without the gates — run a fake gate on the PC:

```
python lora/tools/mock_gate.py --port 8080 --key 0123456789abcdef0123456789abcdef   # --fail-move, --start open
```

Point `GATE_IP` at `"<pc-ip>:8080"` and `GATE_KEY` at that same 32-hex key, flash the relay, then
in `idf.py monitor` type `req front open` (also `close`, `partial`, `back`). The log
shows `/go`, the ACK and the FINAL the remotes would get.

## Relay page

Open `http://<relay-ip>/` on the house Wi-Fi (the relay logs its IP; reserve it in
the router like the gates). Any user name, password = `RELAY_PAGE_PASS` from
`secrets.h` until it is changed on the page. If the relay cannot join Wi-Fi for 60 s it also
runs a hotspot **LoRa-Relay** (same password): join it and open `http://192.168.4.1/`.

- **Page password**: current password, then the new one twice (8-63 printable ASCII). Saved on
  the relay; the browser asks for the new one right away, and the hotspot uses it the next time
  it starts. **Reset to defaults** (page) or `config reset` (USB console) puts it back to
  `RELAY_PAGE_PASS`: that, or a reflash, is the way back from a forgotten password.

- **Remotes**: a table with one row per remote: enabled, battery (% and volts; LOW below
  3.5 V), last used (time, gate, command, result), signal (RSSI / SNR, or "Wi-Fi from a.b.c.d" when
  the last press came over Wi-Fi) and firmware. The %
  is a rough LiPo estimate (0 % = 3.3 V cutoff, 100 % = 4.2 V). Below it, a card per
  remote holds its buttons. A sleeping remote can't be pinged: these
  are from its last press.
  - **Add remote**: give it a name (e.g. a family member's); the relay takes the lowest
    free number (1-16), makes a key and shows the **pairing code** once.
  - **Disable / Enable**: a disabled remote is ignored (red, one long blink).
  - **New key**: makes a new key and shows a new pairing code; the remote stops working
    until it is paired again. Use this for a lost remote you may get back.
  - **Set key**: paste a pairing code (`<number>-<32 hex>`) for this remote, e.g. one
    you kept from before.
  - **Rename** / **Remove**: Remove forgets the key and frees the number for the next
    remote added.
- **Firmware**: the header shows the relay's build (`git describe`, e.g. `64da11a`, with
  `-dirty` if built from uncommitted changes); the remotes table shows the commit the
  remote reported on its last press and whether it matches the relay. Remotes and
  relay must run matching firmware when the radio messages change. The Wi-Fi fallback
  did that (HELLO is now 26 bytes, REPLY 25): update the relay and **all** remotes
  together; an old remote is ignored by a new relay and the other way round.
- **Wi-Fi networks for remotes**: see [Wi-Fi fallback](#wi-fi-fallback-for-remotes).
- **Gates**: IP and link key per gate, **Test** calls the gate's `/status`. Changing
  an IP needs the link key typed again (the old key is never sent to a new address).
- **Remote settings** (per remote): TX power and double-click window. Saved on the
  page as a new version, sent in the reply to that remote's next press, then shown
  as *applied*. Out-of-range values are ignored by the remote.
- **Wi-Fi / TX power**: saved now, applied after **Reboot**. **Scan for networks** lists
  what the relay can see (strongest first): pick one, type its password, Save, Reboot.
- **Relay buttons** row (top of the remotes table): the last press on the relay itself
  (or the console `req`).
- **Log** (header link): the last 6 KB of the relay's log, oldest first; **Live view**
  refreshes every 3 s. It shows presses, gate calls and results, Wi-Fi and hotspot
  events; keys and pairing codes are never logged.
- **Reset to defaults**: Wi-Fi, gates and TX power back to `secrets.h`. Remote
  keys and enabled/disabled are kept, so a revoked remote stays revoked.

Settings saved on the page win over `secrets.h`; editing `secrets.h` only changes
a relay that has never saved that setting (or after Reset). USB console:
`config reset` does the same as the button.

## Wi-Fi fallback for remotes

On every press a remote tries LoRa and the building Wi-Fi at the same time. The first
path the relay answers on carries the press and the other is switched off, so near the
gates nothing changes (LoRa wins) and on a far floor Wi-Fi does the job. A remote with
no network list never uses Wi-Fi.

**Relay page, card "Wi-Fi networks for remotes"**: up to 8 entries of SSID + password.
Adding an SSID that is already listed replaces it (an empty password on a replace keeps
the stored one). A password is empty for an open network, else 8-63 characters.
Passwords are never shown back. The card shows the list version and the relay's IP.

The relay itself also uses this list: on boot and on every reconnect it scans and joins
the strongest heard network out of its saved Wi-Fi (card "Wi-Fi", wins ties) and this
list. Once it gets an IP on the saved Wi-Fi, that SSID + password is added to the list
(or its password updated), so a network chosen through **Scan for networks** reaches
the remotes too. A full list is left as is. Only list networks that can reach the gates:
the relay may join any of them.

- Every change bumps the list version. A remote gets the new list (encrypted, over the
  path its press used) right after the relay answers its *next* press. That press can
  keep the result LED waiting up to about 8 s, once.
- The remote's log then says "network list vN saved (K networks)"; the relay's card for
  that remote says "list vN applied" after the press following.
- Re-pairing a remote erases its stored list; it gets it again on its next press.

**Relay IP**: the relay listens on UDP port 47100. Give it a **DHCP reservation** on the
garage router: remotes store its IP. If the IP does change, the list version bumps, but
a remote only learns the new IP on a press that reaches the relay, e.g. over LoRa.

**Per-floor check**: for each floor you want on the list, join that floor's Wi-Fi with a
laptop or phone (e.g. Pydroid). First, on the relay page press **Add remote**, name it
e.g. "floor test", and copy the pairing code it shows (`<number>-<32 hex>`, shown once).
Use that code on every floor, and **Remove** that slot when done. No hardware is needed.
Do **not** press New key on a real remote for this: it stops that remote until re-paired.
On each floor run:

```
python -I lora/tools/udp_check.py <relay-ip> <pairing code>
```

It prints `OK: NONCE in <ms> ms from <ip>` or `NO ANSWER` (exit code 1). It never sends
a command, so it cannot move a gate. A floor that prints `NO ANSWER` stays off the list.
`--selftest` runs without a network. Then press a remote on each floor: its card should
show "Wi-Fi from <ip>"; from the cellar and the street it shows LoRa RSSI/SNR as before.
Where two listed networks are heard, the remote's log shows which (the stronger) it joined.

**Lost remote**: it stores the Wi-Fi passwords unencrypted in its flash, so change them,
in this order (remotes only learn a new password on their next press, so changing the
router first leaves the others LoRa-only):
1. Disable the lost remote on the relay page.
2. On the network card, re-add each SSID with its new password (same SSID replaces it).
3. Press each remaining remote once within LoRa range so it gets the new list.
4. Then change the passwords on the routers.

## Pairing a remote

A new or re-keyed remote blinks **purple ×2 (long)** on any press and sends nothing.

1. Relay page: **Add remote**, type a name, **Add**. Copy the pairing code it shows
   (`3-9f1c…`): it is shown only once (press **New key** later for a fresh one).
2. On the remote, hold **OPEN + CLOSE** until the LED turns cyan (3 s).
3. On a phone, join Wi-Fi **GateRemote-XXXX** with `REMOTE_SETUP_PASS`.
4. Scan the pairing page's **QR code** with the phone's camera (it opens
   `http://192.168.4.1/` with the code filled in), or open that page and paste the code.
   Tap **Save**. The page says
   "Saved as remote N"; the remote sleeps a few seconds later.
5. Press OPEN: it should work like any remote.

The hotspot is up for 120 s from the cyan light. Holding both buttons never sends a
gate command. The page never shows the stored key; a new code just replaces it.

## LED

| LED | Meaning |
|---|---|
| green ×1 | relay reached the gate, gate moving |
| green ×2 | gate fully **open** |
| blue ×2 | gate fully **closed** |
| cyan ×2 | stopped (you pressed the other button), or partial open done |
| amber ×1 | gate busy, command refused — try again |
| amber ×3 | gate did not finish: obstruction or timeout |
| red, one long | no answer from the relay (out of range, relay off) |
| red ×4 fast | relay answered but could not reach the gate (Wi-Fi/gate down) |
| purple ×1 after any of the above | battery low, charge soon |
| purple ×3 | battery too low, nothing sent — charge it |
| purple ×2 long | not paired yet, nothing sent — see [Pairing a remote](#pairing-a-remote) |
| cyan, steady | both buttons held: setup hotspot and USB flashing for 120 s |

Buttons: OPEN, double-click OPEN = partial open, CLOSE. Pressing the other button
while the gate moves stops it (from any remote). The slide switch picks the gate.
A button held down (stuck, or squeezed in a pocket) does not keep transmitting:
the remote ignores it and re-checks once a minute until it is released.

## Test board (before building a remote)

Prove the firmware on a perfboard stand-in before soldering anything into a case. The
XIAO keeps its pin headers and plugs into **two 1×7 female headers**, with the
Wio-SX1262 on top and the 860–930 MHz antenna on before it is powered. Same pins as
[Remote wiring](#remote-wiring), including the battery divider and LiPo, so the battery reading gets tested too
(layout: [TEST_REMOTE_BUILD.md](TEST_REMOTE_BUILD.md)):

| XIAO pin | Test board |
|---|---|
| D0 | OPEN tact switch → GND (diagonal legs; internal pull-up, no resistor) |
| D1 | CLOSE tact switch → GND |
| D2 | Slide switch middle pin; one outer pin → GND (GND side = front gate) |
| D3 | Battery divider: BAT+ → 220 kΩ → D3 → 220 kΩ → GND (LiPo wires soldered to the underside BAT pads before the XIAO goes into the headers). Never floating: that can read as a flat battery (purple ×3, nothing sent) |
| D4 / D5 / D6 | LED red / green / blue via 150 / 220 / 47 Ω, cathodes to GND |

The firmware doubles the D3 voltage: below 3.5 V battery gives purple ×1 (low), below 3.3 V purple ×3
(cutoff). No LiPo on USB reads ~4.0 V (the XIAO charger holds BAT+ up) = "full", and the remote carries on.

The 5050 LED is the part to tune the resistors on (by eye). Until it can be soldered, a
5 mm common-cathode RGB LED tests all the logic; only the colour balance differs.

**Setup.** Run the mock gate on the PC and point the relay's `GATE_IP` at `"<pc-ip>:8080"`
with the same key (see [Relay](#relay)), real Wi-Fi details and a `REMOTE_SETUP_PASS` in
`secrets.h`. Flash the relay, then `build_remote` to the test board and pair it
(see [Pairing a remote](#pairing-a-remote)).

**Checks** (the mock gate takes `--travel` seconds per move, 8 by default):

| Do | Expect |
|---|---|
| OPEN | green ×1, then green ×2 |
| Double-click OPEN | cyan ×2 (partial open) |
| CLOSE | blue ×2 |
| The other button while the gate moves | cyan ×2 (stopped) |
| Flip the slide switch, press | relay log shows the other gate |
| Mock gate with `--fail-move` | amber ×3 |
| Stop the mock gate | red ×4 fast |
| Unplug the relay | red, one long |
| Hold a button down | no repeated sends; re-checks once a minute |
| Hold OPEN + CLOSE 3 s | cyan, awake 120 s with the setup hotspot (flash it now); no gate command |
| Press before pairing | purple ×2 long, nothing sent |
| LiPo on, USB unplugged, press | relay page battery within 0.1 V of a multimeter on BAT+/BAT− (else set `BATT_CORRECTION_MV`) |
| Relay page | the remote's card: last press, RSSI/SNR, firmware; battery voltage from its last press |

The remote's USB serial drops whenever it deep-sleeps; hold OPEN + CLOSE to get it back
for flashing. Then do the range test (`;sdkconfig.bench`, see [Build and
flash](#build-and-flash)) with the test board before building the real remotes.

## Bench results

Fill in after Task 6/8 hardware checks: range (RSSI/SNR at the road), battery
reading vs multimeter, deep-sleep current.
