# Test remote: wiring

The perfboard stand-in from [LORA_REMOTE.md › Test board](LORA_REMOTE.md#test-board-before-building-a-remote),
laid out for soldering.

---

## Parts

| Qty | Part |
|---|---|
| 1 | XIAO ESP32S3 + Wio-SX1262 kit (headers on), 860–930 MHz antenna |
| 1 | Perfboard, ~5×7 cm |
| 2 | 1×7 female header (2.54 mm) |
| 2 | 6×6 tact switch (OPEN, CLOSE) |
| 1 | SS-12D00 slide switch (front/back) |
| 1 | RGB LED: Everlight 61-238/RSGCBKC-B02/ET 5050 ([pinout](#led-pinout-everlight-61-238rsgcbkc-b02et-the-5050)), or a 5 mm common-cathode RGB until the TC22 arrives |
| 1 each | 150 Ω (red), 220 Ω (green), 47 Ω (blue) |
| 2 | 220 kΩ resistor (battery divider on D3) |
| 1 | Protected 702030 LiPo (the remote's battery) |
| 1 | 2-pin male header for the battery (mark +) |
| — | Tinned wire for the GND rail, hookup wire |

## Layout (top view, USB-C down)

XIAO pin order with USB-C at the bottom: left column, top to bottom,
**D7, D8, D9, D10, 3V3, GND, 5V**; right column, top to bottom, **D6, D5, D4, D3, D2, D1, D0**.
Only the right column and GND are used; the parts sit to the right of the XIAO.

```
  ═══════ GND rail (bare tinned wire along the top edge) ══════════════════
   │                    │          │        │        │        │
   │               LED cathodes  220k     slide    CLOSE    OPEN
   │                 (long leg)           outer    other    other
   │                                       pin      leg      leg
   │   ┌─────────┐
   │   ┤D7    D6 ├──── 47 Ω ──── LED B
   │   ┤D8    D5 ├──── 220 Ω ─── LED G      D7–D10: leave alone (D8–D10 = LoRa SPI)
   │   ┤D9    D4 ├──── 150 Ω ─── LED R
   │   ┤D10   D3 ├──┬─ 220 kΩ ─ battery header + ── wire to BAT+ pad (underside)
   │   │         │  └─ 220 kΩ ─ GND rail
   │   ┤3V3   D2 ├──── ● slide middle pin    3V3 unused
   └───┤GND   D1 ├──── ● CLOSE
       ┤5V    D0 ├──── ● OPEN               5V unused
       └──USB-C──┘
```

| XIAO | Goes to | Other side to |
|---|---|---|
| D0 | OPEN tact switch, one leg | diagonal leg → GND rail |
| D1 | CLOSE tact switch, one leg | diagonal leg → GND rail |
| D2 | Slide switch **middle** pin | one outer pin → GND rail (that side = **front** gate) |
| D3 | Divider midpoint: BAT+ → 220 kΩ → D3 → 220 kΩ → GND rail | |
| Battery header + | Wire to the XIAO's BAT+ pad (underside, away from USB-C) | top 220 kΩ of the divider |
| Battery header − | GND rail (BAT− is the same ground as the XIAO's GND pin, so no BAT− pad wire) | |
| D4 | 150 Ω → LED red anode (61-238 pad 5) | |
| D5 | 220 Ω → LED green anode (pad 4) | |
| D6 | 47 Ω → LED blue anode (pad 6) | |

Keep blue on D6: D6 is the chip's UART TX, which lights whatever is on it for a moment at
every wake, before any code runs (a faint blue blink before each result is normal). On green it
looks like an extra green flash on every press.
| GND | GND rail | LED cathodes: 61-238 pads 1, 2, 3 tied together (5 mm: the longest leg) |

### LED pinout: Everlight 61-238/RSGCBKC-B02/ET (the 5050)

From the datasheet's package drawing. Six pads: each colour has its own anode and cathode,
so "common cathode" means you tie pads 1, 2 and 3 together to GND yourself.

| Pad | Pin | Colour | XIAO |
|---|---|---|---|
| 4 | + anode | Green | D5 via 220 Ω |
| 5 | + anode | Red | D4 via 150 Ω |
| 6 | + anode | Blue | D6 via 47 Ω |
| 1 | − cathode | Green | GND |
| 2 | − cathode | Red | GND |
| 3 | − cathode | Blue | GND |

```text
 TOP view (lens up)                BOTTOM view (as in the datasheet)
 ┌──────────────┐                  ┌──────────────┐
 │ 4 G+    1 G− │                  │ 1 G−    4 G+ │
 │ 5 R+    2 R− │                  │ 2 R−    5 R+ │
 │ 6 B+    3 B− ◢ ← cut corner      │ 3 B−    6 B+ │
 └──────────────┘                  └──────────────┘
   anodes  cathodes = GND
```

- **Solder by the TOP view**, lens up. The bottom view is only for matching the datasheet;
  following it mirrors the LED, putting anodes on GND, and nothing lights.
- The **cut corner** on the top face marks pad 3 (blue cathode). With that corner at
  bottom-right, the right column is all cathodes (→ GND) and the left column is all anodes.
- Package 5.0 × 5.4 × 1.4 mm. Hand soldering: 350 °C for 3 s max.
- Max continuous current: red 50 mA, green and blue 30 mA. The 150 / 220 / 47 Ω values
  stay far below that (about 8 / 3 / 10 mA from 3.3 V).
- Vf at 20 mA: red 1.75–2.35 V, green and blue 2.75–3.65 V. Green and blue only just light
  from a 3.3 V pin, which is why their resistors are small. Brightness at 20 mA: green
  1120–1800 mcd, red 450–900, blue 225–450, so green gets the biggest resistor.
- Still check each colour on diode test before gluing it in: red probe on the anode.

Notes:
- Tact switch: use **diagonal** legs; the legs on one side are always connected, so straight
  across shorts the pin to GND permanently.
- 5 mm RGB common-cathode leg order is usually R, K (long), G, B; check each colour on
  diode test before soldering.
- Battery divider, same as the real remote: the firmware doubles the D3 voltage, so a
  full LiPo (4.2 V) puts 2.1 V on D3. Seeed's wiki confirms the XIAO ESP32S3 has no
  built-in battery reading ("we cannot get the battery voltage at the software level"),
  so the divider is our own: 220 kΩ each draws ~10 µA.
- Battery header: a 2-pin male header, + and −. Only **one** underside wire: the BAT+ pad
  (away from the USB-C) faces the perfboard once the XIAO is plugged in, so solder that
  wire first and bring it out beside the headers. − goes to the GND rail. The header has no
  key: mark + on the board and the battery lead; reversed kills the board.
- Don't run D3 without the divider: left floating it can read as a flat battery
  (purple ×3, nothing sent). No LiPo on USB: the XIAO charger holds BAT+ at ~4 V, so it reads ~4000 mV ("full"), fine.
- No pull-up resistors (the firmware uses internal pull-ups).

**Before first power**, with a multimeter:
1. 3V3 ↔ GND and 5V ↔ GND: not shorted.
2. Each of D0, D1: open, then beeps to GND while the button is held.
3. D2: beeps to GND with the lever at F, open at B.
4. Divider, with the XIAO **out** of its headers: D3 socket to GND = 220 kΩ, D3 socket to
   battery header + = 220 kΩ (~47 kΩ means a 47k got in: yellow-violet-orange instead of
   red-red-yellow). With the XIAO in, ohms readings on D3 are skewed by the chip: ignore them.
5. Battery header + ↔ −: not shorted; + beeps to the BAT+ pad (the one away from the USB-C).
6. Antenna screwed onto the Wio-SX1262 U.FL. **Never power it without the antenna.**

**Battery test** (relay page shows the voltage the remote sent with its last press):

| Do | Expect |
|---|---|
| LiPo on: voltage D3 → GND | exactly half the voltage across the battery header |
| LiPo on, USB unplugged, press OPEN | relay page battery ≈ multimeter across the battery header (within 0.1 V) |
| Off by more than 0.1 V | set `BATT_CORRECTION_MV` in `lora/main/batt.c` to the difference, reflash |
| Battery reading jumps around | add a 100 nF capacitor from D3 to GND |
| LiPo below 3.5 V | purple ×1 after the result (low) |
| LiPo below 3.3 V | purple ×3, nothing sent (cutoff) |
