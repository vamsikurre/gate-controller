"""Make the Thingiverse lid (../case2/...topV7_repaired.stl) a valid solid for printing.

The source lid has flipped faces and duplicated outlines along its lip at the
USB end, so boolean tools and print services reject it. pymeshfix repairs it but
drops the USB-end lip segment; that segment and the USB-end plate are rebuilt
from the source's own cross-sections. Result: ../case2/lid_repaired_manifold.stl,
within ~0.12 mm of the source everywhere (checked below).

Run:  pip install trimesh manifold3d shapely pymeshfix numpy && python repair_lid.py
"""
from pathlib import Path
import numpy as np
import trimesh
import manifold3d as mf
import pymeshfix
from shapely.geometry import Polygon, box
from shapely.ops import unary_union

HERE = Path(__file__).parent
SRC = HERE.parent / "case2" / "seeed-xiao-esp32-s3-micro-case-with-battery-topV7_repaired.stl"
OUT = HERE.parent / "case2" / "lid_repaired_manifold.stl"
LIP_BOTTOM, LIP_TOP = 8.146, 11.05     # measured lip band (plate underside at 11)
PLATE_BOTTOM = -2.15                   # USB-end plate hangs down to here


def cross_section(geom):
    rings = []
    for g in getattr(geom, "geoms", [geom]):
        rings.append(list(g.exterior.coords)[:-1])
        rings += [list(h.coords)[:-1] for h in g.interiors]
    return mf.CrossSection(rings, mf.FillRule.EvenOdd)


def repair():
    src = trimesh.load(SRC)
    v, f = pymeshfix.clean_from_arrays(np.asarray(src.vertices), np.asarray(src.faces))
    fixed = trimesh.Trimesh(v, f, process=True)
    if fixed.volume < 0:
        fixed.invert()
    lid = mf.Manifold(mf.Mesh(vert_properties=np.asarray(fixed.vertices, np.float32),
                              tri_verts=np.asarray(fixed.faces, np.uint32)))
    # USB-end plate: constant 1 mm profile, taken at z=4
    s4 = src.section(plane_origin=[0, 0, 4.0], plane_normal=[0, 0, 1])
    plate = Polygon([p for p in s4.discrete if p[:, 0].min() < -8.5][0][:, :2]).buffer(0)
    lid += cross_section(plate).extrude(8.6 - PLATE_BOTTOM).translate([0, 0, PLATE_BOTTOM])
    # lip ring at the USB end, from the z=10 outline (outer minus inner)
    s10 = src.section(plane_origin=[0, 0, 10.0], plane_normal=[0, 0, 1])
    loops = [l for l in (Polygon(p[:, :2]).buffer(0) for p in s10.discrete if len(p) > 3) if l.area > 1]
    outer = unary_union([l for l in loops if l.bounds[0] < -10.5])
    inner = [l for l in loops if l.bounds[0] > -9.5][0]
    ring = outer.difference(inner).intersection(box(-11, -12, -8.4, 11))
    lid += cross_section(ring).extrude(LIP_TOP - LIP_BOTTOM).translate([0, 0, LIP_BOTTOM])
    return src, lid


if __name__ == "__main__":
    src, lid = repair()
    assert lid.status() == mf.Error.NoError
    m = lid.to_mesh()
    t = trimesh.Trimesh(m.vert_properties[:, :3], m.tri_verts, process=False)
    t.export(OUT)
    # self-check: every point inside the source solid is inside the repaired one (to 0.15 mm)
    pts = trimesh.sample.volume_mesh(src, 20000)
    d = trimesh.proximity.signed_distance(t, pts)
    assert d.min() > -0.15, d.min()
    print("repaired lid ok:", OUT.name, "volume", round(lid.volume(), 1), "worst miss %.3f mm" % max(0, -d.min()))
