"""Car holder for the LoRa remote: a pocket cradle stuck down with VHB tape.

The remote drops in USB-C end down. A slot through the floor and up the front
wall lets a cable that is already plugged into the remote slip in with it, so
it charges while docked. Rounded edges and the lid's diagonal grooves on the
front, to match the remote.

Run:  pip install trimesh manifold3d numpy
      python make_holder.py           -> holder.stl (print back-plate down, no supports)
"""
import numpy as np
import trimesh
import manifold3d as mf
from pathlib import Path

HERE = Path(__file__).parent

# remote, measured from remote_bottom.stl + remote_lid.stl (mm)
REMOTE_W = 22.8          # across
REMOTE_T = 21.7          # thickness, floor to lid top
CLEAR = 0.6              # per side: slides in without rattling much

WALL = 2.4               # side and front walls
BACK = 3.0               # back plate (VHB side)
FLOOR = 2.4
POCKET_H = 32.0          # how far the remote sits in; buttons and LED stay exposed above
BACK_H = 52.0            # back plate height, more tape area
FRONT_H = 32.0           # front cheeks full pocket height (buttons/LED sit above at ~38 mm)
SLOT_W = 13.0            # cable slot: fits a USB-C plug overmold (~11-12 mm wide)
R = 3.0                  # corner radius, like the remote's
GROOVE_W, GROOVE_D, GROOVE_PITCH = 0.8, 0.6, 4.2   # lid-style diagonal grooves

IN_W = REMOTE_W + 2 * CLEAR
IN_T = REMOTE_T + 2 * CLEAR
OUT_W = IN_W + 2 * WALL
OUT_T = IN_T + BACK + WALL


def rbox(w, d, h, r):
    """Box w (x) by d (y) by h (z) with vertical edges rounded, corner at origin."""
    cs = mf.CrossSection.square([w - 2 * r, d - 2 * r]).translate([r, r]).offset(r, mf.JoinType.Round, 2.0, 32)
    return cs.extrude(h)


def cube(x0, y0, z0, x1, y1, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def build():
    # y = 0 is the back (taped) face, y grows toward the user; z up.
    body = rbox(OUT_W, OUT_T, POCKET_H + FLOOR, R)
    # taller back plate, top corners rounded as seen from the front (x-z plane)
    plate = mf.CrossSection.square([OUT_W - 2 * R, BACK_H - 2 * R]).translate([R, R]).offset(R, mf.JoinType.Round, 2.0, 32)
    back = plate.extrude(BACK).rotate([90, 0, 0]).translate([0, BACK, 0])
    shell = body + back
    # pocket
    shell -= cube(WALL, BACK, FLOOR, WALL + IN_W, BACK + IN_T, BACK_H + 1)
    # front wall lowered to FRONT_H (above it the remote's face is open)
    shell -= cube(WALL, BACK + IN_T - 0.01, FLOOR + FRONT_H, OUT_W - WALL, OUT_T + 1, BACK_H + 1)
    # cable slot: through the floor (front to back of the pocket) and up the front wall
    cx = OUT_W / 2
    shell -= cube(cx - SLOT_W / 2, BACK + 2.0, -1, cx + SLOT_W / 2, OUT_T + 1, FLOOR + FRONT_H + 1)
    # diagonal grooves on the two front cheeks, like the remote's lid
    grooves = mf.Manifold()
    for i in range(-8, 12):
        g = cube(-0.5 * GROOVE_W, -GROOVE_D, -40, 0.5 * GROOVE_W, 0.01, 40)
        g = g.rotate([0, -45, 0]).translate([i * GROOVE_PITCH, OUT_T, FLOOR + FRONT_H / 2])
        grooves += g
    cheeks = (cube(1.2, OUT_T - GROOVE_D - 0.1, FLOOR + 2.5, cx - SLOT_W / 2 - 1.2, OUT_T + 1, FLOOR + FRONT_H - 2.5)
              + cube(cx + SLOT_W / 2 + 1.2, OUT_T - GROOVE_D - 0.1, FLOOR + 2.5, OUT_W - 1.2, OUT_T + 1, FLOOR + FRONT_H - 2.5))
    shell -= grooves ^ cheeks
    return shell


if __name__ == "__main__":
    h = build()
    m = h.to_mesh()
    t = trimesh.Trimesh(m.vert_properties[:, :3], m.tri_verts, process=False)
    t.export(HERE / "holder.stl")
    ext = np.round(t.extents, 1)
    # self-check: remote fits with clearance, slot wider than a USB-C overmold
    assert IN_W > REMOTE_W and IN_T > REMOTE_T and SLOT_W >= 12.0
    assert t.is_watertight, "holder mesh must be printable"
    print("holder", ext, "inner", round(IN_W, 1), "x", round(IN_T, 1), "watertight", t.is_watertight)
