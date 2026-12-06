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
    plug = (box(sx - 6.0, sy - 3.5, -10.0, sx + 6.0, sy + 3.5, rc.STACK_Z0)            # overmold 12 x 7
            + box(sx - 4.2, sy - 1.3, rc.STACK_Z0, sx + 4.2, sy + 1.3, rc.STACK_Z0 + 6.6))  # tongue
    report("USB-C plug vs front", overlap(plug, front), gap(front, plug), 0.5)   # USB_Y is from a drawing: keep margin
    report("USB-C plug vs back", overlap(plug, back))
    s = rc.STACK_BOX
    ufl = box(s[0], s[4], s[5] - 8.0, s[3], s[4] + rc.UFL_KEEP, s[5])
    report("U.FL keep-out vs front", overlap(ufl, front))
    report("U.FL keep-out vs back", overlap(ufl, back))
    # Wi-Fi pigtail's U.FL plug on the XIAO (component side, under the Wio) near the stack's top
    # end: mated plug + cable up to 2.5 above the XIAO PCB, cable leaving over the top end
    ufl_x = box(s[0], rc.STACK_Y0 + 1.0, s[5] - 6.0, s[3], rc.STACK_Y0 + 1.0 + 2.5, s[5] + 3.0)   # cable turns sideways under the pillars
    report("Wi-Fi U.FL plug + cable vs back (stop tab)", overlap(ufl_x, back))
    report("Wi-Fi U.FL plug + cable vs front", overlap(ufl_x, front))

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

    # --- Task 4: buttons, LED, slide switch (same parts and clearances as the remote)
    t_front = trimesh.load(HERE / "relay_front.stl")
    face_in = rc.D - rc.CTRL_T
    capm = trimesh.load(HERE.parent / "remote_case" / "button_cap.stl")
    cap = mf.Manifold(mf.Mesh(vert_properties=np.asarray(capm.vertices, np.float32),
                              tri_verts=np.asarray(capm.faces, np.uint32))).rotate([-90, 0, 0])   # stem along +y
    cap = cap.translate([0, -cap.bounding_box()[1], 0])                                         # flange face at y = 0
    for name, z in zip(("CLOSE", "OPEN"), rc.BTN_Z):
        loc, _, _ = t_front.ray.intersects_location([[mc.CAP_HOLE / 2 + 0.6, 50, z]], [[0, -1.0, 0]])
        ys = sorted(loc[:, 1], reverse=True)
        check(f"{name}: front wall at the cap is {rc.CTRL_T} thick", len(ys) >= 2 and abs(ys[0] - ys[1] - rc.CTRL_T) < 0.01,
              str(np.round(ys[:2], 3)))
        seated = cap.translate([0, face_in - mc.CAP_FLANGE_T, z])
        check(f"{name}: cap sticks out {mc.CAP_PROUD}", abs(seated.bounding_box()[4] - rc.D - mc.CAP_PROUD) < 0.05,
              f"{seated.bounding_box()[4] - rc.D:.2f}")
        c = seated.translate([0, -0.3, 0])                                   # 0.3 back: measures the sides
        report(f"{name}: cap in its hole (side clearance)", overlap(front, c), gap(front, c), 0.15)
        sw_top = face_in - mc.CAP_FLANGE_T - 0.2                             # actuator top under the cap
        tact = box(-3, sw_top - mc.SWITCH_H + 0.05, z - 3, 3, sw_top, z + 3)  # resting on the pillar
        report(f"{name}: 6x6x5 switch on its pillar vs back", overlap(back, tact))
        check(f"{name}: switch sits on the pillar", gap(back, tact) < 0.1, f"{gap(back, tact):.2f}")
        report(f"{name}: switch vs front", overlap(front, tact), gap(front, tact), 0.1)
        check(f"{name}: 0.2 free travel before the click", abs(gap(tact, seated) - 0.2) < 0.01, f"{gap(tact, seated):.3f}")
    led = box(-2.5, face_in - 1.6 - 0.3, rc.LED_Z - 2.5, 2.5, face_in - 0.3, rc.LED_Z + 2.5)   # 0.3 back: measures the rim
    report("5050 LED in its rim (sides)", overlap(front, led), gap(front, led), 0.1)
    report("5050 LED vs back", overlap(back, led), gap(back, led), 0.3)
    # SS-12D00 on the +x wall: remote x (along the wall) -> z, remote y (outwards) -> x, remote z -> y
    xi, sz, sy = rc.SW_X_IN, rc.SW_Z, rc.SW_Y
    body = box(xi - mc.SW_BODY_D, sy - mc.SW_BODY_H / 2, sz - mc.SW_BODY_L / 2, xi - 0.3, sy + mc.SW_BODY_H / 2, sz + mc.SW_BODY_L / 2)
    report("SS-12D00 body in its pocket", overlap(front, body), gap(front, body), 0.1)
    check("SS-12D00 pocket locates the body (0.3 shift hits a pocket wall)",
          all(overlap(front, body.translate(v)) > 0 for v in ([0, 0, 0.3], [0, 0, -0.3], [0, 0.3, 0], [0, -0.3, 0])))
    for pos in (-1, 1):
        lever = box(xi - 0.01, sy - 0.75, sz + pos * 1.0 - 0.75, xi + 3.0, sy + 0.75, sz + pos * 1.0 + 0.75)
        report(f"slide lever (position {pos:+d}) through slot", overlap(front, lever), gap(front, lever), 0.1)
    check("slide lever ~2.2 proud of the wall at the slot (as on the remote)", 3.17 - rc.SW_FACE_T >= 2.1, "")
    under = box(xi - mc.SW_BODY_D + 0.1, sy + mc.SW_BODY_H / 2 + mc.SW_CLEAR + mc.SW_WALL + 0.1, sz - 4.0,
                xi - 0.1, rc.D - rc.FRONT_T - 0.1, sz + 4.0)
    check("SS-12D00 pocket block reaches the front wall (no support when printed face down)",
          abs(overlap(front, under) - under.volume()) < 0.01, f"{overlap(front, under):.1f} of {under.volume():.1f}")
    path = box(xi - mc.SW_BODY_D - 10, sy - mc.SW_BODY_H / 2, sz - mc.SW_BODY_L / 2, xi - 0.3, sy + mc.SW_BODY_H / 2, sz + mc.SW_BODY_L / 2)
    report("SS-12D00 slides into its pocket (path from the cavity)", overlap(front, path) + overlap(back, path), gap(front, path), 0.1)

    # --- Task 5: fins, label, window mounting
    for kz in rc.KEY_Z:
        for z, where in ((kz, "entry"), (kz + rc.KEY_SLOT_L, "hanging")):   # case drops: the head ends up higher in it
            head = rc.ycyl(6.0, rc.BACK_T - 1.5, rc.BACK_T - 1.5 + 1.2, 0, z) + rc.ycyl(3.0, -1.0, rc.BACK_T - 1.5, 0, z)
            report(f"suction-cup head in keyhole z={kz:.0f} ({where}) vs back", overlap(head, back))
            report(f"suction-cup head in keyhole z={kz:.0f} ({where}) vs front", overlap(head, front))
            report(f"suction-cup head in keyhole z={kz:.0f} ({where}) vs board stack", overlap(head, stack))
        hang = rc.ycyl(6.0, -1.0, rc.BACK_T - 1.5 - 0.05, 0, kz + rc.KEY_SLOT_L)
        check(f"keyhole z={kz:.0f} holds the head when hanging", overlap(hang, back) > 1.0, f"{overlap(hang, back):.1f}")
    vhb = mf.CrossSection.square([40.0, 40.0]).translate([-20.0, 4.0]).area()
    sec = (back ^ box(-20, 0.0, 4, 20, 0.1, 44)).volume() / 0.1
    check("VHB area on the back face is solid and flat (x +/-20, z 4..44)", abs(sec - vhb) < 0.01 * vhb, f"{sec:.1f} of {vhb:.1f}")
    for x, z in rc.SCREW_XZ:
        well = rc.ycyl(rc.WELL_D - 0.1, rc.WELL_FLOOR_Y + 0.05, rc.D + 5, x, z)
        report(f"screw ({x:+.0f},{z:.0f}) reachable from the front", overlap(well, front) + overlap(well, back))
    check("front face is one flat plane (prints face down)", abs(front.bounding_box()[4] - rc.D) < 1e-6)
    for sgn in (-1, 1):
        x0, x1 = sorted((sgn * rc.FIN_X[0], sgn * rc.FIN_X[1]))
        probe = box(x0, rc.D - 0.6, 40, x1, rc.D - 0.01, 41) - front
        check(f"fins on the {'left' if sgn < 0 else 'right'}: >= 3 grooves", len(probe.decompose()) >= 3, str(len(probe.decompose())))
    check("fin grooves leave >= 1.6 of front wall", rc.FRONT_T - rc.FIN_GROOVE[1] >= 1.6)

    print("ALL FITS OK" if ok else "FIT PROBLEMS")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
