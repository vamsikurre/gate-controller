"""Stretch the Thingiverse XIAO case (../case2, thing:7192889) for the LoRa gate remote.

Cuts both shells at a straight section, inserts SPACER mm, and puts the remote's
controls in the new section:
  lid:    2 button holes (OPEN, CLOSE) + LED window
  lid:    the source's button hole and light hole (over the battery) filled, the two
          diagonal lines they broke run straight through
  bottom:  floor vents sealed (pattern kept as a shallow recess, extended over the
           old pin-header slits)
  bottom: 2 pillars the tactile switches sit on, slide-switch slot in the side wall
Also writes button_cap.stl (print 2): a flanged plunger that rides in the lid hole.

Run:  pip install trimesh manifold3d shapely mapbox_earcut numpy pymeshlab
      python make_case.py
Measure your real parts with calipers and edit the numbers below, then re-run.
"""
import numpy as np, trimesh, manifold3d as mf
from shapely.geometry import LineString, Polygon
from shapely.geometry.polygon import orient
from shapely.ops import unary_union
from pathlib import Path

HERE = Path(__file__).parent
SRC = HERE.parent / "case2"
BOTTOM = SRC / "seeed-xiao-esp32-s3-micro-case-with-battery-bottomV7_repaired.stl"
LID = SRC / "lid_repaired_manifold.stl"   # made by repair_lid.py (source lid is not a valid solid)

# ---- tunables (mm) -----------------------------------------------------------
CUT_X = 22.5          # straight section of both shells (checked: constant 21..24)
SPACER = 20.0         # added length
BTN_X = 6.5           # button row, measured from CUT_X (pillars clear the battery's end by 0.5)
BTN_DY = 5.0          # buttons at centre +/- this (flange must clear lid lips at ~+/-9.4)
LED_X = 14.0          # LED window, from CUT_X
SW_X = 15.5           # slide switch slot centre, from CUT_X (14 put the OPEN pillar in the switch's way in)
# battery (measured 2026-11-25: 702030 with protection board): rides on top of the board
# stack and the source's post (raised to match), USB end just clear of the rounded inner corners
BATT_L, BATT_W, BATT_H = 30.5, 19.5, 6.89
# board stack (measured 2026-11-26): XIAO underside to top of the Wio-SX1262, headers clipped
STACK_L, STACK_W, STACK_H = 21.45, 17.8, 9.33
# Height is fine (battery top ~9.8, lid plate 11), but the battery (19.5) is wider than the
# gap between the lid lip's sides (18.84): the lip is cut back from below over the battery.
# If a taller stack ever needs it: RAISE moves everything above RAISE_Z (tub walls, lid
# lip, lid USB-end plug) up; below it (floor, USB-C opening, SMA, switch slot) is unchanged.
RAISE_Z, RAISE = 3.0, 0.0
# parts -- ASSUMED from common listings; measure and fix:
SWITCH_H = 5.0        # tactile switch height incl. actuator (6x6x5, Robu SKU 618182; measured 6.02 x 4.98)
CAP_HOLE = 6.4        # lid hole for the cap stem
CAP_STEM = 6.0        # cap stem diameter (key-fob size)
CAP_FLANGE = 7.5      # cap flange diameter (keeps it captive)
CAP_FLANGE_T = 1.0
CAP_PROUD = 1.2       # how far the cap sticks out above the lid
LED_HOLE = 3.0        # LED window (fill with hot glue = diffuser)
LED_POCKET, LED_RIM_T, LED_RIM_H = 5.3, 0.8, 1.2   # rim under the lid centring the 5050 LED (5.0 sq x 1.6) over the window
SLOT_L, SLOT_H = 4.5, 2.2   # slide switch slot (lever 1.5 + 2 travel + clearance)
SLOT_Z = 0.0
PILLAR = 8.0          # square pillar under each switch
RIB_TOP = -2.5        # switch-side pillar tied to its side wall from the floor up to here: stiffer corner, and the
                      # ~12 mm of wall above stays free to flex for the lid snap (full height would lock it)
TACT_POCKET, TACT_RIM = 6.3, 0.8   # pillar-top rim locating the 6x6 switch (first prints: it slid around)
TACT_LEG_W = 1.6                   # rim notches for the legs (at +/-2.25 on the x-facing sides) and wires
# SS-12D00 slide switch, measured: body 8.63 (x) x 3.73 (z) x 3.93 deep, lever tip 7.10 from
# the pin side (3.17 out of the body: ~2.2 through the 1 mm wall); lever 1.5 sq, 2.0 travel (datasheet)
SW_BODY_L, SW_BODY_H, SW_BODY_D = 8.63, 3.73, 3.93
SW_CLEAR, SW_WALL = 0.15, 1.0
# Side walls: the source's are 1.0 mm (0.6 behind the snap groove). Grown outward by WALL_ADD
# (lid plate widened to match) so nothing inside moves; ends, floor and lid top stay as they
# were (USB-C plug depth, SMA thread, floor recesses the holder clicks into).
WALL_ADD = 0.6           # 1.0 -> 1.6 mm: 4 lines at 0.4
SIDE_X = (-8.0, 43.5)    # thickened run: past the USB-end lid plug, short of the antenna-end lid tongue (from x 44.5)
SIDE_RAMP = 5.0          # back to the old face over this length at each end
SW_RECESS = 1.5          # thick wall cut back to the old face this far around the switch slot: lever stays ~2.2 proud
# lid snap: bump on each side of the lid lip, groove in the tub wall (in the stretched section)
SNAP_X = CUT_X + SPACER / 2      # centred in the new section
SNAP_LEN = 14.0          # was 8: first prints (Zbotic PETG) had no felt click; x 25.5..39.5 clears the lip relief (< 25)
SNAP_Z = 9.3 + RAISE             # lip spans z 8..11 (+RAISE) when seated
CORNER_X = 50.5         # antenna-end corner joint (stretched frame): x beyond this
CORNER_FOOT_Z = 1.5      # end-wall footprint taken here (full wall, below the notch, above the SMA hole)
CORNER_CUT_Z = 6.5       # lid cut flat here over that footprint (its outer edge reached 5.5-6.0)
CORNER_GAP = 0.15        # grown wall stops this far under the lid
BUMP_R, BUMP_OUT = 0.5, 0.55     # bump radius / how far it stands proud of the lip (0.45 printed too soft)
GROOVE_R = 0.6                   # groove centre 0.2 mm inside the cavity -> 0.4 deep, 0.6 wall left
CRUSH_X = (9.0,)                 # crush ribs on the lid lip, from SNAP_X: take up the ~0.2 mm side play (the lip is relieved for x < 25)
CRUSH_W, CRUSH_OUT = 0.8, 0.22   # rib width (x) / proud of the lip: touches the wall (lip-wall gap 0.18-0.23)
# the source lid's button hole and light hole sit over the battery: filled, and the two
# diagonal grooves they broke cut straight through (lid frame, measured from the source)
PLUG_SQ = (-2.93, -2.96, 1.17, 1.12)     # 3.3 sq hole (x -2.53..0.77) + top chamfer + margin
PLUG_LED = (-0.298, -5.233, 1.7)         # d 2.0 hole, top chamfer d ~2.9: x, y, fill radius
LINE_C = (-5.531, -2.104)              # the broken lines, x + y = c (others: -8.959, -12.386, -15.814)
LINE_R = 0.3                             # 0.6 wide, round ends
LINE_END = (-7.906, -9.314)            # every line's rounded end touches x = this[0], y = this[1]
GROOVE_IN = 0.2
LID_LIP_Y = (-11.13, 9.295)      # measured: lid lip outer faces (lid frame)
TUB_IN_Y = (23.792, 44.628)      # measured: tub inner wall faces
# lanyard / key-ring lug on the antenna end's angled face (source frame, before the stretch):
# face runs from (34.17, 31.0) to (27.0, 45.6) at floor level; lug sits flat on the print bed
LUG_FACE = ((34.17, 31.0), (27.0, 45.6))
LUG_W, LUG_OUT, LUG_T = 9.0, 9.0, 4.0     # width along the face, reach beyond it, thickness
LUG_HOLE_OUT = 4.5                          # hole centre from the face: >= 1.5 mm solid between hole and wall
LUG_HOLE = 4.0                              # key-ring wire / lanyard cord
LUG_PAD = 3.0                               # inner pad behind the wall (strength), mm deep
LUG_CHAMFER = 0.6
# Engraved markings. OPEN is the button nearer the slide switch (+y), wire D0 to it.
MARK_LID_D = 0.4         # lid symbols depth (2 layers; 1.6 of the 2.0 plate left)
MARK_WALL_D = 0.3        # side-wall letters depth (>= 1.0 of the wall left, also on the ramp)
DOOR_W, DOOR_H = 2.8, 3.6   # each triangle of the lift-door symbols (open <|>, close >|<)
DOOR_X = BTN_X - CAP_HOLE / 2 - 0.8 - DOOR_H / 2   # under each button, towards the USB end
SW_MARK_H = 2.8          # F / B letter cap height (bold stroke ~0.5)
SW_MARK_DX = 2.0         # letter centres either side of the slot centre; F = USB-end lever position
SW_MARK_Z = SLOT_H / 2 + SW_RECESS + 0.4 + SW_MARK_H / 2   # above the slot recess
SMA_HOLE = 6.8        # antenna jack hole (thread 6.35 mm + print shrink)
SMA_Y, SMA_Z = 29.3, -2.2   # measured: hole centre in the source end wall (x 33.0-33.8)
SMA_WALL_IN = 32.17   # end wall's inner face along the hole axis (source frame)
SMA_NUT = 8.06        # measured across flats: jack body hex 7.99 (inside), loose nut 8.06 (outside)
SMA_HEX_T = 2.0       # jack body hex thickness (assumed; the slot is 1 mm deeper anyway)
SMA_NUT_T = 1.75      # measured: loose nut
SMA_WASHERS = 1.5     # measured: flat 1.0 + star 0.5, both outside under the nut
SMA_WASHER_D = 11.0   # washer OD (assumed, generous)
# Floor vent pattern: sealed against moisture, kept as a RECESS_D deep decorative
# pattern on the outside, and extended over the old pin-header slits (no headers on
# the remote's XIAO, wires are soldered to the pads).
FLOOR_BOTTOM = -8.68    # source floor has ~0.04 mm repair noise near the old slits: shaved flat here
RECESS_D = 0.6                                   # 3 layers at 0.2 mm
SEAL = (-8.0, 12.6, 24.5, 44.0)                  # x0,x1,y0,y1 of the region sealed from inside
SLITS = [(-8.3, 12.8, 24.3, 28.8), (-8.3, 12.8, 39.6, 44.1)]   # slit + its bottom chamfer, with margin
SLOT_LEN, SLOT_W = 3.2, 1.2                      # measured from the source vents
EVEN_X = [-6.16, -1.96, 2.27, 6.58, 10.77]       # rows at y 29.97, 34.21, 38.45
ODD_X = [-4.03, 0.21, 4.41, 8.65]                # rows at y 32.09, 36.33
NEW_ROWS = [(25.73, EVEN_X), (27.85, ODD_X), (40.57, ODD_X), (42.69, EVEN_X)]  # pitch 2.12

# geometry of the source (from section at CUT_X): tub floor top z=-6.7, lid
# plate underside z=11 (sits on tub rim), lid plate top z=13, outer wall y=45.628 (measured)
FLOOR_Z, LID_UNDER, LID_TOP, WALL_Y = -6.7, 11.0 + RAISE, 13.0 + RAISE, 45.628
LINE_FLOOR = LID_TOP - 0.932           # source grooves are 0.93 deep
BATT_X0, BATT_Z0 = -6.0, FLOOR_Z + STACK_H + 0.3     # 0.3: tape / B2B seating slack
POST = (13.3, 32.2, 19.0, 36.2)                       # source's post behind the board (x0,y0,x1,y1)
# original small side-wall opening near the antenna end (x 20.4..24.1, z -5.7..-4.0),
# not used by the remote; the cut at CUT_X runs through it, so fill it
SIDE_HOLE = (20.2, 24.3, -5.9, -3.8)
BOT_CY, LID_CY = 34.2, -0.95          # shell centrelines in their own frames


def door_symbol(opening, bar=0.8, gap=0.5):
    """Lift-door symbol as 2D outlines (u across, v up): triangles pointing out from a bar
    for open, in towards it for close."""
    b, w, h = bar / 2 + gap, DOOR_W, DOOR_H
    tri = [(b, -h / 2), (b + w, 0), (b, h / 2)] if opening else [(b + w, -h / 2), (b, 0), (b + w, h / 2)]
    rect = [(-bar / 2, -h / 2), (bar / 2, -h / 2), (bar / 2, h / 2), (-bar / 2, h / 2)]
    return [tri, [(-u, v) for u, v in tri], rect]


def letter(ch, h):
    """Bold letter outlines (u, v), cap height h, centred on the origin."""
    from matplotlib.textpath import TextPath
    from matplotlib.font_manager import FontProperties
    tp = TextPath((0, 0), ch, size=1, prop=FontProperties(family="DejaVu Sans", weight="bold"))
    polys = [np.asarray(q) for q in tp.to_polygons() if len(q) > 2]
    lo, hi = np.min([q.min(0) for q in polys], 0), np.max([q.max(0) for q in polys], 0)
    return [(q - (lo + hi) / 2) * (h / (hi - lo)[1]) for q in polys]


def engrave(m, polys, to_xy, axis, depth):
    """Cut 2D outlines `depth` deep into m's outer face at its max along axis (1 = +y, 2 = +z).
    to_xy maps (u, v) to world (x, z) for axis 1, (x, y) for axis 2. Cutting `prism - m
    shifted by -depth` keeps the depth even on the sloped ends of the thickened walls.
    Returns (m, removed volume)."""
    cs = mf.CrossSection([[to_xy(u, v) for u, v in q] for q in polys], mf.FillRule.EvenOdd)
    hi = float(m.bounding_box()[3 + axis])
    prism = cs.extrude(2.0)                       # from 0.9 under the face: walls are >= 1.0
    prism = prism.translate([0, 0, hi - 0.9]) if axis == 2 else         prism.translate([0, 0, -hi - 1.1]).rotate([90, 0, 0])      # (x, z, t) -> (x, -t, z)
    shift = [0, 0, 0]; shift[axis] = -depth
    out = m - (prism - m.translate(shift))
    return out, m.volume() - out.volume()


def raised(t):
    """Source mesh with every vertex above RAISE_Z moved up RAISE (monotone in z: stays a valid solid)."""
    t = t.copy()
    v = t.vertices.copy()
    v[v[:, 2] > RAISE_Z, 2] += RAISE
    t.vertices = v
    return t


def to_mf(t):
    return mf.Manifold(mf.Mesh(vert_properties=np.asarray(t.vertices, np.float32),
                               tri_verts=np.asarray(t.faces, np.uint32)))


def solid_tm(m):
    """Export form: one watertight solid (drops zero-volume sliver pieces booleans can leave)."""
    t = to_tm(m)
    t.merge_vertices()
    t = max(t.split(only_watertight=False), key=lambda b: abs(b.volume))
    if not t.is_watertight:
        # merging pinched two touching surfaces (manifold keeps them apart): export manifold's
        # own topology instead; print_clean() welds it the way print services do
        t = max(to_tm(m).split(only_watertight=False), key=lambda b: abs(b.volume))
    assert t.is_watertight and t.is_winding_consistent, "part is not a single printable solid"
    return t


def print_clean(path):
    """Booleans leave points a hair apart (stretch seams, lip relief, slot patch) that are fine
    here but that print services weld into non-manifold edges and zero-width slits. Weld them,
    drop the bad edges and stitch the slits (moves the surface < 0.001 mm); check_fit.py
    verifies the result the way a print service reads it."""
    import pymeshlab
    ms = pymeshlab.MeshSet()
    ms.load_new_mesh(str(path))
    ms.meshing_merge_close_vertices(threshold=pymeshlab.PureValue(0.002))
    ms.meshing_remove_duplicate_faces()
    ms.meshing_remove_null_faces()
    for _ in range(6):
        ms.meshing_repair_non_manifold_edges(method=0)
        ms.meshing_repair_non_manifold_vertices()
        ms.meshing_snap_mismatched_borders(edgedistratio=0.05, unifyvertices=True)
        ms.meshing_merge_close_vertices(threshold=pymeshlab.PureValue(0.002))
        ms.meshing_remove_duplicate_faces()
        ms.meshing_remove_null_faces()
        ms.meshing_repair_non_manifold_edges(method=0)        # the welds above can pinch new ones
        ms.meshing_repair_non_manifold_vertices()
        ms.meshing_close_holes(maxholesize=100, selfintersection=False)
    ms.save_current_mesh(str(path), binary=True)
    t = trimesh.load(path)
    assert t.is_watertight and t.is_winding_consistent, f"{path} repair failed"


def fix_slivers(path):
    """Zero-area triangles (a point lying on the opposite edge) survive print_clean; print
    services drop them and then see open edges. Split the neighbour across the long edge at
    that point and drop the sliver: same surface, nothing moves."""
    t = trimesh.load(path, process=False)
    V, inv = np.unique(np.asarray(t.vertices, np.float32), axis=0, return_inverse=True)
    V = V.astype(float)
    F = [list(f) for f in inv.ravel()[t.faces]]
    for _ in range(200):
        P = V[np.asarray(F)]
        bad = np.where(np.linalg.norm(np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]), axis=1) < 2e-6)[0]
        if not len(bad):
            break
        i = int(bad[0])
        f = F[i]
        k = int(np.argmax([np.linalg.norm(V[f[(n + 1) % 3]] - V[f[n]]) for n in range(3)]))
        p, q, m = f[k], f[(k + 1) % 3], f[(k + 2) % 3]          # m lies on edge p->q
        j = next(j for j, g in enumerate(F)
                 if j != i and any(g[r] == q and g[(r + 1) % 3] == p for r in range(3)))
        d = F[j][(F[j].index(q) + 2) % 3]
        F[j], F[i] = [q, m, d], [m, p, d]
    else:
        raise AssertionError(f"{path}: slivers left")
    trimesh.Trimesh(V, np.asarray(F), process=False).export(path)


def to_tm(m):
    g = m.to_mesh()
    return trimesh.Trimesh(g.vert_properties[:, :3], g.tri_verts, process=False)


def section_profile(mesh, fill=None):
    """Closed (y,z) profile of the shell at CUT_X, optional extra region unioned in."""
    s = mesh.section(plane_origin=[CUT_X, 0, 0], plane_normal=[1, 0, 0])
    polys = [Polygon(p[:, 1:3]).buffer(0) for p in s.discrete]
    out = unary_union(polys + ([fill] if fill is not None else []))
    return max(out.geoms, key=lambda g: g.area) if out.geom_type == "MultiPolygon" else out


def spacer(profile):
    """Extrude the (y,z) profile along +x from CUT_X, overlapping the halves by 0.05."""
    t = trimesh.creation.extrude_polygon(profile, SPACER + 0.1)   # along local z
    # local (u=y, v=z, w=x) -> world
    M = np.array([[0, 0, 1, CUT_X - 0.05], [1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 0, 1]])
    t.apply_transform(M)
    if t.volume < 0:
        t.invert()
    return to_mf(t)


def halves_mf(m):
    """Cut a solid at CUT_X and move the far part out by SPACER (solid booleans only)."""
    near = m.trim_by_plane([-1, 0, 0], -CUT_X)
    far = m.trim_by_plane([1, 0, 0], CUT_X).translate([SPACER, 0, 0])
    return near, far


def cyl(d, z0, z1, x, y):
    return mf.Manifold.cylinder(z1 - z0, d / 2, d / 2, 48).translate([x, y, z0])


def cube(x0, y0, z0, x1, y1, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def stadium(cx, cy, z0, z1):
    r = SLOT_W / 2
    d = (SLOT_LEN - SLOT_W) / 2
    cs = mf.CrossSection.batch_hull([mf.CrossSection.circle(r, 32).translate([cx - d, cy]),
                                     mf.CrossSection.circle(r, 32).translate([cx + d, cy])])
    return cs.extrude(z1 - z0).translate([0, 0, z0])


def rod(cx, cy, cz, length, r):
    """Rounded bar along x (hull of two spheres): snap bump or groove."""
    return mf.Manifold.batch_hull([mf.Manifold.sphere(r, 32).translate([cx + d, cy, cz])
                                   for d in (-(length / 2 - r), length / 2 - r)])


def lanyard_lug():
    """Rounded lug with a hole, sticking straight out of the angled end face, plus a pad
    inside the case behind it so a pull on the ring loads the floor, not just the 1 mm wall."""
    from shapely.geometry import Point, Polygon as SPoly
    (x1, y1), (x2, y2) = LUG_FACE
    mx, my = (x1 + x2) / 2, (y1 + y2) / 2
    t = np.array([x2 - x1, y2 - y1]) / np.hypot(x2 - x1, y2 - y1)      # along the face
    n = np.array([t[1], -t[0]])                                       # outward normal
    if n[0] < 0:
        n = -n
    tip = np.array([mx, my]) + n * (LUG_OUT - LUG_W / 2)
    hole_c = np.array([mx, my]) + n * LUG_HOLE_OUT

    def footprint(off):
        root_in = 1.5 + LUG_PAD                                       # into wall + pad
        h = LUG_W / 2 + off
        a = np.array([mx, my]) - n * root_in
        quad = SPoly([a + t * h, a - t * h, tip - t * h, tip + t * h])
        return quad.union(Point(*tip).buffer(LUG_W / 2 + off, 48))

    def slab(off, z0, z1):
        g = footprint(off)
        return mf.CrossSection([list(g.exterior.coords)[:-1]], mf.FillRule.EvenOdd).extrude(z1 - z0).translate([0, 0, z0])

    z0, z1, c = FLOOR_BOTTOM, FLOOR_BOTTOM + LUG_T, LUG_CHAMFER
    lug = mf.Manifold.batch_hull([slab(-c, z0, z0 + 0.01), slab(0, z0 + c, z1 - c), slab(-c, z1 - 0.01, z1)])
    hole = mf.Manifold.cylinder(LUG_T + 2, LUG_HOLE / 2, LUG_HOLE / 2, 48).translate([hole_c[0], hole_c[1], z0 - 1])
    return lug - hole


def butt_corner(tub, lid):
    """Antenna-end corner: the source's lid tongue sits in a notch in the end wall, and the
    notch's outer lip and the tongue taper to 0-0.4 mm. Slicers drop that, so every print
    had an L-shaped slit there. Make it a butt joint: over the end wall's own footprint
    (taken below the notch) cut the lid off flat at CORNER_CUT_Z and grow the wall up to
    CORNER_GAP under that cut, a plain seam like the rest of the lid's."""
    shift = [0, BOT_CY - LID_CY, 0]
    foot = (tub.slice(CORNER_FOOT_Z) ^ mf.CrossSection.square([30, 60]).translate([CORNER_X, 0])).offset(-0.05, mf.JoinType.Miter)   # 0.05 inside the wall faces: no coplanar seams
    prism = lambda z0, z1: foot.extrude(z1 - z0).translate([0, 0, z0])
    lid_a = lid.translate(shift) - prism(CORNER_FOOT_Z, CORNER_CUT_Z)
    fill = prism(CORNER_FOOT_Z, CORNER_CUT_Z - CORNER_GAP)        # flat cuts only: clean booleans
    return tub + fill, lid_a.translate([-v for v in shift])


def thicken_sides(bottom_m, lid_m):
    """Grow the long side walls outward by WALL_ADD over SIDE_X, ramping back to the old face
    over SIDE_RAMP at each end. The assembled outer envelope is convex (a hull): the band is
    that hull swept along y, minus the hull eroded along y. Along the straight sides the tub
    owns everything below the seam (LID_UNDER) and the lid everything above, so the band is
    split there; the corners (lid plug at the USB end, lid tongue at the antenna end) are
    left alone."""
    shift = [0, BOT_CY - LID_CY, 0]
    hull = (bottom_m + lid_m.translate(shift)).hull()
    t, e, (xa, xb), r = WALL_ADD, 0.3, SIDE_X, SIDE_RAMP
    xslab = lambda x0, x1: cube(x0, -100, -100, x1, 100, 100)
    zcut = lambda z0, z1: cube(-100, -100, z0, 200, 100, z1)
    # e past the floor and the lid top (trimmed flat below), e into the wall: no band face lies
    # on one of the part's own faces (that left hairline slivers print_clean can't fix)
    hz = mf.Manifold.batch_hull([hull.translate([0, 0, z]) for z in (-e, 0, e)])
    mid = mf.Manifold.batch_hull([hz.translate([0, s, 0]) for s in (-t, t)]) ^ xslab(xa + r, xb - r)
    outer = mf.Manifold.batch_hull([hz ^ xslab(xa, xb), mid])          # hull: straight ramps at the ends
    inner = hz.translate([0, e, 0]) ^ hz.translate([0, -e, 0])          # side strips only: no film over the lid holes
    band = (outer - inner) ^ xslab(xa, xb)
    bottom_m = (bottom_m + (band ^ zcut(-100, LID_UNDER + e)))
    bottom_m = bottom_m.trim_by_plane([0, 0, 1], FLOOR_BOTTOM).trim_by_plane([0, 0, -1], -LID_UNDER)
    lid_m = (lid_m + (band ^ zcut(LID_UNDER, 100)).translate([-v for v in shift])).trim_by_plane([0, 0, -1], -LID_TOP)
    return bottom_m, lid_m


def wall_patch(mesh, z_from, z_to, z_profile, clip):
    """Solid outline of `mesh` at z_profile, clipped to (x0, y0, x1, y1), extruded over z."""
    from shapely.geometry import box as sbox
    sec = mesh.section(plane_origin=[0, 0, z_profile], plane_normal=[0, 0, 1])
    # the corner wall has no holes in the clip box; this mesh repeats some outlines, so union
    solid = unary_union([Polygon(l[:, :2]).buffer(0) for l in sec.discrete if len(l) > 3])
    part = solid.intersection(sbox(*clip))
    polys = getattr(part, "geoms", [part])
    out = mf.Manifold()
    for g in polys:
        if g.area < 1e-6:
            continue
        cs = mf.CrossSection([list(g.exterior.coords)[:-1]] + [list(h.coords)[:-1] for h in g.interiors],
                             mf.FillRule.EvenOdd)   # shapely rings may be clockwise
        out += cs.extrude(z_to - z_from).translate([0, 0, z_from])
    return out


def build():
    bot, lid = raised(trimesh.load(BOTTOM)), raised(trimesh.load(LID))

    # floor: seal every vent from inside, keep/extend the pattern as an outside recess.
    # Real booleans on the source tub (it is a clean manifold) so recesses near the old
    # slit edges are not clipped by the original floor.
    z_seal = FLOOR_BOTTOM + RECESS_D
    tub = to_mf(bot) + cube(SEAL[0], SEAL[2], z_seal, SEAL[1], SEAL[3], FLOOR_Z)
    for x0, x1, y0, y1 in SLITS:
        tub += cube(x0, y0, FLOOR_BOTTOM - 0.1, x1, y1, z_seal + 0.01)   # trimmed flat below
    for y, xs in NEW_ROWS:
        for x in xs:
            tub -= stadium(x, y, FLOOR_BOTTOM - 0.1, z_seal)
    x0, x1, z0, z1 = SIDE_HOLE
    # exactly wall-thick, using the wall's own vertex coordinates so the faces merge
    wv = bot.vertices[(bot.vertices[:, 0] > 15) & (bot.vertices[:, 0] < 28) & (bot.vertices[:, 1] > 44)]
    y_in = float(np.float32(wv[np.abs(wv[:, 1] - (WALL_Y - 1.0)) < 0.05][:, 1].min()))
    y_out = float(np.float32(wv[:, 1].max()))
    tub += cube(x0, y_in, z0, x1, y_out, z1)
    # lanyard slot in the side wall at the USB-end corner (x -11..-8.6, z -6..-2.4 plus
    # chamfers): closed, the remote stands on this end in the car holder. The corner is a
    # vertical extrusion there, so take the wall's own outline just above the slot and
    # extrude it down through the slot: same faces, no new edges.
    tub += wall_patch(bot, z_from=-6.9, z_to=-1.5, z_profile=-1.3, clip=(-11.5, 22.0, -8.4, 25.8))
    # SMA bulkhead (1/4"-36, 6.35 mm thread): the source's 6.5 mm hole prints too tight
    tub -= mf.Manifold.cylinder(8.0, SMA_HOLE / 2, SMA_HOLE / 2, 64).rotate([0, 90, 0]).translate([29.0, SMA_Y, SMA_Z])
    # jack body hex inside, flats against the slot sides (it can't turn while the outer one is tightened):
    # the source's slot is 7.94 wide and the nut's lower corner hits the floor, so widen it
    # and notch the floor 0.35 (1.6 left)
    nw, nc = SMA_NUT + 0.4, SMA_NUT * 2 / 3 ** 0.5 + 0.4
    tub -= cube(SMA_WALL_IN - SMA_HEX_T - 1.0, SMA_Y - nw / 2, SMA_Z - nc / 2,
                SMA_WALL_IN, SMA_Y + nw / 2, SMA_Z + nc / 2)
    # (the lanyard lug goes on after thicken_sides: it must not widen the outer envelope)
    # battery shelf: the source's post, raised to the top of the board stack
    tub += cube(POST[0], POST[1], FLOOR_Z - 0.1, POST[2], POST[3], BATT_Z0)
    tub = tub.trim_by_plane([0, 0, 1], FLOOR_BOTTOM)   # one flat underside, no micro-steps
    bot = to_tm(tub)

    prof = section_profile(bot)
    sp = spacer(prof)
    pillar_top = LID_UNDER - CAP_FLANGE_T - SWITCH_H - 0.2
    for dy in (-BTN_DY, BTN_DY):
        x, y = CUT_X + BTN_X, BOT_CY + dy
        sp += cube(x - PILLAR / 2, y - PILLAR / 2, FLOOR_Z - 0.1, x + PILLAR / 2, y + PILLAR / 2, pillar_top + TACT_RIM)
        if dy > 0:   # rib on the switch side only: the -y side is the Wi-Fi antenna's run (V1 fit)
            wall = TUB_IN_Y[1] + 0.3                                  # 0.3 into the 1.0 wall
            sp += cube(x - PILLAR / 2, y, FLOOR_Z - 0.1, x + PILLAR / 2, wall, RIB_TOP)
        sp -= cube(x - TACT_POCKET / 2, y - TACT_POCKET / 2, pillar_top, x + TACT_POCKET / 2, y + TACT_POCKET / 2, pillar_top + 1)
        for ly in (-2.25, 2.25):
            sp -= cube(x - PILLAR, y + ly - TACT_LEG_W / 2, pillar_top, x + PILLAR, y + ly + TACT_LEG_W / 2, pillar_top + 1)
    sx = CUT_X + SW_X
    # pocket around the switch body against the inner wall; open towards the inside (pins)
    y_in = TUB_IN_Y[1]
    pl, ph = SW_BODY_L / 2 + SW_CLEAR, SW_BODY_H / 2 + SW_CLEAR
    sp += cube(sx - pl - SW_WALL, y_in - SW_BODY_D, SLOT_Z - ph - SW_WALL,
               sx + pl + SW_WALL, y_in + 0.01, SLOT_Z + ph + SW_WALL)
    sp -= cube(sx - pl, y_in - SW_BODY_D - 1, SLOT_Z - ph, sx + pl, y_in + 0.01, SLOT_Z + ph)
    sp -= cube(sx - SLOT_L / 2, WALL_Y - 2, SLOT_Z - SLOT_H / 2, sx + SLOT_L / 2, WALL_Y + 1, SLOT_Z + SLOT_H / 2)
    # snap grooves in both side walls
    for y_face, into in ((TUB_IN_Y[0], -1), (TUB_IN_Y[1], +1)):
        sp -= rod(SNAP_X, y_face - into * GROOVE_IN, SNAP_Z, SNAP_LEN + 1.4, GROOVE_R)
    near, far = halves_mf(tub)
    bottom_m = near + sp + far

    # lid spacer: button holes + LED window through the plate
    sp = spacer(section_profile(lid))
    for dy in (-BTN_DY, BTN_DY):
        sp -= cyl(CAP_HOLE, LID_UNDER - 3, LID_TOP + 1, CUT_X + BTN_X, LID_CY + dy)
    lx, o, i = CUT_X + LED_X, LED_POCKET / 2 + LED_RIM_T, LED_POCKET / 2
    sp += cube(lx - o, LID_CY - o, LID_UNDER - LED_RIM_H, lx + o, LID_CY + o, LID_UNDER + 0.01)
    sp -= cube(lx - i, LID_CY - i, LID_UNDER - LED_RIM_H - 0.1, lx + i, LID_CY + i, LID_UNDER)
    sp -= cyl(LED_HOLE, LID_UNDER - 3, LID_TOP + 1, CUT_X + LED_X, LID_CY)
    # snap bumps on both sides of the lid lip
    for y_face, out in ((LID_LIP_Y[0], -1), (LID_LIP_Y[1], +1)):
        sp += rod(SNAP_X, y_face + out * (BUMP_OUT - BUMP_R), SNAP_Z, SNAP_LEN, BUMP_R)
        for dx in CRUSH_X:                                       # vertical ribs over the lip height
            y0, y1 = sorted((y_face - out * 0.5, y_face + out * CRUSH_OUT))
            sp += cube(SNAP_X + dx - CRUSH_W / 2, y0, SNAP_Z - 1.0, SNAP_X + dx + CRUSH_W / 2, y1, SNAP_Z + 1.0)
    near, far = halves_mf(to_mf(lid))
    lid_m = near + sp + far
    # fill the two holes over the battery (plate only), then run their grooves straight through
    top = LID_TOP - 0.004                                         # the source plate's real top face
    lid_m += cube(PLUG_SQ[0], PLUG_SQ[1], LID_UNDER - 0.004, PLUG_SQ[2], PLUG_SQ[3], top)
    lid_m += mf.Manifold.cylinder(top - LID_UNDER + 0.004, PLUG_LED[2], PLUG_LED[2], 48).translate(
        [PLUG_LED[0], PLUG_LED[1], LID_UNDER - 0.004])
    for c in LINE_C:
        x0, y1 = LINE_END[0] + LINE_R, LINE_END[1] + LINE_R
        g = orient(LineString([(x0, c - x0), (c - y1, y1)]).buffer(LINE_R, quad_segs=12), 1.0)
        lid_m -= mf.Manifold.extrude(mf.CrossSection([np.asarray(g.exterior.coords)[:-1]]),
                                     LID_TOP + 1 - LINE_FLOOR).translate([0, 0, LINE_FLOOR])
    # lip relief over the battery (lid frame): lip stays only above the battery + 0.4
    lid_m -= cube(BATT_X0 - 0.5, LID_CY - 12.0, LID_UNDER - 4.0, BATT_X0 + BATT_L + 0.5, LID_CY + 12.0,
                  BATT_Z0 + BATT_H + 0.4)
    bottom_m, lid_m = butt_corner(bottom_m, lid_m)
    bottom_m, lid_m = thicken_sides(bottom_m, lid_m)
    sx = CUT_X + SW_X
    bottom_m -= cube(sx - SLOT_L / 2 - SW_RECESS, WALL_Y - 0.05, SLOT_Z - SLOT_H / 2 - SW_RECESS,
                     sx + SLOT_L / 2 + SW_RECESS, WALL_Y + WALL_ADD + 1, SLOT_Z + SLOT_H / 2 + SW_RECESS)
    bottom_m -= cube(sx - SLOT_L / 2, WALL_Y - 2, SLOT_Z - SLOT_H / 2,      # slot again: the band reaches into the wall
                     sx + SLOT_L / 2, WALL_Y + WALL_ADD + 1, SLOT_Z + SLOT_H / 2)
    bottom_m += lanyard_lug().translate([SPACER, 0, 0])   # wholly beyond CUT_X: far half
    # markings. Lid read antenna end up: reader's right is -y, up is +x. Side wall read from
    # outside: reader's right is -x, up is +z (F sits at the USB-end lever position).
    vol = {}
    for dy, opening in ((BTN_DY, True), (-BTN_DY, False)):
        cx, cy = CUT_X + DOOR_X, LID_CY + dy
        lid_m, vol[opening] = engrave(lid_m, door_symbol(opening), lambda u, v: (cx + v, cy - u), 2, MARK_LID_D)
    for ch, dx in (("F", -SW_MARK_DX), ("B", SW_MARK_DX)):
        cx = CUT_X + SW_X + dx
        bottom_m, vol[ch] = engrave(bottom_m, letter(ch, SW_MARK_H), lambda u, v: (cx - u, SW_MARK_Z + v), 1, MARK_WALL_D)
    bottom = solid_tm(bottom_m)
    lid_out = solid_tm(lid_m)

    # button cap: flange inside, stem through the plate, CAP_PROUD above
    stem_len = (LID_TOP - LID_UNDER) + CAP_PROUD
    cap = cyl(CAP_FLANGE, 0, CAP_FLANGE_T, 0, 0) + cyl(CAP_STEM, CAP_FLANGE_T - 0.01, CAP_FLANGE_T + stem_len, 0, 0)

    bottom.export(HERE / "remote_bottom.stl")
    lid_out.export(HERE / "remote_lid.stl")
    print_clean(HERE / "remote_bottom.stl")
    print_clean(HERE / "remote_lid.stl")
    fix_slivers(HERE / "remote_bottom.stl")
    fix_slivers(HERE / "remote_lid.stl")
    solid_tm(cap).export(HERE / "button_cap.stl")
    return bottom, lid_out, pillar_top, vol


if __name__ == "__main__":
    b, l, pt, vol = build()
    # markings: full depth over their whole outline, i.e. they sit on solid outer faces
    door_a = mf.CrossSection(door_symbol(True), mf.FillRule.EvenOdd).area()
    for k, want in ((True, door_a * MARK_LID_D), (False, door_a * MARK_LID_D),
                    ("F", mf.CrossSection(letter("F", SW_MARK_H), mf.FillRule.EvenOdd).area() * MARK_WALL_D),
                    ("B", mf.CrossSection(letter("B", SW_MARK_H), mf.FillRule.EvenOdd).area() * MARK_WALL_D)):
        assert abs(vol[k] - want) < 0.02 * want, (k, vol[k], want)
    # self-check: grew by SPACER, pillar leaves room for the switch + flange
    src_len = np.ptp(trimesh.load(BOTTOM).bounds[:, 0])
    above_lug = b.vertices[b.vertices[:, 2] > FLOOR_BOTTOM + LUG_T + 0.1]
    assert abs(np.ptp(above_lug[:, 0]) - (src_len + SPACER)) < 0.2, b.bounds
    assert abs(pt + CAP_FLANGE_T + SWITCH_H + 0.2 - LID_UNDER) < 1e-6
    # snap: seated bump (lid frame + LID_CY..BOT_CY shift) sits inside the groove on both sides
    shift = BOT_CY - LID_CY
    bump_left, bump_right = LID_LIP_Y[0] - BUMP_OUT + shift, LID_LIP_Y[1] + BUMP_OUT + shift
    groove_left, groove_right = TUB_IN_Y[0] + GROOVE_IN - GROOVE_R, TUB_IN_Y[1] - GROOVE_IN + GROOVE_R
    assert groove_left < bump_left < TUB_IN_Y[0] and TUB_IN_Y[1] < bump_right < groove_right, (bump_left, bump_right)
    assert groove_left >= TUB_IN_Y[0] - 1.0 + 0.6 - 1e-6 and groove_right <= TUB_IN_Y[1] + 1.0 - 0.6 + 1e-6   # >= 0.6 mm wall left
    assert SNAP_LEN + 1.4 < SPACER and max(abs(d) for d in CRUSH_X) + CRUSH_W / 2 < SPACER / 2   # all in the stretch
    print("bottom", np.round(b.extents, 1), "lid", np.round(l.extents, 1), "pillar top z", round(pt, 2))
