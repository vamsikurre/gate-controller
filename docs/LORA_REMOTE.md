# LoRa Gate Remote

Two handheld remotes talk LoRa (866 MHz) to one relay near the gates. The relay
drives the gates over the house Wi-Fi through each gate's `/go` and `/status`
(see `DIAGNOSTIC_AP.md`). Design: `docs/superpowers/specs/2026-11-19-lora-remote-design.md`.

All three boards are **XIAO ESP32S3 + Wio-SX1262 kits**. Same firmware
(`lora/`), built in three roles: `relay`, `remote1`, `remote2`.

---

## Remote wiring

Never power a board without the 860–930 MHz antenna plugged into the Wio-SX1262's U.FL
socket (the 2.4 GHz one goes on the XIAO's own U.FL: relay only, remotes don't use Wi-Fi).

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
Re-generate after measuring parts: `python hardware/remote_case/make_case.py`.

## Keys and secrets

1. `cp lora/main/secrets.example.h lora/main/secrets.h` (gitignored).
2. Wi-Fi SSID/password (relay only).
3. Gate link keys: from each gate's status page (One-tap links, the `k=` value).
   Front = 192.168.2.13, back = 192.168.2.12.
4. Two remote keys: run twice and paste each into `REMOTE_KEYS`:
   `python -c "import os;print(', '.join(hex(b) for b in os.urandom(16)))"`
5. Build all three roles from the same `secrets.h`.

Lost a remote: on the relay page press **Disable** (or **New key**) for it. The other
remote keeps working.

## Build and flash

From an ESP-IDF v5.4.4 shell, in `lora/`:

```
idf.py -B build_relay   -D SDKCONFIG=build_relay/sdkconfig   -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.relay"   build
idf.py -B build_remote1 -D SDKCONFIG=build_remote1/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.remote1" build
idf.py -B build_remote2 -D SDKCONFIG=build_remote2/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.remote2" build
idf.py -B build_remote1 -p COMx flash monitor
```

A remote sleeps almost all the time and then is not on USB. To flash it: hold
**OPEN + CLOSE for 3 s** — the LED goes cyan and it stays awake for 60 s.
Stuck firmware: open the case, hold BOOT while plugging in USB.

Range test before mounting: add `;sdkconfig.bench` to the defaults of a relay and a
remote build. The relay logs each packet with RSSI; the remote sends every 2 s and
blinks green on each echo. Walk to where you will use it.

## Relay

Same XIAO kit and the same printed case as the remotes, **without a battery**,
powered all the time through USB-C from any decent 5 V phone charger (1 A or more).
No Hi-Link, fuse or varistor needed: the charger is the certified mains part.
Its unused button/LED/switch holes can take caps or stay open (it lives indoors).
The XIAO's charge LED may flicker with no battery fitted: harmless.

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
`secrets.h`. If the relay cannot join Wi-Fi for 60 s it also runs a hotspot
**LoRa-Relay** (same password): join it and open `http://192.168.4.1/`.

- **Remotes**: last used (time, gate, command, result), battery (LOW below 3.5 V),
  signal (RSSI / SNR of its last press). A sleeping remote can't be pinged: these
  are from its last press.
  - **Disable / Enable**: a disabled remote is ignored (red, one long blink).
  - **New key**: makes a random key, shows it **once** in `secrets.h` format;
    the remote stops working until reflashed with it. Use this for a lost remote.
  - **Set key**: paste a key (32 hex), e.g. to match a remote you reflashed.
- **Firmware**: the header shows the relay's build (`git describe`, e.g. `64da11a`, with
  `-dirty` if built from uncommitted changes); each remote card shows the commit the
  remote reported on its last press and whether it matches the relay. Remotes and
  relay must run matching firmware when the radio messages change.
- **Gates**: IP and link key per gate, **Test** calls the gate's `/status`. Changing
  an IP needs the link key typed again (the old key is never sent to a new address).
- **Remote settings** (per remote): TX power and double-click window. Saved on the
  page as a new version, sent in the reply to that remote's next press, then shown
  as *applied*. Out-of-range values are ignored by the remote.
- **Wi-Fi / TX power**: saved now, applied after **Reboot**.
- **Reset to defaults**: Wi-Fi, gates and TX power back to `secrets.h`. Remote
  keys and enabled/disabled are kept, so a revoked remote stays revoked.

Settings saved on the page win over `secrets.h`; editing `secrets.h` only changes
a relay that has never saved that setting (or after Reset). USB console:
`config reset` does the same as the button.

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

Buttons: OPEN, double-click OPEN = partial open, CLOSE. Pressing the other button
while the gate moves stops it (from either remote). The slide switch picks the gate.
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
with the same key (see [Relay](#relay)), real Wi-Fi details and random `REMOTE_KEYS` in
`secrets.h`. Flash the relay, then `build_remote1` to the test board.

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
| Hold OPEN + CLOSE 3 s | cyan, awake 60 s (flash it now) |
| LiPo on, USB unplugged, press | relay page battery within 0.1 V of a multimeter on BAT+/BAT− (else set `BATT_CORRECTION_MV`) |
| Relay page | the remote's card: last press, RSSI/SNR, firmware; battery voltage from its last press |

The remote's USB serial drops whenever it deep-sleeps; hold OPEN + CLOSE to get it back
for flashing. Then do the range test (`;sdkconfig.bench`, see [Build and
flash](#build-and-flash)) with the test board before building the real remotes.

## Bench results

Fill in after Task 6/8 hardware checks: range (RSSI/SNR at the road), battery
reading vs multimeter, deep-sleep current.
