"""Relay case: a window-mounted, tactical-radio style box for the LoRa relay.

Two printed parts, modelled assembled in one frame:
  relay_front.stl  front shell: fins, label, buttons, LED, slide switch, antenna jacks on top,
                   USB-C opening in the bottom. Print front face down.
  relay_back.stl   back plate: board cradle, button pillars, screw bosses, keyholes; its outer
                   face goes on the glass (VHB) or hangs on suction cups. Print outer face down.
Four M3 x 12 screws go in from the front, so the front comes off while the back stays stuck.
Reuses button_cap.stl and every proven part measurement from ../remote_case/make_case.py.

Frame: x across (seen from the room), y depth (0 = glass side, D = front face), z up.
Run:   python make_relay_case.py && python check_fit.py
Spec:  docs/superpowers/specs/2026-12-06-relay-case-design.md
"""
import sys
from pathlib import Path
import numpy as np
import manifold3d as mf

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parent / "remote_case"))
import make_case as mc   # noqa: E402  (measurements + helpers; its build only runs as __main__)

# ---- box (mm) -----------------------------------------------------------------
W, H, D = 60.0, 88.0, 22.0       # W: jack hex slots clear the top corner bosses by >= 1.2
WALL = 2.0                       # sides, top, bottom
FRONT_T = 3.2                    # front wall (fin grooves are cut into it)
CTRL_T = mc.LID_TOP - mc.LID_UNDER   # 2.0: front wall at the buttons, so button_cap.stl fits as-is
BACK_T = 3.0
CORNER_R = 3.0                   # rounded edges along y (the corners seen from the room)
EDGE_CH = 1.0                    # chamfer round the front face
LIP_H, LIP_T, LIP_CLR = 4.0, 1.2, 0.2   # back-plate lip inside the shell walls
# ---- corner screws: M3 x 12 from the front ------------------------------------------
SCREW_D, SCREW_HEAD_D, WELL_D = 3.4, 6.2, 6.8
SCREW_L, SCREW_BITE = 12.0, 7.0
PILOT_D, INSERT_D, INSERT_L = 2.5, 4.0, 5.0
USE_INSERTS = False              # True: pockets for M3 heat-set inserts instead of self-tap pilots
BOSS = 8.0
SEAM_Y = BACK_T + SCREW_BITE     # front corner column meets the back boss here
WELL_FLOOR_Y = SEAM_Y + SCREW_L - SCREW_BITE   # screw head seat; 5 mm of column under it
SCREW_XZ = [(sx * (W / 2 - 5), z) for z in (5.0, H - 5.0) for sx in (-1, 1)]   # 5 from the edges: 1.6 wall beside the well
# ---- board stack: stands upright, USB-C down, XIAO underside on the cradle -----------------
STACK_X = 0.0
STACK_Z0 = WALL + 0.5
STACK_Y0 = BACK_T + 1.5
STACK_BOX = (STACK_X - mc.STACK_W / 2, STACK_Y0, STACK_Z0,
             STACK_X + mc.STACK_W / 2, STACK_Y0 + mc.STACK_H, STACK_Z0 + mc.STACK_L)
USB_Y = STACK_Y0 + 1.0 + 1.6     # receptacle centre: XIAO PCB 1.0 + half the 3.2 receptacle. Caliper-check!
USB_OPEN = (13.0, 9.0, 0.7)      # w (x), h (y), corner r: 0.5 round a 12 x 7 overmolded plug, 1 more in front (USB_Y is from a drawing)
UFL_KEEP = 3.0                   # free above the XIAO's U.FL plug (the Wi-Fi pigtail)
CRADLE_CLR, RAIL_T = 0.2, 1.6
# ---- antenna jacks on the top face: LoRa SMA at -x, Wi-Fi RP-SMA at +x ---------------------
JACK_X = (-15.0, 15.0)
JACK_Y = BACK_T + (D - BACK_T) / 2


def _remote_jack_wall():
    """Wall thickness at the remote's SMA jack (proven with the real jack's thread), measured
    on the source shell beside the hole (the hole itself has no wall to hit)."""
    import trimesh
    t = trimesh.load(mc.BOTTOM)
    loc, _, _ = t.ray.intersects_location([[100, mc.SMA_Y, mc.SMA_Z + mc.SMA_HOLE / 2 + 0.3]], [[-1.0, 0, 0]])
    xs = sorted(loc[:, 0], reverse=True)
    return float(xs[0] - xs[1])


JACK_WALL = _remote_jack_wall()
assert 1.0 <= JACK_WALL <= 3.0, JACK_WALL
# shortcut: the top wall is simply WALL thick; if the remote's wall ever measures different, add a local boss or recess
assert abs(JACK_WALL - WALL) < 0.05, f"remote jack wall {JACK_WALL:.2f} != WALL: thicken/thin the top wall at the jacks"
SLOT_AF, SLOT_DEPTH = mc.SMA_NUT + 0.2, mc.SMA_HEX_T + 1.0
JACK_BLOCK = (5.5, BACK_T + LIP_H + 0.2)   # half-width (x) round each jack, front of the back plate's lip (y)
# ---- controls: buttons + LED on the front (x = 0), F/B switch on the +x wall ---------------
CTRL_Z = (STACK_Z0 + mc.STACK_L + 3.0, STACK_Z0 + mc.STACK_L + 33.0)   # front wall thinned to CTRL_T here
CTRL_HALF_W = 12.0
BTN_Z = (CTRL_Z[0] + 6.0, CTRL_Z[0] + 18.0)       # (CLOSE, OPEN): OPEN is the upper one
LED_Z = BTN_Z[1] + 8.0
PILLAR_TOP_Y = (D - CTRL_T) - mc.CAP_FLANGE_T - mc.SWITCH_H - 0.2   # the remote's rule
SW_Z = BTN_Z[1]                  # slide switch at OPEN's height; F = lever down (towards USB-C)
SW_Y = BACK_T + 9.0              # switch centre in depth: clear of the back plate's lip (y < 7)
SW_X_IN = W / 2 - WALL           # inner face of the +x wall
SW_FACE_T = 1.0                  # wall left at the slot (the remote's source wall): lever ~2.2 proud
DOOR_DX = mc.CAP_HOLE / 2 + 1.0 + (mc.DOOR_W + 0.9)   # door symbol centre, left of each button
# ---- look and mounting ----------------------------------------------------------------
FIN_GROOVE = (1.6, 1.2)          # w, deep: grooves cut into the flat front leave 1.6 ribs
FIN_PITCH = 3.2
FIN_X = (13.0, W / 2 - 5 - WELL_D / 2 - 0.6)   # each side: from the label band to short of the corner wells
FIN_Z = (CTRL_Z[0], H - 8.0)
LABEL = (11.0, LED_Z + 6.0, H - 10.0)          # half-width, z0, z1
LABEL_GROOVE = 0.6
LABEL_H = 4.0                    # cap height of GATE / RELAY
KEY_Z = (H - 30.0, H - 14.0)     # keyhole head holes on x = 0; the slot runs UP (the case drops onto the heads)
KEY_HEAD_D, KEY_SLOT_W, KEY_SLOT_L, KEY_CHANNEL = 7.0, 3.4, 7.0, 1.5


def cube(x0, y0, z0, x1, y1, z1):
    return mc.cube(x0, y0, z0, x1, y1, z1)


def ycyl(d, y0, y1, x, z, n=48):
    """Cylinder along +y (rotating -90 about x maps z to y)."""
    return mf.Manifold.cylinder(y1 - y0, d / 2, d / 2, n).rotate([-90, 0, 0]).translate([x, y0, z])


def rbox(x0, y0, z0, x1, y1, z1, r):
    """Box with its edges along y rounded r (the outline seen from the front)."""
    r = min(r, (x1 - x0) / 2 - 1e-3, (z1 - z0) / 2 - 1e-3)
    cs = mf.CrossSection.square([x1 - x0 - 2 * r, z1 - z0 - 2 * r]).translate([x0 + r, z0 + r]).offset(r, mf.JoinType.Round, 2.0, 32)
    # extrude along local z, then local (x, z_extrude) -> world (x, y): rotate -90 about x maps
    # local y (the outline's z) to world -z, so build the outline mirrored in z
    m = cs.extrude(y1 - y0).rotate([-90, 0, 0])          # x, y, z = x, t, -v
    return m.mirror([0, 0, 1]).translate([0, y0, 0])


def jack_slot(x):
    """Hex pocket under the top wall, open downwards, flats perpendicular to x."""
    top_in = H - JACK_WALL
    return (mf.CrossSection.circle(SLOT_AF / np.sqrt(3), 6).extrude(SLOT_DEPTH + 1)
            .translate([x, JACK_Y, top_in - SLOT_DEPTH - 1]))


def jacks(m):
    top_in = H - JACK_WALL
    for x in JACK_X:
        m += cube(x - JACK_BLOCK[0], JACK_BLOCK[1], top_in - SLOT_DEPTH, x + JACK_BLOCK[0], D - FRONT_T + 0.01, H - 0.01)
        m -= jack_slot(x)
        m -= mc.cyl(mc.SMA_HOLE, top_in - 1, H + 1, x, JACK_Y)
    return m


def controls_front(m):
    """Thinned band, cap holes, LED window + rim, slide-switch pocket, slot and recess."""
    face_in = D - CTRL_T
    m -= cube(-CTRL_HALF_W, D - FRONT_T - 1, CTRL_Z[0], CTRL_HALF_W, face_in, CTRL_Z[1])
    for z in BTN_Z:
        m -= ycyl(mc.CAP_HOLE, face_in - 3, D + 1, 0, z)
    o, i = mc.LED_POCKET / 2 + mc.LED_RIM_T, mc.LED_POCKET / 2
    m += cube(-o, face_in - mc.LED_RIM_H, LED_Z - o, o, face_in + 0.01, LED_Z + o)
    m -= cube(-i, face_in - mc.LED_RIM_H - 0.1, LED_Z - i, i, face_in, LED_Z + i)
    m -= ycyl(mc.LED_HOLE, face_in - 3, D + 1, 0, LED_Z)
    # SS-12D00: pocket against the +x wall, open towards the cavity (pins); slot through the wall
    pl, ph = mc.SW_BODY_L / 2 + mc.SW_CLEAR, mc.SW_BODY_H / 2 + mc.SW_CLEAR
    m += cube(SW_X_IN - mc.SW_BODY_D, SW_Y - ph - mc.SW_WALL, SW_Z - pl - mc.SW_WALL,
              SW_X_IN + 0.01, D - FRONT_T + 0.01, SW_Z + pl + mc.SW_WALL)   # up to the front wall: no overhang face down
    m -= cube(SW_X_IN - mc.SW_BODY_D - 1, SW_Y - ph, SW_Z - pl, SW_X_IN, SW_Y + ph, SW_Z + pl)
    m -= cube(SW_X_IN - 2, SW_Y - mc.SLOT_H / 2, SW_Z - mc.SLOT_L / 2, W / 2 + 1, SW_Y + mc.SLOT_H / 2, SW_Z + mc.SLOT_L / 2)
    r = mc.SW_RECESS
    m -= cube(SW_X_IN + SW_FACE_T, SW_Y - mc.SLOT_H / 2 - r, SW_Z - mc.SLOT_L / 2 - r,
              W / 2 + 1, SW_Y + mc.SLOT_H / 2 + r, SW_Z + mc.SLOT_L / 2 + r)
    return m


def controls_back(m):
    """Pillars the 6x6 tactile switches sit on, with the remote's locating rim and leg notches."""
    for z in BTN_Z:
        m += cube(-mc.PILLAR / 2, BACK_T - 0.01, z - mc.PILLAR / 2, mc.PILLAR / 2, PILLAR_TOP_Y + mc.TACT_RIM, z + mc.PILLAR / 2)
        p = mc.TACT_POCKET / 2
        m -= cube(-p, PILLAR_TOP_Y, z - p, p, PILLAR_TOP_Y + 1, z + p)
        for lz in (-2.25, 2.25):
            m -= cube(-mc.PILLAR, PILLAR_TOP_Y, z + lz - mc.TACT_LEG_W / 2, mc.PILLAR, PILLAR_TOP_Y + 1, z + lz + mc.TACT_LEG_W / 2)
    return m


def marks(m):
    """Door symbols beside the buttons (front), F / B beside the slide switch (+x wall).
    Returns (m, {mark: removed volume})."""
    vol = {}
    for key, z, opening in (("close", BTN_Z[0], False), ("open", BTN_Z[1], True)):
        m, vol[key] = mc.engrave(m, mc.door_symbol(opening), lambda u, v, z=z: (-DOOR_DX + u, z + v), 1, mc.MARK_LID_D)
    # mc.engrave cuts the +y face: turn +x to +y (rotate +90 about z: x' = -y, y' = x), cut, turn back.
    # Seen from outside the +x wall the reader's right is +y. As on the remote: both letters beside
    # the slot (towards the front), F on the USB-C side (lever down), B on the other.
    m = m.rotate([0, 0, 90])
    ly = SW_Y + mc.SW_MARK_Z
    for ch, dz in (("F", -mc.SW_MARK_DX), ("B", mc.SW_MARK_DX)):
        m, vol[ch] = mc.engrave(m, mc.letter(ch, mc.SW_MARK_H), lambda u, v, dz=dz: (-(ly + u), SW_Z + dz + v), 1, mc.MARK_WALL_D)
    m = m.rotate([0, 0, -90])
    hw, z0, z1 = LABEL
    for key, zc in (("GATE", z0 + (z1 - z0) * 0.68), ("RELAY", z0 + (z1 - z0) * 0.32)):
        m, vol[key] = mc.engrave(m, word(key, LABEL_H), lambda u, v, zc=zc: (u, zc + v), 1, mc.MARK_LID_D)
    return m, vol


def word(text, h):
    """Bold word outlines (u, v), cap height h, centred; letters spaced by their own widths."""
    gap = 0.15 * h
    glyphs = [mc.letter(ch, h) for ch in text]
    widths = [max(q[:, 0].max() for q in g) - min(q[:, 0].min() for q in g) for g in glyphs]
    x = -(sum(widths) + gap * (len(text) - 1)) / 2
    out = []
    for g, w in zip(glyphs, widths):
        out += [q + [x + w / 2, 0] for q in g]
        x += w + gap
    return out


def look_front(m):
    """Fin grooves either side of the label band, label panel outline."""
    gw, gd = FIN_GROOVE
    n = int((FIN_X[1] - FIN_X[0] - gw) // FIN_PITCH) + 1
    for sgn in (-1, 1):
        for k in range(n):
            xc = sgn * (FIN_X[0] + gw / 2 + k * FIN_PITCH)
            m -= cube(xc - gw / 2, D - gd, FIN_Z[0], xc + gw / 2, D + 1, FIN_Z[1])
    hw, z0, z1 = LABEL
    g = LABEL_GROOVE
    m -= cube(-hw, D - mc.MARK_LID_D, z0, hw, D + 1, z1) - cube(-hw + g, D - 1, z0 + g, hw - g, D + 2, z1 - g)
    return m


def keyholes(m):
    """Head hole + slot running up, through the plate; head channel behind, from the inner face."""
    for z in KEY_Z:
        m -= ycyl(KEY_HEAD_D, -1, BACK_T + 1, 0, z)
        m -= cube(-KEY_SLOT_W / 2, -1, z, KEY_SLOT_W / 2, BACK_T + 1, z + KEY_SLOT_L)
        m -= ycyl(KEY_SLOT_W, -1, BACK_T + 1, 0, z + KEY_SLOT_L)          # round end the neck rests in
        m -= ycyl(KEY_HEAD_D, BACK_T - KEY_CHANNEL, BACK_T + 1, 0, z + KEY_SLOT_L)
        m -= cube(-KEY_HEAD_D / 2, BACK_T - KEY_CHANNEL, z, KEY_HEAD_D / 2, BACK_T + 1, z + KEY_SLOT_L)
    return m


def shell_outer():
    body = rbox(-W / 2, BACK_T, 0, W / 2, D - EDGE_CH, H, CORNER_R)
    face = rbox(-W / 2 + EDGE_CH, D - 0.01, EDGE_CH, W / 2 - EDGE_CH, D, H - EDGE_CH, CORNER_R - EDGE_CH)
    return mf.Manifold.batch_hull([body, face])


def shell_cavity():
    return rbox(-W / 2 + WALL, BACK_T - 1, WALL, W / 2 - WALL, D - FRONT_T, H - WALL, CORNER_R - WALL)


def lip_outline(y0, y1, inset=0.0):
    o = WALL + LIP_CLR + inset
    return rbox(-W / 2 + o, y0, o, W / 2 - o, y1, H - o, max(CORNER_R - o, 0.3))


def build_front():
    m = shell_outer() - shell_cavity()
    for x, z in SCREW_XZ:
        m += cube(x - BOSS / 2, SEAM_Y, z - BOSS / 2, x + BOSS / 2, D - FRONT_T + 0.01, z + BOSS / 2) ^ shell_outer()
        m -= ycyl(SCREW_D, SEAM_Y - 1, D + 1, x, z)
        m -= ycyl(WELL_D, WELL_FLOOR_Y, D + 1, x, z)
    m = jacks(m)
    m = controls_front(m)
    m = look_front(m)
    # USB-C opening in the bottom wall, run out to the shell's back edge (a closed hole would
    # leave only a 0.6 mm strip behind it)
    w, h, r = USB_OPEN
    cs = (mf.CrossSection.square([w - 2 * r, USB_Y + h / 2 - BACK_T + 1 - 2 * r])
          .translate([STACK_X - w / 2 + r, BACK_T - 1 + r]).offset(r, mf.JoinType.Round, 2.0, 32))
    m -= cs.extrude(WALL + 2).translate([0, 0, -1])
    return m


def build_back():
    m = rbox(-W / 2, 0, 0, W / 2, BACK_T, H, CORNER_R)
    m += lip_outline(BACK_T - 0.01, BACK_T + LIP_H) - lip_outline(BACK_T - 1, BACK_T + LIP_H + 1, LIP_T)
    s = STACK_BOX
    m -= cube(s[0] - CRADLE_CLR - RAIL_T - 0.3, BACK_T - 0.5, -1, s[3] + CRADLE_CLR + RAIL_T + 0.3,
              BACK_T + LIP_H + 1, WALL + LIP_CLR + LIP_T + 0.5)   # bottom lip out of the stack's and plug's way
    # cradle: backing pad, side rails gripping the stack's edges, stop tab over its top
    m += cube(s[0] + 1, BACK_T - 0.01, s[2] + 1, s[3] - 1, s[1], s[5] - 1)
    rail_y = s[1] + 0.6 * mc.STACK_H
    for x0 in (s[0] - CRADLE_CLR - RAIL_T, s[3] + CRADLE_CLR):
        m += cube(x0, BACK_T - 0.01, s[2], x0 + RAIL_T, rail_y, s[5])
    # stop tab over the XIAO PCB's end only (1.0 thick): the Wi-Fi pigtail's U.FL plug sits just above it
    m += cube(s[0] - CRADLE_CLR - RAIL_T, BACK_T - 0.01, s[5] + 0.3, s[3] + CRADLE_CLR + RAIL_T, s[1] + 1.0, s[5] + 1.9)
    m = controls_back(m)
    m = keyholes(m)
    inside = lip_outline(BACK_T - 0.01, SEAM_Y - 0.1)     # bosses stay LIP_CLR off the shell walls
    for x, z in SCREW_XZ:
        m += cube(x - BOSS / 2, BACK_T - 0.01, z - BOSS / 2, x + BOSS / 2, SEAM_Y - 0.1, z + BOSS / 2) ^ inside
        m -= ycyl(PILOT_D, 1.0, SEAM_Y + 1, x, z)
        if USE_INSERTS:
            m -= ycyl(INSERT_D, SEAM_Y - 0.1 - INSERT_L, SEAM_Y + 1, x, z)
    return m


def export(m, name):
    path = HERE / name
    mc.solid_tm(m).export(path)
    mc.print_clean(path)
    return path


def main():
    front, vol = marks(build_front())
    back = build_back()
    # self-check: every mark cut its full outline at its depth (none lost off an edge or into a hole)
    for k, polys, d in (("close", mc.door_symbol(False), mc.MARK_LID_D), ("open", mc.door_symbol(True), mc.MARK_LID_D),
                        ("F", mc.letter("F", mc.SW_MARK_H), mc.MARK_WALL_D), ("B", mc.letter("B", mc.SW_MARK_H), mc.MARK_WALL_D),
                        ("GATE", word("GATE", LABEL_H), mc.MARK_LID_D), ("RELAY", word("RELAY", LABEL_H), mc.MARK_LID_D)):
        want = mf.CrossSection(polys, mf.FillRule.EvenOdd).area() * d
        assert abs(vol[k] - want) < 0.02 * want, (k, vol[k], want)
    assert abs(PILLAR_TOP_Y + mc.CAP_FLANGE_T + mc.SWITCH_H + 0.2 - (D - CTRL_T)) < 1e-9
    # self-checks: the screw thread is all in the back boss and plate, the column under the head is 5
    assert abs(SEAM_Y - BACK_T - SCREW_BITE) < 1e-9 and WELL_FLOOR_Y - SCREW_L >= 1.0
    assert front.volume() > 0 and back.volume() > 0 and (front ^ back).volume() < 0.01
    export(front, "relay_front.stl")
    export(back, "relay_back.stl")
    for n, m in (("front", front), ("back", back)):
        b = np.array(m.bounding_box())
        print(n, np.round(b[3:] - b[:3], 2), f"{m.volume():.0f} mm3")


if __name__ == "__main__":
    main()
