# Relay Case Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Generate a printable, window-mounted relay case (front shell + back plate) in a tactical-radio
style, with the remote's buttons, slide switch and LED, two vertical antenna jacks on top and USB-C
from the bottom, plus a virtual fit check.

**Architecture:** A new script `hardware/relay_case/make_relay_case.py` builds the two parts from
simple manifold3d solids and imports every proven measurement from `hardware/remote_case/make_case.py`
(`import make_case as mc`, which does not run its build because it is guarded by `__main__`). A
separate `hardware/relay_case/check_fit.py` seats the parts and stand-ins for the real components,
then fails on any collision or missing clearance. This check is the test suite.

**Tech Stack:** Python 3, trimesh, manifold3d, shapely, numpy, mapbox_earcut, matplotlib (letters),
pymeshlab (for `mc.print_clean`). The scratch venv already has them all:
`C:\Users\vamsidhar\AppData\Local\Temp\claude\s\896816576706\scratchpad\meshenv\Scripts\python.exe`,
written as `PY` below. If that venv is gone, run
`pip install trimesh manifold3d shapely mapbox_earcut numpy pymeshlab matplotlib scipy` into a new one.

**Spec:** `docs/superpowers/specs/2026-12-06-relay-case-design.md`

## Global Constraints

- Never edit `hardware/official_case/`, `hardware/case2/` or `hardware/remote_case/` (read and import only).
- Import every measurement listed in the spec's Constraints section from `make_case.py`
  (`mc.CAP_HOLE`, `mc.CAP_FLANGE`, `mc.CAP_FLANGE_T`, `mc.CAP_PROUD`, `mc.SWITCH_H`, `mc.PILLAR`,
  `mc.TACT_POCKET`, `mc.TACT_RIM`, `mc.TACT_LEG_W`, `mc.LED_HOLE`, `mc.LED_POCKET`, `mc.LED_RIM_T`,
  `mc.LED_RIM_H`, `mc.SLOT_L`, `mc.SLOT_H`, `mc.SW_RECESS`, `mc.SW_BODY_L/H/D`, `mc.SW_CLEAR`,
  `mc.SW_WALL`, `mc.SMA_HOLE`, `mc.SMA_NUT`, `mc.SMA_HEX_T`, `mc.SMA_NUT_T`, `mc.SMA_WASHERS`,
  `mc.SMA_WASHER_D`, `mc.STACK_L/W/H`, `mc.MARK_LID_D`, `mc.MARK_WALL_D`, `mc.DOOR_W/H`,
  `mc.SW_MARK_H`, `mc.SW_MARK_DX`). Never retype these numbers.
- `button_cap.stl` is reused unchanged from `hardware/remote_case/`. Every cap hole sits in a front
  wall exactly `mc.LID_TOP - mc.LID_UNDER` (2.0) thick, so the cap sticks out `mc.CAP_PROUD`.
- Polygons go into `mf.CrossSection` counter-clockwise (`orient(poly, 1.0)`).
- Every exported STL is one watertight solid: export with `mc.solid_tm(m).export(path)`, then
  `mc.print_clean(path)`. Then `mesh_ok(name, 0)` and `mesh_ok(name, 1e-3)` (the remote's
  check_fit helper) must both return `(0, 0)`.
- Walls are at least 1.6 mm. Fins and ribs are at least 1.2 mm.
- Antenna jack centres are at least 30 mm apart.
- No "WAVE RELAY" text. The label reads "GATE" / "RELAY".
- Print orientation: front shell front-face-down, back plate outer-face-down, no supports. So the
  front face must be one flat plane. Fins are made by cutting grooves into a thick front wall, not
  by adding ribs that stick out.

**Frame (all tasks):** x runs across as seen from the room (−W/2..W/2). y is depth: y = 0 is
the back face against the glass, and y = D is the front face. z is up: z = 0 is the bottom, and
the top face carries the antennas. Units are mm.

## Review Focus

1. **USB-C cable won't plug in:** the opening must clear a real overmolded plug, not just the
   receptacle. Expect a 12.5 × 7.0 opening the user's cable passes through. The test is in Task 2.
2. **Antenna nut can't be tightened:** the outer nut, washers and a spanner need room on the top
   face, and the jack body hex must not touch the corner screw wells. Expect a clear 11 mm washer
   circle around each jack. The test is in Task 3.
3. **Cap sits flush or stuck:** cap holes in a wall thicker than 2.0, or a pillar at the wrong
   height. Expect the cap to stick out 1.2 and travel 0.2 free before the switch clicks, as on
   the remote. The test is in Task 4.
4. **Front won't come off with the case taped to glass:** a screw head or keyhole channel that
   is only reachable from the back. Expect all four screws to go in from the front, and nothing
   on the back face but keyholes and flat area. The test is in Task 5.
5. **Keyhole channel cuts into a part inside:** the channel opens into the case interior, so it
   must miss the cradle, pillars and screw bosses. Expect zero overlap. The test is in Task 5.

---

### Task 1: Box, back plate and corner screws

**Files:**
- Create: `hardware/relay_case/make_relay_case.py`
- Create: `hardware/relay_case/check_fit.py`
- Output: `hardware/relay_case/relay_front.stl`, `hardware/relay_case/relay_back.stl`

**Interfaces:**
- Produces, all in `make_relay_case.py`:
  - Constants:
    - outer size: `W = 60.0` (wide enough that the jack hex slots clear the top corner bosses by ≥ 1.2), `H = 88.0`, `D = 22.0`
    - walls: `WALL = 2.0` (sides, top, bottom), `FRONT_T = 3.2`, `CTRL_T = mc.LID_TOP - mc.LID_UNDER`
      (2.0, the front wall thinned from the inside in the controls band)
    - back plate: `BACK_T = 3.0`, `CORNER_R = 3.0` (outer vertical edges), `EDGE_CH = 1.0`
      (chamfer on the front face perimeter)
    - screws: `SCREW_D = 3.4` (clearance), `SCREW_HEAD_D = 6.2`, `WELL_D = 6.8` (counterbore from
      the front), `SCREW_L = 12.0`, `PILOT_D = 2.5`, `INSERT_D = 4.0`, `INSERT_L = 5.0`,
      `USE_INSERTS = False`
    - `BOSS = 8.0` (square column at each inside corner), `SCREW_XZ = [(±(W/2 - 5), 5), (±(W/2 - 5), H - 5)]` (5 from the edges leaves 1.6 of wall beside the `WELL_D` counterbore)
  - Functions:
    - `rbox(x0, y0, z0, x1, y1, z1, r) -> mf.Manifold` (vertical edges rounded r)
    - `build_front() -> mf.Manifold`
    - `build_back() -> mf.Manifold`
    - `main()`, which writes both STLs and runs the self-check asserts
  - Front shell: a closed box from y = BACK_T to y = D, open towards the back. A 4.0 lip on the
    back plate fits inside it with 0.2 clearance per side.
  - Back plate: y from 0 to BACK_T, plus the lip and the corner bosses.
  - Screw path: the counterbore is `WELL_D` from the front face, down to a floor that leaves
    exactly `SCREW_L - 7.0` of shell under the head. The screw then threads 7.0 into the back boss.
    That boss has a `PILOT_D` hole, or a `INSERT_D × INSERT_L` pocket when `USE_INSERTS`.
- Produces, in `check_fit.py`:
  - `load(name)`, `overlap(a, b)`, `gap(a, b)`, `mesh_ok(name, weld)` and `report(...)`, copied
    from `hardware/remote_case/check_fit.py`
  - `main()`, which prints `ALL FITS OK` and exits 0, or prints FAIL lines and exits 1

- [ ] **Step 1: Write the failing fit check.** `check_fit.py` imports `make_relay_case as rc`
  (`sys.path` also gets `../remote_case` so `make_case` resolves) and asserts:
  - both STLs pass `mesh_ok(..., 0) == (0, 0)` and `mesh_ok(..., 1e-3) == (0, 0)`
  - `overlap(front, back) < 0.01`, with both loaded in the shared frame (no transform: the
    script models them assembled)
  - the front's bounding box is `(-W/2, BACK_T, 0)..(W/2, D, H)` to within 0.05, and the back's
    y span is 0..BACK_T plus the lip and bosses
  - for each `SCREW_XZ`, a screw cylinder (d 3.0, from the counterbore floor down `SCREW_L`) has
    `overlap` with `front` < 0.01, and has `overlap` with `back` > 0, so it actually bites
  - head cylinder `SCREW_HEAD_D × 3.0` at the well floor: `overlap` with front < 0.01

- [ ] **Step 2: Run it and confirm it fails.** Run
  `cd hardware/relay_case && $PY check_fit.py`. Expected: it fails because
  `make_relay_case` or the STLs don't exist.

- [ ] **Step 3: Implement the box, back plate and screws** in `make_relay_case.py`. Use
  `mc.cube` and `mc.cyl` where they fit. `rbox` is a `CrossSection` of a shapely rounded
  rectangle (`box(...).buffer(-r).buffer(r)`) extruded along y, then rotated so the extrusion axis
  is y.

- [ ] **Step 4: Run both scripts and confirm they pass.** Run
  `$PY make_relay_case.py && $PY check_fit.py`. Expected: `ALL FITS OK`, and make_relay_case
  prints both parts' extents.

- [ ] **Step 5: Commit**

```bash
git add hardware/relay_case
git commit -m "Relay case: box, back plate, front corner screws, fit check"
```

### Task 2: Board cradle and USB-C opening

**Files:**
- Modify: `hardware/relay_case/make_relay_case.py`, `hardware/relay_case/check_fit.py`

**Interfaces:**
- Consumes: Task 1's `build_front`, `build_back`, `rc.W/H/D/BACK_T/WALL`.
- Produces constants:
  - `STACK_Z0 = WALL + 0.5`: the stack's bottom edge (USB-C end) above the inner bottom face.
  - `STACK_Y0 = BACK_T + 1.5`: the XIAO underside, resting on the cradle backing.
  - `STACK_X = 0.0`: the stack is centred.
  - `STACK_BOX = (-mc.STACK_W/2, STACK_Y0, STACK_Z0, mc.STACK_W/2, STACK_Y0 + mc.STACK_H, STACK_Z0 + mc.STACK_L)`
  - `USB_Y`: the USB-C receptacle centre in y. Measure it from the XIAO ESP32-S3 drawing (PCB
    1.0 thick, receptacle 3.2 tall on the PCB's top side) as
    `STACK_Y0 + 1.0 + 1.6`, and leave a comment saying to caliper-check it.
  - `USB_OPEN = (12.5, 7.0, 1.0)`: width (x), height (y), corner radius. This clears a typical
    overmolded USB-C plug.
  - `UFL_KEEP = 3.0`: the free zone above the XIAO's U.FL plug.
- The cradle is on the back plate: a backing pad under the stack, two side rails gripping the
  stack's x edges with 0.2 clearance up to 60% of `STACK_H`, and a top stop tab 0.3 above
  the stack top.

- [ ] **Step 1: Add the failing checks** to `check_fit.py`:
  - Stack stand-in `box(*rc.STACK_BOX)`: `overlap` with front and back < 0.01, and
    `gap(stack, back) <= 0.3`, so it is held.
  - USB plug stand-in: a box 12.0 × 6.5 centred at `(STACK_X, USB_Y)` from z = −10 to `STACK_Z0`
    (overmold), plus an 8.4 × 2.6 tongue from `STACK_Z0` to `STACK_Z0 + 6.6`. It has
    `overlap` < 0.01 with front and with back.
  - U.FL keep-out: a box of the stack's footprint, `UFL_KEEP` thick, on the stack's front face
    over its top 8 mm. It has `overlap` < 0.01 with front, back and the pillars added later.

- [ ] **Step 2: Run the check and confirm it fails.** Run `$PY check_fit.py`. Expected: the
  stack or USB plug overlap fails, because there is no opening or cradle yet.

- [ ] **Step 3: Implement the cradle in `build_back()` and the USB opening in `build_front()`.**

- [ ] **Step 4: Run both scripts and confirm they pass.** Run
  `$PY make_relay_case.py && $PY check_fit.py`. Expected: `ALL FITS OK`.

- [ ] **Step 5: Commit**

```bash
git add hardware/relay_case
git commit -m "Relay case: board cradle and USB-C opening"
```

### Task 3: Antenna jacks on the top face

**Files:**
- Modify: `hardware/relay_case/make_relay_case.py`, `hardware/relay_case/check_fit.py`

**Interfaces:**
- Consumes: Tasks 1-2 constants.
- Produces:
  - `JACK_X = (-15.0, 15.0)`: LoRa at −x, Wi-Fi at +x, 30 apart.
  - `JACK_Y = BACK_T + (D - BACK_T) / 2`
  - `JACK_WALL`: the top wall thickness at each jack. Set it equal to the remote's end-wall
    thickness along its SMA axis, computed once at import time from
    `hardware/remote_case/remote_bottom.stl`. Sample a ray along x at `(mc.SMA_Y, mc.SMA_Z)` and
    take the outer face minus the inner face. Assert the result is 1.0 ≤ JACK_WALL ≤ 3.0. The
    top wall is thickened locally to a round boss of `JACK_WALL` only if it differs from `WALL`.
  - Inside each jack: a hex slot `mc.SMA_NUT + 0.2` across flats, `mc.SMA_HEX_T + 1.0` deep, with
    flats parallel to the y axis. On the outside, the `mc.SMA_WASHER_D` circle on the top face
    stays flat.

- [ ] **Step 1: Add the failing checks** to `check_fit.py`:
  - `abs(rc.JACK_X[1] - rc.JACK_X[0]) >= 30.0`
  - The jack body stand-in in each slot (hex `mc.SMA_NUT - 0.07` across flats ×
    `mc.SMA_HEX_T`, thread cylinder 6.35 through the wall) has `overlap` < 0.01 with front and back.
  - Outside, washers and nut (cylinder `mc.SMA_WASHER_D` × `mc.SMA_WASHERS + mc.SMA_NUT_T` on the
    top face) have `overlap` < 0.01 with front. A spanner cylinder of 14.0 diameter × 4.0 above
    them also has `overlap` < 0.01.
  - The hex slot's `gap` to every screw well is ≥ 1.2, which leaves wall between them.

- [ ] **Step 2: Run the check and confirm it fails.** Run `$PY check_fit.py`. Expected: the
  jack stand-in overlaps the solid top wall.

- [ ] **Step 3: Implement the two jack holes and hex slots** in `build_front()`.

- [ ] **Step 4: Run both scripts and confirm they pass.** Run
  `$PY make_relay_case.py && $PY check_fit.py`. Expected: `ALL FITS OK`.

- [ ] **Step 5: Commit**

```bash
git add hardware/relay_case
git commit -m "Relay case: LoRa and Wi-Fi antenna jacks on top"
```

### Task 4: Buttons, LED and slide switch

**Files:**
- Modify: `hardware/relay_case/make_relay_case.py`, `hardware/relay_case/check_fit.py`

**Interfaces:**
- Consumes: Tasks 1-3 constants.
- Produces:
  - The controls band, where the front wall is thinned from the inside to `CTRL_T`, spans
    `CTRL_Z = (STACK_Z0 + mc.STACK_L + 3.0, STACK_Z0 + mc.STACK_L + 33.0)` across `x = ±12`.
  - `BTN_Z = (CLOSE_z, OPEN_z)`: two buttons on x = 0, 12 apart, OPEN upper, starting 6 above
    `CTRL_Z[0]`.
  - `LED_Z`: 8 above OPEN, on x = 0.
  - `PILLAR_TOP_Y = (D - CTRL_T) - mc.CAP_FLANGE_T - mc.SWITCH_H - 0.2`, the same rule the
    remote asserts.
  - Pillars rise from the back plate (y = BACK_T) to `PILLAR_TOP_Y`, `mc.PILLAR` square, with
    the remote's locating rim and leg notches on top (`mc.TACT_POCKET`, `mc.TACT_RIM`,
    `mc.TACT_LEG_W`). They are part of `build_back()`.
  - The LED rim (`mc.LED_POCKET`, `mc.LED_RIM_T`, `mc.LED_RIM_H`) sits on the inner face of the
    controls band behind the `mc.LED_HOLE` window. It is part of `build_front()`.
  - Slide switch on the +x side wall at `SW_Z = BTN_Z[1]` (OPEN's height), in the same pocket and
    slot construction as `make_case.py` (`mc.SLOT_L` along z, `mc.SLOT_H` along y,
    `mc.SW_RECESS`, `mc.SW_BODY_*`, `mc.SW_CLEAR`, `mc.SW_WALL`).
  - Engravings, made with `mc.engrave` and `mc.door_symbol`. On the front: the open symbol beside
    OPEN and the close symbol beside CLOSE, at depth `mc.MARK_LID_D`. On the +x wall: "F" below
    the slot and "B" above, `mc.SW_MARK_H` tall, `mc.SW_MARK_DX` from the slot centre, depth
    `mc.MARK_WALL_D`. F is the lever towards the USB end, which is down. `mc.engrave` cuts only
    the +y or +z face, so rotate the shell −90° about z to bring +x to +y, engrave, and rotate
    back.

- [ ] **Step 1: Add the failing checks** to `check_fit.py`. Mirror the remote's cap,
  tactile-switch and slide-switch checks:
  - The front wall thickness at each cap hole, measured by a ray along y, equals 2.0 ± 0.01.
  - `button_cap.stl` from `../remote_case`, seated in each hole with its flange against the inner
    face, has `overlap` < 0.01 with front, and its top is `mc.CAP_PROUD` ± 0.05 above `D`.
  - A 6×6×5 tactile switch box on each pillar top has `overlap` < 0.01 with back and the cap.
    The gap from the switch top to the cap's flange is 0.2 ± 0.01.
  - Pillars have `overlap` < 0.01 with the stack box and the U.FL keep-out from Task 2.
  - A 5.0 × 5.0 × 1.6 LED box in the rim has `overlap` < 0.01 with front, and its centre is on
    the window axis.
  - The SS-12D00 body stand-in in its pocket has `overlap` < 0.01 with front. Its lever
    (1.5 square) moves 2.0 along z inside the slot with `overlap` < 0.01 at both ends.
  - Each engraving removed the expected volume (outline area × depth, within 2%), as the remote
    asserts.

- [ ] **Step 2: Run the check and confirm it fails.** Run `$PY check_fit.py`. Expected: it fails
  because there are no cap holes or pillars yet.

- [ ] **Step 3: Implement the controls band, cap holes, LED window and rim, pillars, slide switch
  pocket and slot, and engravings.**

- [ ] **Step 4: Run both scripts and confirm they pass.** Run
  `$PY make_relay_case.py && $PY check_fit.py`. Expected: `ALL FITS OK`.

- [ ] **Step 5: Commit**

```bash
git add hardware/relay_case
git commit -m "Relay case: OPEN/CLOSE buttons, LED window, F/B slide switch"
```

### Task 5: Fins, label panel and window mounting

**Files:**
- Modify: `hardware/relay_case/make_relay_case.py`, `hardware/relay_case/check_fit.py`

**Interfaces:**
- Consumes: Tasks 1-4 constants.
- Produces:
  - Fins are vertical grooves cut into the front face, `FIN_GROOVE = (1.6, 1.2)` wide × deep, at
    `FIN_PITCH = 3.2` (which leaves 1.6 ribs). They sit in two zones from x = ±13 to the corner
    wells, over z from `CTRL_Z[0]` to `H - 8`. The groove depth must leave ≥ 1.6 of `FRONT_T`;
    assert `FRONT_T - FIN_GROOVE[1] >= 1.6`.
  - Label panel: x = ±11, from `LED_Z + 6` to `H - 10`. Outline it with a groove 0.6 wide ×
    `mc.MARK_LID_D` deep, and engrave "GATE" over "RELAY" inside it, cap height 4.0, depth
    `mc.MARK_LID_D`. Build each word from per-character `mc.letter`, spaced 0.75 × cap height.
  - Keyholes in the back plate on x = 0 at `KEY_Z = (H - 30, H - 14)`: a head hole 7.0 diameter,
    and a 3.4-wide slot 7.0 long running down from it, both through `BACK_T`. Behind them, a head
    channel 7.0 wide × 1.5 deep, cut from the plate's inner face.
  - VHB area: the outer back face stays flat over x = ±20, z = 4..44, with no cuts there.

- [ ] **Step 1: Add the failing checks** to `check_fit.py`:
  - Each keyhole's head channel plus its 6 × 3 mushroom-head stand-in (head disc 6.0 × 1.2
    on a 3.0 neck) has `overlap` < 0.01 with the stack box, pillars, cradle, bosses and the
    front shell.
  - VHB area: the section of `back` at y = 0.05 covers the rectangle x ±20, z 4..44
    completely (area difference < 0.01).
  - Every screw well opens on the front face. The well cylinder extended 5 above `D` has
    `overlap` < 0.01 with front and back.
  - The front face is one plane for face-down printing: the section of front at y = D − 0.05
    has its lowest y equal to D (check with `front.bounding_box()`), and nothing sticks out past
    D except the caps, which are separate parts.
  - The fin groove count per zone is ≥ 3. Count the separate pieces of `front ^ groove-zone box`
    at y = D − 0.6.

- [ ] **Step 2: Run the check and confirm it fails.** Run `$PY check_fit.py`. Expected: it fails
  on the keyhole or fin checks.

- [ ] **Step 3: Implement the fins, label panel, engraving and keyholes.**

- [ ] **Step 4: Run both scripts and confirm they pass.** Run
  `$PY make_relay_case.py && $PY check_fit.py`. Expected: `ALL FITS OK`.

- [ ] **Step 5: Commit**

```bash
git add hardware/relay_case
git commit -m "Relay case: fins, GATE RELAY panel, keyholes and VHB back"
```

### Task 6: Docs

**Files:**
- Modify: `docs/LORA_REMOTE.md` (the "## Relay" section)
- Modify: `docs/superpowers/specs/2026-12-06-relay-case-design.md` (parts list)

**Interfaces:** none.

- [ ] **Step 1: Update the relay section.** Replace "the same printed case as the remotes" with
  the new case. Cover:
  - The files: `hardware/relay_case/relay_front.stl` and `relay_back.stl`, plus 2×
    `hardware/remote_case/button_cap.stl`.
  - Print settings: PETG or ASA, front face down, back plate outer face down, no supports.
  - Regenerating: `python hardware/relay_case/make_relay_case.py` then
    `python hardware/relay_case/check_fit.py`.
  - Assembly order:
    1. Board stack into the cradle, USB-C down.
    2. Pigtails up to the jacks. LoRa is the left jack seen from the room; Wi-Fi is the right.
    3. Tactile switches on the pillars.
    4. LED into the rim, glued.
    5. Slide switch into its pocket.
    6. Fit the front, then the four M3 screws from the front.
  - Mounting: VHB tape or two suction cups in the keyholes. To open it on the glass, undo the
    four front screws.
  - Parts: the U.FL-to-RP-SMA bulkhead pigtail (10-15 cm), a 2.4 GHz RP-SMA antenna, 4× M3 × 12
    socket- or pan-head screws, and VHB tape or 2 mushroom-head suction cups.
  - Check the RP-SMA nut with calipers against `mc.SMA_NUT`.

- [ ] **Step 2: Fix the spec's parts list.** Change "4× M3 countersunk screws (about 10-12 mm)"
  to "4× M3 × 12 socket- or pan-head screws". Add a note that the heads sit in counterbored
  wells on the front.

- [ ] **Step 3: Run a final check.** Run
  `cd hardware/relay_case && $PY make_relay_case.py && $PY check_fit.py`, and
  `git status --short hardware/remote_case hardware/official_case hardware/case2`. Expected:
  `ALL FITS OK`, and git status shows no changes there.

- [ ] **Step 4: Commit**

```bash
git add docs hardware/relay_case
git commit -m "Docs: relay case files, assembly, parts"
```
