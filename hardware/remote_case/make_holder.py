"""Car holder for the LoRa remote: a pocket cradle stuck down with VHB tape.

The remote drops in USB-C end down. A slot through the floor and up the front
wall lets a cable that is already plugged into the remote slip in with it, so
it charges while docked. It clicks in: two domes on the back plate drop into the
remote's floor recesses and ribs on the front cheeks hold it there. Rounded edges and the lid's diagonal grooves on the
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
REMOTE_W = 24.0          # across: 22.8 + 2 x make_case WALL_ADD (0.6)
REMOTE_T = 21.7          # thickness, floor to lid top
CLEAR = 0.3              # per side (0.6 printed accurately and rattled: Zbotic PETG, 2026-12)

WALL = 2.4               # side and front walls
BACK = 3.0               # back plate (VHB side)
FLOOR = 2.4
POCKET_H = 32.0          # how far the remote sits in; buttons and LED stay exposed above
BACK_H = 52.0            # back plate height, more tape area
FRONT_H = 32.0           # front cheeks full pocket height (buttons/LED sit above at ~38 mm)
SLOT_W = 13.0            # cable slot: fits a USB-C plug overmold (~11-12 mm wide)
R = 3.0                  # corner radius, like the remote's
GROOVE_W, GROOVE_D, GROOVE_PITCH = 0.8, 0.6, 4.2   # lid-style diagonal grooves
# click lock, using the case as ordered: two domes on the back plate drop into the top pair of
# floor recesses (3.2 x 1.2 x 0.6 stadia, make_case EVEN_X[-1] at y 29.97 / 38.45), and a rib on
# each front cheek keeps the remote pressed back onto them.
LOCK_Z = 21.74           # recess centre above the remote's USB end (10.77 - -10.97)
LOCK_DX = 4.24           # recesses at the width centre +/- this
DOME_R, DOME_H = 1.0, 0.5   # sphere cap: 1.73 wide at the plate, sits ~0.3 into the 1.2 slot
RIB_Z = 26.0             # rib height above the floor
RIB_H = 0.42             # rib reach into the pocket: 2*CLEAR - 0.28 seated gap + 0.1 preload.
                         # Tuning knob: too stiff to dock -> sand the ribs / lower this; loose -> raise it

IN_W = REMOTE_W + 2 * CLEAR
IN_T = REMOTE_T + 2 * CLEAR
OUT_W = IN_W + 2 * WALL
OUT_T = IN_T + BACK + WALL


def rbox(w, d, h, r):
    """Box w (x) by d (y) by h (z) with vertical edges rounded, corner at origin."""
    cs = mf.CrossSection.square([w - 2 * r, d - 2 * r]).translate([r, r]).offset(r, mf.JoinType.Round, 2.0, 32)
    return cs.extrude(h)


def rounded_box(x0, y0, z0, x1, y1, z1, r):
    """Box with every edge and corner rounded to r (hull of 8 spheres), like the remote."""
    pts = [mf.Manifold.sphere(r, 48).translate([x, y, z])
           for x in (x0 + r, x1 - r) for y in (y0 + r, y1 - r) for z in (z0 + r, z1 - r)]
    return mf.Manifold.batch_hull(pts)


def rounded_plate(w, t, h, corner_r):
    """Back plate w (x) by t (y) by h (z): front-view corners rounded to corner_r and all
    edges rounded to t/2 (hull of 4 tori), back face flat for the VHB tape."""
    er = t / 2
    ring = mf.Manifold.revolve(mf.CrossSection.circle(er, 32).translate([corner_r - er, 0]), 64)
    ring = ring.rotate([90, 0, 0])               # axis along y
    rings = [ring.translate([x, er, z]) for x in (corner_r, w - corner_r) for z in (corner_r, h - corner_r)]
    return mf.Manifold.batch_hull(rings)


def cube(x0, y0, z0, x1, y1, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def build(lock=True):
    # y = 0 is the back (taped) face, y grows toward the user; z up.
    # all outer edges rounded (bottom included), like the remote
    body = rounded_box(0, 0, 0, OUT_W, OUT_T, POCKET_H + FLOOR, R)
    back = rounded_plate(OUT_W, BACK, BACK_H, R)      # taller plate for more tape area
    # one smooth shape where plate and cradle overlap (no groove where their roundings meet)
    lower = back.trim_by_plane([0, 0, -1], -(POCKET_H + FLOOR - R))
    shell = mf.Manifold.batch_hull([body, lower]) + back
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
    if lock:
        shell += lock_parts()
    return shell


def lock_parts():
    z = FLOOR + LOCK_Z
    domes = [mf.Manifold.sphere(DOME_R, 48).translate([OUT_W / 2 + dx, BACK + DOME_H - DOME_R, z])
             for dx in (-LOCK_DX, LOCK_DX)]
    plate = cube(WALL, 0, z - 2, OUT_W - WALL, BACK, z + 2)      # trims the caps' back halves
    out = (domes[0] + domes[1]) - plate
    # ribs: half-cylinders along x on the cheeks' inner faces, slot-side 2/3 of each cheek (flexes most)
    y = BACK + IN_T
    for xa, xb in ((WALL + 2.0, OUT_W / 2 - SLOT_W / 2), (OUT_W / 2 + SLOT_W / 2, OUT_W - WALL - 2.0)):
        rib = mf.Manifold.cylinder(xb - xa, RIB_H, RIB_H, 48).rotate([0, 90, 0]).translate([xa, y, FLOOR + RIB_Z])
        out += rib - cube(xa - 1, y, FLOOR + RIB_Z - 2, xb + 1, y + 2, FLOOR + RIB_Z + 2)
    return out


if __name__ == "__main__":
    h = build()
    m = h.to_mesh()
    t = trimesh.Trimesh(m.vert_properties[:, :3], m.tri_verts, process=False)
    t.export(HERE / "holder.stl")
    from make_case import print_clean, fix_slivers          # same weld/sliver repair as the case
    print_clean(HERE / "holder.stl")
    fix_slivers(HERE / "holder.stl")
    ext = np.round(t.extents, 1)
    # self-check: remote fits with clearance, slot wider than a USB-C overmold
    assert IN_W > REMOTE_W and IN_T > REMOTE_T and SLOT_W >= 12.0
    assert t.is_watertight, "holder mesh must be printable"
    print("holder", ext, "inner", round(IN_W, 1), "x", round(IN_T, 1), "watertight", t.is_watertight)
