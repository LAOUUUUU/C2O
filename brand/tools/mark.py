"""The C2O mark: two hexagons and the letters C, 2, O, built from lines
and circular arcs (geom.py). Every size and position is a parameter so
variants can be compared; the chosen one is FINAL at the bottom.

Units: a hexagon has circumradius R = 130 (centre to corner), so the
mark is 2R = 260 tall. Hexagons stand on a corner (pointy top).
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field, replace

from geom import Arc, Line, add, bbox, circle, clip_shape, half, poly, reverse, translate, u

STEEL = "#A8B9CC"
BLUE = "#00599C"
NAVY = "#003F7A"   # the overlap, drawn as its own region
INK = "#0E1B2C"
WHITE = "#FFFFFF"
BLACK = "#000000"

R = 130.0
A = R * math.sqrt(3) / 2  # apothem: centre to a flat side (112.58)


@dataclass
class Params:
    d: float = 0.0          # distance between hexagon centres (0: solve so the 2 is centred)
    cross: float = 16.0     # how far the C's tips reach past the overlap's left side
    g1: float = 16.0        # gap C tips -> 2
    g2: float = 13.0        # gap 2 -> O
    cond: float = 0.78      # condensed letters: half-width / half-height
    cap: float = 84.0       # height of the 2 (baseline to top)
    stroke: float = 20.0    # stroke weight of every letter
    over: float = 2.0       # round letters overshoot top and bottom by this
    margin: float = 28.0    # C's left and O's right edge to the hexagon side
    c_cut: str = "radial"   # radial | vertical
    c_theta: float = 30.0   # radial cut angle (C aperture half-angle)
    c_dx: float = 0.0       # nudge the C
    o_dx: float = 0.0
    two_dx: float = 0.0
    two_w: float = 0.72     # width of the 2 / cap
    two_spine: float = 60.0  # spine angle below horizontal
    two_term: float = 150.0  # angle of the 2's top terminal cut
    letters: str = "round"  # round | hex | mixed (round C and 2, hex O)
    two_scale: float = 1.0   # < 1: a smaller 2 standing on the baseline
    c_colour: str = NAVY     # C on the steel side
    c_cross: str = WHITE     # C where it crosses into the overlap
    two_colour: str = WHITE
    o_colour: str = WHITE
    c_bold: float = 0.0      # extra weight for the C (dark on light looks thinner)
    label: str = ""


def fields(p: Params):
    ca = (A, R)
    cb = (A + p.d, R)
    hex_a = poly([add(ca, u(-90 + 60 * k), R) for k in range(6)])
    hex_b = poly([add(cb, u(-90 + 60 * k), R) for k in range(6)])
    xl, xr, mid = cb[0] - A, ca[0] + A, (ca[0] + cb[0]) / 2
    dd = p.d * R / (4 * A)
    overlap = poly([(xl, R / 2), (mid, dd), (xr, R / 2), (xr, 3 * R / 2), (mid, 2 * R - dd), (xl, 3 * R / 2)])
    return {"hexA": [hex_a], "hexB": [hex_b], "overlap": [overlap], "xl": xl, "xr": xr, "mid": mid,
            "W": 2 * A + p.d}


# ---- letters ---------------------------------------------------------------

def round_c(c, ro, ri, cut, theta):
    if cut == "radial":
        t = theta
        o = lambda a: add(c, u(a), ro)
        i = lambda a: add(c, u(a), ri)
        return [[Arc(c, ro, -t, t - 360), Line(o(t), i(t)), Arc(c, ri, t - 360, -t), Line(i(-t), o(-t))]]
    # vertical cut: the terminals end on a vertical line, parallel to the hexagon sides
    x = ro * math.cos(math.radians(theta))
    ao, ai = math.degrees(math.acos(x / ro)), math.degrees(math.acos(min(x / ri, 0.999)))
    o = lambda a: add(c, u(a), ro)
    i = lambda a: add(c, u(a), ri)
    return [[Arc(c, ro, -ao, ao - 360), Line(o(ao), i(ai)), Arc(c, ri, ai - 360, -ai), Line(i(-ai), o(-ao))]]


def round_o(c, ro, ri):
    return [circle(c, ro), reverse(circle(c, ri))]


def round_two(cx, top, bottom, width, s, spine, term):
    ro = width / 2
    c = (cx, top + ro)
    ri = ro - s
    at = 90 - spine                       # where the spine leaves the bowl, tangent
    d = (-math.cos(math.radians(spine)), math.sin(math.radians(spine)))
    to, ti = add(c, u(at), ro), add(c, u(at), ri)
    yb = bottom - s
    a = add(to, d, (yb - to[1]) / d[1])
    b = add(ti, d, (yb - ti[1]) / d[1])
    xl, xr = cx - ro, cx + ro
    assert b[0] > xl and a[0] < xr, ("2 base too short", b, a)
    pts = [a, (xr, yb), (xr, bottom), (xl, bottom), (xl, yb), b]
    ring = [Arc(c, ro, term, 360 + at), Line(to, a)]
    ring += [Line(p, q) for p, q in zip(pts, pts[1:])]
    ring += [Line(b, ti), Arc(c, ri, 360 + at, term), Line(add(c, u(term), ri), add(c, u(term), ro))]
    return [ring]


def stadium_o(c, a, hh, s):
    """Condensed O: half-width a, half-height hh (round ends of radius a)."""
    h = hh - a
    def ring(r):
        t, b = (c[0], c[1] - h), (c[0], c[1] + h)
        return [Arc(t, r, 180, 360), Line(add(t, (r, 0)), add(b, (r, 0))), Arc(b, r, 0, 180),
                Line(add(b, (-r, 0)), add(t, (-r, 0)))]
    return [ring(a), reverse(ring(a - s))]


def stadium_c(c, a, hh, s, theta):
    h = hh - a
    t, b = (c[0], c[1] - h), (c[0], c[1] + h)
    ri = a - s
    return [[Arc(t, a, -theta, -180), Line(add(t, (-a, 0)), add(b, (-a, 0))), Arc(b, a, 180, theta),
             Line(add(b, u(theta), a), add(b, u(theta), ri)), Arc(b, ri, theta, 180),
             Line(add(b, (-ri, 0)), add(t, (-ri, 0))), Arc(t, ri, -180, -theta),
             Line(add(t, u(-theta), ri), add(t, u(-theta), a))]]


def hex_pts(c, r, start=-90.0):
    return [add(c, u(start + 60 * k), r) for k in range(6)]


def hex_o(c, ro, s):
    ri = (ro * math.cos(math.radians(30)) - s) / math.cos(math.radians(30))
    return [poly(hex_pts(c, ro)), reverse(poly(hex_pts(c, ri)))]


def hex_c(c, ro, s):
    ri = (ro * math.cos(math.radians(30)) - s) / math.cos(math.radians(30))
    o = [add(c, u(a), ro) for a in (-30, -90, -150, 150, 90, 30)]
    i = [add(c, u(a), ri) for a in (30, 90, 150, 210, 270, 330)]
    return [poly(o + i)]


def stroke_polyline(pts, s):
    """Outline of a polyline stroked s wide, butt ends, mitre joins."""
    h = s / 2
    dirs = []
    for p, q in zip(pts, pts[1:]):
        L = math.hypot(q[0] - p[0], q[1] - p[1])
        dirs.append(((q[0] - p[0]) / L, (q[1] - p[1]) / L))
    norms = [(-dy, dx) for dx, dy in dirs]

    def side(sign):
        out = [add(pts[0], norms[0], sign * h)]
        for k in range(1, len(pts) - 1):
            n0, n1 = norms[k - 1], norms[k]
            m = (n0[0] + n1[0], n0[1] + n1[1])
            ml = math.hypot(*m)
            m = (m[0] / ml, m[1] / ml)
            cosh = m[0] * n1[0] + m[1] * n1[1]
            out.append(add(pts[k], m, sign * h / cosh))
        out.append(add(pts[-1], norms[-1], sign * h))
        return out

    return [poly(side(1) + side(-1)[::-1])]


def hex_two(cx, top, bottom, width, s):
    # centreline: upper half of a pointy-top hexagon, a short right side,
    # a diagonal to the bottom left, the base
    rc = (width - s) / (2 * math.cos(math.radians(30)))
    c = (cx, top + s / (2 * math.cos(math.radians(30))) + rc)  # outer top corner sits on `top`
    ul, t, ur, lr = (add(c, u(a), rc) for a in (-150, -90, -30, 30))
    bl = (cx - width / 2 + s / 2, bottom - s / 2)
    br = (cx + width / 2, bottom - s / 2)
    shape = stroke_polyline([ul, t, ur, lr, bl, br], s)
    return half(shape, "x", cx - width / 2, "gt")


# ---- the whole mark ----------------------------------------------------------

def letters(p: Params):
    """C, 2 and O built around x = 0, y = R (the mark's middle line)."""
    s, cap = p.stroke, p.cap
    top, bottom = R - cap / 2, R + cap / 2
    ro = cap / 2 + p.over
    ri = ro - s
    if p.letters == "hex":
        c = hex_c((0, R), ro, s)
    elif p.letters == "condensed":
        c = stadium_c((0, R), p.cond * ro, ro, s, p.c_theta)
    else:
        c = round_c((0, R), ro + p.c_bold / 2, ri - p.c_bold / 2, p.c_cut, p.c_theta)
    if p.letters == "hex":
        o = hex_o((0, R), ro, s)
    elif p.letters == "condensed":
        o = stadium_o((0, R), p.cond * ro, ro, s)
    else:
        o = round_o((0, R), ro, ri)
    tcap = cap * p.two_scale
    tw = tcap * p.two_w
    if p.letters == "hex":
        two = hex_two(0, bottom - tcap, bottom, tw, s)
    else:
        two = round_two(0, bottom - tcap - p.over * p.two_scale, bottom, tw, s, p.two_spine, p.two_term)
    return c, two, o


def layout(p: Params):
    """Place the letters: C's right tips cross the overlap's left side by
    `cross`, then gap g1, the 2, gap g2, the O. The hexagon distance d is
    chosen so the 2 sits in the middle of the overlap."""
    c, two, o = letters(p)
    bc, b2, bo = bbox(c), bbox(two), bbox(o)
    w2 = b2[2] - b2[0]
    d = p.d if p.d else 2 * (A - p.cross - p.g1 - w2 / 2)
    xl = d
    cx = xl + p.cross - bc[2]
    tx = xl + p.cross + p.g1 - b2[0]
    ox = tx + b2[2] + p.g2 - bo[0]
    return d, translate(c, cx + p.c_dx, 0), translate(two, tx + p.two_dx, 0), translate(o, ox + p.o_dx, 0)


def build(p: Params):
    d, cshape, two, oshape = layout(p)
    f = fields(replace(p, d=d))
    W, xl = f["W"], f["xl"]
    pieces = [("hexA", f["hexA"], STEEL), ("hexB", f["hexB"], BLUE), ("overlap", f["overlap"], NAVY)]
    # C split on the overlap's left side: one colour on steel, another inside
    c_left, c_right = half(cshape, "x", xl, "lt"), []
    for side in ("lt", "gt"):
        c_right += half(half(cshape, "y", R, side), "x", xl, "gt")
    pieces.append(("C-steel", c_left, p.c_colour))
    if c_right:
        pieces.append(("C-overlap", c_right, p.c_cross))
    pieces.append(("2", two, p.two_colour))
    pieces.append(("O", oshape, p.o_colour))
    return pieces, W, 2 * R


def build_small():
    """The small mark: the two hexagons close together (centres 0.46 R
    apart) and one white hex C in their overlap, drawn like the C of the
    full mark but larger. Used where three letters can't be read
    (favicons, tray icons)."""
    d = SMALL_D
    f = fields(Params(d=d))
    ro, s = SMALL_C_R, SMALL_C_R * FINAL.stroke / (FINAL.cap / 2 + FINAL.over)
    c = hex_c((0, R), ro, s)
    b = bbox(c)
    mid = A + d / 2
    c = translate(c, mid - (b[0] + b[2]) / 2 + SMALL_C_DX, 0)
    pieces = [("hexA", f["hexA"], STEEL), ("hexB", f["hexB"], BLUE), ("overlap", f["overlap"], NAVY),
              ("C", c, WHITE)]
    return pieces, f["W"], 2 * R


def report(p: Params):
    pieces, W, H = build(p)
    shapes = dict((n, s) for n, s, _ in pieces)
    d = W - 2 * A
    bc = bbox(shapes["C-steel"] + shapes.get("C-overlap", []))
    b2, bo = bbox(shapes["2"]), bbox(shapes["O"])
    return (f"{p.label}: d={d:.1f} W={W:.1f} left margin={bc[0]:.1f} right margin={W - bo[2]:.1f} "
            f"C tip past seam={bc[2] - d:.1f} O into overlap={2 * A - bo[0]:.1f} "
            f"gaps {b2[0] - bc[2]:.1f}/{bo[0] - b2[2]:.1f} 2 centre off={(b2[0] + b2[2]) / 2 - (A + d / 2):.1f}")


VARIANTS = {
    "1": Params(label="1  White knockout", cap=80, stroke=19, c_theta=40, cross=12, g1=20, g2=13),
    "2": Params(label="2  Swap knockout", cap=80, stroke=19, c_theta=40, cross=12, g1=18, g2=13, c_cross=STEEL),
    "3": Params(label="3  Navy C", cap=80, stroke=19, c_theta=40, cross=-4, g1=20, g2=13, c_cross=NAVY),
    "4": Params(label="4  Hex letters, swap", letters="hex", cap=80, stroke=19, cross=14, g1=16, g2=14, c_cross=STEEL),
    "5": Params(label="5  Ink knockout", cap=80, stroke=19, c_theta=40, cross=12, g1=20, g2=13, c_colour=INK),
    "6": Params(label="6  Steel in the overlap", cap=80, stroke=19, c_theta=40, cross=12, g1=18, g2=13,
                c_cross=STEEL, two_colour=STEEL),
}

# Refined: the strongest three, with optical fixes (the dark C a little
# heavier, the tips reaching further in).
REFINED = {
    "A": Params(label="A  Knockout, white tips", cap=80, stroke=19, c_bold=1.5, c_theta=40, cross=15, g1=19, g2=13),
    "B": Params(label="B  Knockout, steel tips", cap=80, stroke=19, c_bold=1.5, c_theta=40, cross=15, g1=17, g2=13,
                c_cross=STEEL),
    "C": Params(label="C  Hex letters", letters="hex", cap=80, stroke=19, cross=15, g1=16, g2=14, c_cross=STEEL),
    "D": Params(label="D  Navy C", cap=80, stroke=19, c_bold=1.5, c_theta=40, cross=-4, g1=20, g2=13, c_cross=NAVY),
}

# Lao's pick (2026-12-01): option C, hex letters, with the C white where
# it crosses into the overlap.
FINAL = replace(REFINED["C"], c_cross=WHITE, g1=18, label="C2O")
SMALL_D = 0.46 * R      # the small mark keeps the first Twin hex spacing
SMALL_C_R = 54.0        # its C: corner radius (height 2 x 54 = 108 of 260)
SMALL_C_DX = 4.0        # nudged right: the open side looks lighter

if __name__ == "__main__":
    for k, v in VARIANTS.items():
        print(report(v))
