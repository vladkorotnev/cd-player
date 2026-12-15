"""Generate two approximate 1U keycaps in mm using FreeCAD 1.1, without the GUI."""
from math import sqrt
from pathlib import Path

import FreeCAD as App
import Part
import Mesh
import MeshPart

V = App.Vector
OUT = Path(__file__).resolve().parent
SWITCH = OUT.parent / "Kailh_Choc_V2_PG1353_Blue_2Terminal.step"

# Nominal CAD clearance relative to the project's 4.00 x 1.30 cross.
# Adjust these for the switch and the manufacturing process.
CROSS_SPAN = 4.08
ARM_WIDTH = 1.32
BORE_DEPTH = 3.10
POST_RADIUS = 2.62
LEAD_IN = 0.16
CANDY_WIDTH = 17.0
CANDY_WALL = 1.5  # Measured wall at the opening


def ring(z, half, radius):
    """Eight cubic Bezier segments around a rounded square, counterclockwise."""
    a = half - radius
    k = radius * 4 * (sqrt(2) - 1) / 3
    side = [(-a, -half), (-a/3, -half), (a/3, -half), (a, -half)]
    bend = [(a, -half), (a+k, -half), (half, -a-k), (half, -a)]
    result = []
    for _ in range(4):
        for segment in (side, bend):
            result.append([V(x, y, z) for x, y in segment])
        side, bend = [[(-y, x) for x, y in seg] for seg in (side, bend)]
    return result


def envelope(rows):
    """Control rows are (z, half-width, corner radius), from skirt to crown."""
    sections = [ring(*row) for row in rows]
    faces = []
    for curves in zip(*sections):
        patch = Part.BSplineSurface()
        n = len(curves)
        patch.buildFromPolesMultsKnots(list(curves), [n,n], [4,4], [0,1], [0,1],
                                       False, False, n-1, 3)
        face = patch.toShape()
        face.reverse()
        faces.append(face)
    for section in [sections[0], sections[-1]]:
        edges = []
        for points in section:
            curve = Part.BezierCurve()
            curve.setPoles(points)
            edges.append(curve.toShape())
        faces.append(Part.Face(Part.Wire(edges)))
    faces[-2].reverse()
    body = Part.makeSolid(Part.makeShell(faces))
    if body.Volume < 0:
        body.reverse()
    assert body.isValid() and body.isClosed()
    return body


def dish(body, height, radius, sag):
    sphere_r = (radius**2 + sag**2) / (2*sag)
    return body.cut(Part.makeSphere(sphere_r, V(0, 0, height + sphere_r - sag)))


def socket_wire(z, extra=0):
    a = ARM_WIDTH / 2 + extra
    b = CROSS_SPAN / 2 + extra
    outline = [(a,b),(-a,b),(-a,a),(-b,a),(-b,-a),(-a,-a),
               (-a,-b),(a,-b),(a,-a),(b,-a),(b,a),(a,a),(a,b)]
    return Part.makePolygon([V(x,y,z) for x,y in outline])


def with_mount(shell, ceiling):
    post = Part.makeCylinder(POST_RADIUS, ceiling + 0.08)
    post = post.makeChamfer(0.08, [e for e in post.Edges if e.BoundBox.ZMax < 0.001])
    mouth = Part.makeLoft([socket_wire(-0.02, LEAD_IN + 0.02),
                           socket_wire(LEAD_IN)], True, True)
    bore = Part.Face(socket_wire(LEAD_IN)).extrude(V(0,0,BORE_DEPTH-LEAD_IN))
    return shell.fuse(post).cut(mouth.fuse(bore)).removeSplitter()


def mahjong():
    outer = envelope([(0,9,1.65), (1.5,8.94,1.69), (3.3,8.81,1.72),
                      (5,8.68,1.74)])
    rim = [e for e in outer.Edges if e.BoundBox.ZMin > 4.99]
    outer = outer.makeFillet(0.58, rim)
    inner = envelope([(-0.2,7.99,1.16), (BORE_DEPTH,7.74,1.22)])
    inner = inner.makeFillet(0.28, [e for e in inner.Edges if e.BoundBox.ZMin > BORE_DEPTH - 0.01])
    return with_mount(dish(outer.cut(inner), 5, 7.58, 0.53), BORE_DEPTH)


def candy():
    # Gradually round the corners and roll the shoulder into a horizontal lip.
    half = CANDY_WIDTH / 2
    opening = half - CANDY_WALL
    outer = envelope([(0,half,1.95), (2.8,half,2.18), (5.6,8.38,3.36),
                      (8.35,7.93,4.4), (10,7.10,4.98), (10,5.62,4.88)])
    inner = envelope([(0,opening,0.65), (2.7,opening,0.85), (5.2,opening-0.12,1.86),
                      (7.1,6.42,2.90), (8.2,5.93,3.55), (8.2,5.05,3.95)])
    return with_mount(dish(outer.cut(inner), 10, 5.45, 0.36), 8.2)


def check_switch(shape, test_skirt=False):
    """Compare the cap to the project STEP at rest and at nominal travel."""
    switch = Part.read(str(SWITCH))
    stem = switch.Solids[-1]
    housing = Part.makeCompound(switch.Solids[:-1])
    seated = 8.60 - BORE_DEPTH
    cap = shape.copy()
    cap.translate(V(0, 0, seated))
    assert cap.common(stem).Volume < 1e-5, "Stem interference"
    for travel in (0.0, 3.2):
        sample = cap.copy()
        sample.translate(V(0, 0, -travel))
        overlap = sample.common(housing).Volume
        print(f"  travel {travel} mm, housing overlap {overlap:.6f} mm^3")
        if not test_skirt or travel == 0:
            assert overlap < 1e-5, "Housing interference"
    if test_skirt and overlap > 1e-5:
        # Preserve the measured wall even when this limits modeled travel.
        skirt = cap.cut(Part.makeCylinder(4, 10))
        lo, hi = 0., 3.2
        for _ in range(11):
            mid = (lo + hi) / 2
            probe = skirt.copy()
            probe.translate(V(0, 0, -mid))
            if probe.common(housing).Volume > 1e-6:
                hi = mid
            else:
                lo = mid
        print(f"  WARNING: skirt hits housing at about {hi:.3f} mm travel")


def save(name, shape, width, height):
    assert shape.isValid() and len(shape.Solids) == 1
    shape = shape.Solids[0]
    step, stl = (str(OUT / (name + ext)) for ext in (".step", ".stl"))
    shape.exportStep(step)
    solid = Part.read(step)
    assert solid.isValid() and len(solid.Solids) == 1 and solid.Solids[0].isClosed()
    box = solid.optimalBoundingBox()
    print(name, box, solid.Volume)
    assert max(abs(a-b) for a,b in zip((box.XLength,box.YLength,box.ZLength),
                                      (width,width,height))) < 0.001
    mesh = MeshPart.meshFromShape(Shape=shape, LinearDeflection=0.008,
                                  AngularDeflection=0.09, Relative=False)
    mesh.write(stl)
    check = Mesh.Mesh(stl)
    print("  triangles", check.CountFacets, "solid", check.isSolid(), "volume", check.Volume)
    assert check.isSolid() and abs(check.Volume/solid.Volume - 1) < 0.002
    if SWITCH.exists():
        check_switch(solid, test_skirt=name.startswith("Candy"))


if __name__ == "__main__":
    save("Chosfox_Mahjong_1U_White", mahjong(), 18, 5)
    save("Candy_Blank_1U", candy(), CANDY_WIDTH, 10)
