# Ideas

Parked ideas, not planned yet. Each one says why it might be worth doing and how to start.

## Camera check of gate position (0-100 openness)

*Parked 2026-12-06.*

**What:** use the gate cameras' snapshots to double-check what the limit switches report
(closed, open, partial) and give a 0-100 number for how open each gate is. The limit
switches stay in charge. The camera only confirms them, and a disagreement shows up as a warning.

**Why:** the controllers only know the end switches. Anywhere between them is just
"partial". The front gate's switches also release about 0.5 s after the gate arrives. A camera
number would be the only real position between the ends.

**What the cameras see** (snapshot URL and cameras: see the live-test scripts in
`firmware/test_live/`):
- Front, 192.168.2.11: sliding gate seen head-on; the panel's edge moves almost straight
  across the picture. A good view for a percentage.
- Back, 192.168.2.156: sliding gate along the right wall, seen at a steep angle in the
  top-right corner. Perspective squeezes the far end, and parked cars can hide the lower
  part, so measure along the top rail.

**How:**
1. Calibrate once per gate: mark a thin strip along the top rail. Save it fully closed,
   fully open and at one known middle point, such as the partial stop. The middle point
   corrects for perspective.
2. On each snapshot, find the single point along the strip where it changes from gate to
   background, and turn that into a percentage using the calibration.
3. Report "unknown" when there is no clean change point, for example at night or when
   something is in the way. Night may need its own infrared references.
4. Check a few seconds after a move ends and compare with the switches: agrees, disagrees
   or unknown.

**Expected accuracy:** about ±5% front, ±10% back (coarser at the far end).

**Where it runs:** on the relay (ESP32-S3) or a PC. Never on the gate controllers: their
IRAM is about 99.6% full and they have no PSRAM, and a stuck camera must never stall the
motor code. Snapshots are 1080p even with `subtype=1` (about 190-250 KB), so decode a
scaled-down copy.

**First step:** a Python prototype on the PC. Open and close each gate once to record the
references, then let it log its verdict next to the switch status for a few days (day,
night, rain) to see whether it holds up.
