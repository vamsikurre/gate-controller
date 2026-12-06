"""Virtual assembly check for the relay case: run before printing.

Loads relay_front.stl and relay_back.stl (modelled assembled, in the same frame), seats
stand-ins for the real parts and reports any collision (overlap volume) or missing clearance.
Frame: x across (seen from the room), y depth (0 = glass side, D = front), z up.

Run:  python make_relay_case.py && python check_fit.py
"""
import sys
from pathlib import Path
import numpy as np
import trimesh
import manifold3d as mf

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parent / "remote_case"))
import make_case as mc          # noqa: E402
import make_relay_case as rc    # noqa: E402


def load(name):
    t = trimesh.load(HERE / name)
    return mf.Manifold(mf.Mesh(vert_properties=np.asarray(t.vertices, np.float32),
                               tri_verts=np.asarray(t.faces, np.uint32)))


def overlap(a, b):
    return (a ^ b).volume()


def gap(a, b):
    """Smallest distance between two solids that do not overlap (mm)."""
    return a.min_gap(b, 5.0)


def mesh_ok(name, weld):
    """Read the STL the way print services do (see ../remote_case/check_fit.py): returns
    (zero-area triangles, edges not shared by exactly two triangles); both must be 0."""
    t = trimesh.load(HERE / name, process=False)
    v = np.asarray(t.vertices, np.float32)
    _, inv = np.unique(np.round(v / weld) if weld else v, axis=0, return_inverse=True)
    f = inv.ravel()[t.faces]
    p = v.astype(float)[t.faces]
    zero = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) < 2e-6
    zero |= (f[:, 0] == f[:, 1]) | (f[:, 1] == f[:, 2]) | (f[:, 0] == f[:, 2])
    degen = int(zero.sum())
    f = f[~zero]
    _, uses = np.unique(np.sort(np.vstack([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), axis=1),
                        axis=0, return_counts=True)
    return degen, int((uses != 2).sum())


def box(x0, y0, z0, x1, y1, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def main():
    ok = True

    def report(name, coll, clear=None, need=0.0):
        nonlocal ok
        bad = coll > 0.01 or (clear is not None and clear < need)
        ok &= not bad
        c = "" if clear is None else f", clearance {clear:.2f} mm"
        print(f"{'FAIL' if bad else 'ok  '}  {name}: overlap {coll:.3f} mm3{c}")

    def check(name, cond, detail=""):
        nonlocal ok
        ok &= bool(cond)
        print(f"{'ok  ' if cond else 'FAIL'}  {name} {detail}")

    for n in ("relay_front.stl", "relay_back.stl"):
        for w in (0, 1e-3):
            r = mesh_ok(n, w)
            check(f"{n} printable (weld {w})", r == (0, 0), str(r))
    front, back = load("relay_front.stl"), load("relay_back.stl")

    # --- Task 1: box, back plate, corner screws
    report("front vs back", overlap(front, back))
    fb, bb = np.array(front.bounding_box()), np.array(back.bounding_box())
    want = np.array([-rc.W / 2, rc.BACK_T, 0, rc.W / 2, rc.D, rc.H])
    check("front extents", np.allclose(fb, want, atol=0.05), str(np.round(fb, 2)))
    check("back sits behind, inside the outline",
          abs(bb[1]) < 0.05 and bb[0] >= -rc.W / 2 - 0.05 and bb[3] <= rc.W / 2 + 0.05
          and bb[2] >= -0.05 and bb[5] <= rc.H + 0.05, str(np.round(bb, 2)))
    for x, z in rc.SCREW_XZ:
        screw = rc.ycyl(3.0, rc.WELL_FLOOR_Y - rc.SCREW_L, rc.WELL_FLOOR_Y, x, z)
        head = rc.ycyl(rc.SCREW_HEAD_D, rc.WELL_FLOOR_Y, rc.WELL_FLOOR_Y + 3.0, x, z)
        report(f"screw ({x:+.0f},{z:.0f}) through front", overlap(screw, front))
        check(f"screw ({x:+.0f},{z:.0f}) bites the back boss", overlap(screw, back) > 0.5,
              f"{overlap(screw, back):.2f} mm3")
        report(f"screw head ({x:+.0f},{z:.0f}) in its well", overlap(head, front))

    # --- Task 2: board stack in its cradle, USB-C plug through the bottom
    stack = box(*rc.STACK_BOX)
    report("board stack vs front", overlap(stack, front))
    report("board stack vs back", overlap(stack, back))
    check("board stack held by the cradle", gap(stack, back) <= 0.3, f"gap {gap(stack, back):.2f}")
    sx, sy = rc.STACK_X, rc.USB_Y
    plug = (box(sx - 6.0, sy - 3.25, -10.0, sx + 6.0, sy + 3.25, rc.STACK_Z0)          # overmold
            + box(sx - 4.2, sy - 1.3, rc.STACK_Z0, sx + 4.2, sy + 1.3, rc.STACK_Z0 + 6.6))  # tongue
    report("USB-C plug vs front", overlap(plug, front))
    report("USB-C plug vs back", overlap(plug, back))
    s = rc.STACK_BOX
    ufl = box(s[0], s[4], s[5] - 8.0, s[3], s[4] + rc.UFL_KEEP, s[5])
    report("U.FL keep-out vs front", overlap(ufl, front))
    report("U.FL keep-out vs back", overlap(ufl, back))

    # --- Task 3: antenna jacks on the top face
    check("antennas >= 30 mm apart", abs(rc.JACK_X[1] - rc.JACK_X[0]) >= 30.0)
    top_in = rc.H - rc.JACK_WALL

    def zcyl(d, z0, z1, x, y):
        return mf.Manifold.cylinder(z1 - z0, d / 2, d / 2, 48).translate([x, y, z0])

    def hexa(af, z0, z1, x, y):     # flats parallel to y (perpendicular to x)
        return (mf.CrossSection.circle(af / np.sqrt(3), 6).rotate(0)
                .extrude(z1 - z0).translate([x, y, z0]))

    for name, x in zip(("LoRa", "Wi-Fi"), rc.JACK_X):
        y = rc.JACK_Y
        body = hexa(mc.SMA_NUT - 0.07, top_in - mc.SMA_HEX_T, top_in, x, y) + zcyl(6.35, top_in - 0.01, rc.H + 0.01, x, y)
        report(f"{name} jack body vs front", overlap(body, front))
        report(f"{name} jack body vs back", overlap(body, back))
        nut = zcyl(mc.SMA_WASHER_D, rc.H, rc.H + mc.SMA_WASHERS + mc.SMA_NUT_T, x, y)
        span = zcyl(14.0, rc.H + mc.SMA_WASHERS + mc.SMA_NUT_T, rc.H + mc.SMA_WASHERS + mc.SMA_NUT_T + 4.0, x, y)
        report(f"{name} washers + nut on the top face", overlap(nut, front))
        report(f"{name} spanner room", overlap(span, front))
        slot = rc.jack_slot(x)
        for sx, sz in rc.SCREW_XZ:
            if sz > rc.H / 2:
                well = rc.ycyl(rc.SCREW_D, rc.SEAM_Y - 1, rc.D + 1, sx, sz) + rc.ycyl(rc.WELL_D, rc.WELL_FLOOR_Y, rc.D + 1, sx, sz)
                check(f"{name} hex slot clear of screw ({sx:+.0f},{sz:.0f})", gap(slot, well) >= 1.2, f"{gap(slot, well):.2f}")
        check(f"{name} hex slot keeps the jack from turning", overlap(hexa(mc.SMA_NUT - 0.07, top_in - mc.SMA_HEX_T, top_in, x, y).rotate([0, 0, 0]), front) < 0.01
              and overlap(hexa(mc.SMA_NUT - 0.07, top_in - mc.SMA_HEX_T, top_in, 0, 0).rotate([0, 0, 30]).translate([x, y, 0]), front) > 1.0)

    print("ALL FITS OK" if ok else "FIT PROBLEMS")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
