"""Virtual assembly check for the printed parts: run before ordering prints.

Seats the lid on the tub, a button cap in its hole, the SS-12D00 switch body in
its pocket, a 6x6x5 tactile switch on its pillar, and the assembled remote in the
car holder, and reports any collision (overlap volume) and the clearances.

Run:  python make_case.py && python make_holder.py && python check_fit.py
"""
from pathlib import Path
import numpy as np
import trimesh
import manifold3d as mf
import make_case as mc
import make_holder as mh

HERE = Path(__file__).parent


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
    """Read the STL the way print services do: merge identical (weld=0) or nearby vertices, drop
    zero-area triangles, then count them and the edges not shared by exactly two triangles.
    Both must be zero."""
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

    tub, lid, cap = load("remote_bottom.stl"), load("remote_lid.stl"), load("button_cap.stl")
    lid_seated = lid.translate([0, mc.BOT_CY - mc.LID_CY, 0])
    # The original Thingiverse lid already sits 0.04 mm into the rim and touches two small
    # spots: every overlap piece must be either that kind of contact (< 0.06 mm thick) or
    # one the original design has too. Anything else is a collision we introduced.
    orig = (mc.to_mf(mc.raised(trimesh.load(mc.BOTTOM)))
            ^ mc.to_mf(mc.raised(trimesh.load(mc.LID))).translate([0, mc.BOT_CY - mc.LID_CY, 0]))
    orig_boxes = [np.array(p.bounding_box()) for p in orig.decompose()]
    new_pieces = []
    for piece in (tub ^ lid_seated).decompose():
        b = np.array(piece.bounding_box())
        thin = min(b[3:] - b[:3]) < 0.06
        shifted = b.copy()
        if b[0] > mc.CUT_X:
            shifted[[0, 3]] -= mc.SPACER
        known = any(np.allclose(shifted, o, atol=0.05) for o in orig_boxes)
        if not (thin or known):
            new_pieces.append((np.round(b, 2).tolist(), round(piece.volume(), 4)))
    for nb in new_pieces:
        print("      new lid/tub collision:", nb)
    report("lid seated on tub: no collision beyond the original design's contact",
           sum(v for _, v in new_pieces))

    for dy in (-mc.BTN_DY, mc.BTN_DY):
        x, y = mc.CUT_X + mc.BTN_X, mc.BOT_CY + dy
        c = cap.translate([x, y, mc.LID_UNDER - mc.CAP_FLANGE_T - 0.3])    # 0.3 below: measures the sides
        report(f"button cap at y={y:.1f} in its lid hole (side clearance)", overlap(lid_seated, c), gap(lid_seated, c), 0.15)
        sw_top = mc.LID_UNDER - mc.CAP_FLANGE_T - 0.2                      # actuator top under the cap
        tact = box(x - 3, y - 3, sw_top - mc.SWITCH_H + 0.05, x + 3, y + 3, sw_top)   # resting on the pillar
        report(f"6x6x5 switch on pillar y={y:.1f} vs tub", overlap(tub, tact), gap(tub, tact))
        report(f"6x6x5 switch y={y:.1f} vs lid", overlap(lid_seated, tact), gap(lid_seated, tact))

    lx, ly, h = mc.CUT_X + mc.LED_X, mc.BOT_CY, 1.6
    led = box(lx - 2.5, ly - 2.5, mc.LID_UNDER - h - 0.3, lx + 2.5, ly + 2.5, mc.LID_UNDER - 0.3)   # 0.3 below: measures the rim sides
    report("5050 LED in its lid rim (sides)", overlap(lid_seated, led), gap(lid_seated, led), 0.1)
    report("5050 LED vs tub", overlap(tub, led), gap(tub, led), 0.3)

    batt = box(mc.BATT_X0, mc.BOT_CY - mc.BATT_W / 2, mc.BATT_Z0,
               mc.BATT_X0 + mc.BATT_L, mc.BOT_CY + mc.BATT_W / 2, mc.BATT_Z0 + mc.BATT_H)
    r = 2.0                                                                # XIAO's rounded corners
    stack = (mf.CrossSection.square([mc.STACK_L - 2 * r, mc.STACK_W - 2 * r]).offset(r, mf.JoinType.Round, 2.0, 32)
             .extrude(mc.STACK_H - 0.02).translate([-8.9 + r, mc.BOT_CY - mc.STACK_W / 2 + r, mc.FLOOR_Z + 0.02]))
    report("board stack resting on the floor", overlap(tub, stack))
    report("board stack vs tub walls and battery post", overlap(tub, stack.translate([0, 0, 0.3])),
           gap(tub, stack.translate([0, 0, 0.3])), 0.05)   # located end wall..post: 0.29 play in all
    report("board stack vs battery", overlap(stack, batt), gap(stack, batt), 0.2)
    report("battery resting on the post", overlap(tub, batt))
    sides = batt.translate([0, 0, 0.5])                                    # lifted: measures walls / pillars, not the post
    report("battery vs tub walls and pillars", overlap(tub, sides), gap(tub, sides), 0.3)
    report("battery vs lid", overlap(lid_seated, batt), gap(lid_seated, batt), 0.3)

    sx = mc.CUT_X + mc.SW_X
    y_in = mc.TUB_IN_Y[1]
    body = box(sx - mc.SW_BODY_L / 2, y_in - mc.SW_BODY_D, mc.SLOT_Z - mc.SW_BODY_H / 2,
               sx + mc.SW_BODY_L / 2, y_in - 0.3, mc.SLOT_Z + mc.SW_BODY_H / 2)   # 0.3 off the wall: measures the pocket sides
    lever_l = 1.5
    for pos in (-1, 1):                                                    # both switch positions
        lever = box(sx + pos * 1.0 - lever_l / 2, y_in - 0.01, -lever_l / 2,
                    sx + pos * 1.0 + lever_l / 2, y_in + 3.0, lever_l / 2)
        report(f"slide lever (position {pos:+d}) through slot", overlap(tub, lever), gap(tub, lever), 0.1)
    report("SS-12D00 body in its pocket", overlap(tub, body), gap(tub, body), 0.1)
    # it goes in from the cavity side, lever first: the whole path (body + 4 mm pins) must be clear
    # (first prints: the OPEN pillar stood 1.5 mm into it)
    path = box(sx - mc.SW_BODY_L / 2, y_in - mc.SW_BODY_D - 10, mc.SLOT_Z - mc.SW_BODY_H / 2,
               sx + mc.SW_BODY_L / 2, y_in - 0.3, mc.SLOT_Z + mc.SW_BODY_H / 2)
    report("SS-12D00 slides into its pocket (path from the cavity)", overlap(tub, path), gap(tub, path), 0.1)

    # SMA jack: body hex inside in its slot (flats against the slot sides); outside: washers + nut
    wall_in, wall_out = mc.SMA_WALL_IN + mc.SPACER, mc.SMA_WALL_IN + mc.SPACER + 2.0
    def hexa(t):
        return mf.CrossSection.circle(mc.SMA_NUT / 3 ** 0.5, 6).extrude(t).rotate([0, 90, 0])
    washer = mf.Manifold.cylinder(mc.SMA_WASHERS, mc.SMA_WASHER_D / 2, mc.SMA_WASHER_D / 2, 64).rotate([0, 90, 0])
    for name, part, x0 in (("body hex", hexa(mc.SMA_HEX_T), wall_in - mc.SMA_HEX_T - 0.05),
                           ("washers", washer, wall_out + 0.05),
                           ("outer nut", hexa(mc.SMA_NUT_T), wall_out + 0.05 + mc.SMA_WASHERS)):
        p = part.translate([x0, mc.SMA_Y, mc.SMA_Z])
        report(f"SMA {name} vs tub", overlap(tub, p), gap(tub, p), 0.04)
        report(f"SMA {name} vs lid", overlap(lid_seated, p), gap(lid_seated, p), 0.3)
    print(f"      SMA thread used by wall + washers + nut: {2.0 + mc.SMA_WASHERS + mc.SMA_NUT_T:.2f} mm")

    # assembled remote standing USB-end down in the holder, floor against the back plate, lid to the front
    remote = tub + lid_seated
    rb = remote.bounding_box()                                             # (xmin, ymin, zmin, xmax, ymax, zmax)
    stood = remote.translate([-rb[0], -rb[1], -rb[2]]).rotate([0, -90, 0])   # remote x (length, USB end low) -> up
    sb = stood.bounding_box()
    # now: x = minus remote thickness, y = width, z = length. -90 about z: floor -> y min (back plate)
    stood = stood.translate([-sb[0], -sb[1], -sb[2]]).rotate([0, 0, -90])
    sb = stood.bounding_box()
    stood = stood.translate([mh.OUT_W / 2 - (sb[0] + sb[3]) / 2, mh.BACK - sb[1], mh.FLOOR - sb[2]])  # centred, on the floor, touching the plate
    sb = stood.bounding_box()
    print(f"      remote in holder: width {sb[3]-sb[0]:.1f} (pocket {mh.IN_W:.1f}), "
          f"thickness {sb[4]-sb[1]:.1f} (pocket {mh.IN_T:.1f})")
    plain = mh.build(lock=False)
    side = stood.translate([0, mh.CLEAR, 1.0])                               # lifted 1 mm, centred: measures the sides
    report("remote in car holder (side clearances)", overlap(plain, side), gap(plain, side), 0.25)

    # click lock: how far off the back plate the remote sits seated (domes in the floor recesses)
    # and while sliding in (domes on the flat between recesses), and the front ribs' squeeze
    parts = mh.lock_parts().decompose()
    domes = [q for q in parts if q.bounding_box()[4] < mh.BACK + 1]
    ribs = [q for q in parts if q.bounding_box()[4] >= mh.BACK + 1]
    backing = plain + domes[0] + domes[1]

    def standoff(lift):
        lo, hi = 0.0, 1.0                                                  # bisect: first offset with no overlap
        for _ in range(20):
            mid = (lo + hi) / 2
            lo, hi = (lo, mid) if overlap(backing, stood.translate([0, mid, lift])) < 1e-4 else (mid, hi)
        return hi
    seat, ride = standoff(0.0), standoff(2.0)                              # +2.0: between the top two recesses
    front = sb[4] + seat                                                   # seated lid face
    preload = front - ribs[0].bounding_box()[1]
    print(f"      lock: seated {seat:.2f} off the plate, sliding {ride:.2f}: catch {ride - seat:.2f} mm; "
          f"rib squeeze seated {preload:.2f}, passing the catch {preload + ride - seat:.2f} mm")
    report("lock catch depth (domes in recesses)", 0.0, ride - seat, 0.15)
    report("lock rib preload (holds the remote back, still dockable)", 0.0 if 0 <= preload <= 0.3 else 1.0)
    report("ribs vs remote's buttons / sides (no overlap except the squeeze)",
           overlap(ribs[0] + ribs[1], stood.translate([0, seat - preload - 0.01, 0])))

    for name in ("remote_bottom.stl", "remote_lid.stl", "button_cap.stl", "holder.stl"):
        for weld in (0, 1e-4, 1e-3):
            degen, bad = mesh_ok(name, weld)
            ok &= degen == 0 and bad == 0
            print(f"{'ok  ' if degen == bad == 0 else 'FAIL'}  {name} manifold when welded at {weld} mm: "
                  f"{bad} bad edges, {degen} collapsed triangles")

    print("\nALL FITS OK" if ok else "\nFIT PROBLEMS ABOVE")
    return ok


if __name__ == "__main__":
    raise SystemExit(0 if main() else 1)
