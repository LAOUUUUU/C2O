"""Exact outlines for the C2O mark: lines and circular arcs, no fonts.

Coordinates are y-down (as in SVG). An angle a names the point
c + r * (cos a, sin a), so increasing angles run clockwise on screen.
A ring is a closed list of segments; a shape is a list of rings filled
with the even-odd rule.
"""
from __future__ import annotations

import math
from dataclasses import dataclass

EPS = 1e-9


def u(deg: float) -> tuple[float, float]:
    r = math.radians(deg)
    return math.cos(r), math.sin(r)


def add(p, q, k=1.0):
    return p[0] + k * q[0], p[1] + k * q[1]


@dataclass
class Line:
    p0: tuple[float, float]
    p1: tuple[float, float]

    def start(self):
        return self.p0

    def end(self):
        return self.p1

    def at(self, t):
        return self.p0[0] + (self.p1[0] - self.p0[0]) * t, self.p0[1] + (self.p1[1] - self.p0[1]) * t

    def split(self, ts):
        pts = [self.p0] + [self.at(t) for t in ts] + [self.p1]
        return [Line(a, b) for a, b in zip(pts, pts[1:])]

    def crossings(self, n, k):
        """Parameters t in (0,1) where n.p = k."""
        f0 = n[0] * self.p0[0] + n[1] * self.p0[1] - k
        f1 = n[0] * self.p1[0] + n[1] * self.p1[1] - k
        if (f0 < -EPS and f1 > EPS) or (f0 > EPS and f1 < -EPS):
            return [f0 / (f0 - f1)]
        return []

    def mid(self):
        return self.at(0.5)

    def flat(self, step):
        return [self.p1]


@dataclass
class Arc:
    c: tuple[float, float]
    r: float
    a0: float  # degrees
    a1: float

    def start(self):
        return add(self.c, u(self.a0), self.r)

    def end(self):
        return add(self.c, u(self.a1), self.r)

    def at(self, t):
        return add(self.c, u(self.a0 + (self.a1 - self.a0) * t), self.r)

    def split(self, ts):
        angs = [self.a0] + [self.a0 + (self.a1 - self.a0) * t for t in ts] + [self.a1]
        return [Arc(self.c, self.r, a, b) for a, b in zip(angs, angs[1:])]

    def crossings(self, n, k):
        nl = math.hypot(*n)
        v = (k - (n[0] * self.c[0] + n[1] * self.c[1])) / (self.r * nl)
        if abs(v) >= 1:
            return []
        phi = math.degrees(math.atan2(n[1], n[0]))
        da = math.degrees(math.acos(v))
        lo, hi = sorted((self.a0, self.a1))
        out = []
        for base in (phi + da, phi - da):
            for m in range(-3, 4):
                a = base + 360 * m
                if lo + 1e-7 < a < hi - 1e-7:
                    out.append((a - self.a0) / (self.a1 - self.a0))
        return sorted(set(round(t, 12) for t in out))

    def mid(self):
        return self.at(0.5)

    def flat(self, step):
        n = max(1, math.ceil(abs(self.a1 - self.a0) / step))
        return [self.at(i / n) for i in range(1, n + 1)]


def poly(points):
    return [Line(a, b) for a, b in zip(points, points[1:] + points[:1])]


def circle(c, r):
    return [Arc(c, r, -90, 270)]


def reverse(ring):
    out = []
    for s in reversed(ring):
        out.append(Line(s.p1, s.p0) if isinstance(s, Line) else Arc(s.c, s.r, s.a1, s.a0))
    return out


def clip_ring(ring, n, k):
    """Keep the part of ring where n.p <= k. Exits are joined to the next
    entry along the line, so a ring must cross the line at most twice
    (split it first otherwise)."""
    parts = []
    for s in ring:
        ts = s.crossings(n, k)
        parts.extend(s.split(ts) if ts else [s])

    def inside(seg):
        m = seg.mid()
        return n[0] * m[0] + n[1] * m[1] - k <= 1e-9

    flags = [inside(s) for s in parts]
    if all(flags):
        return ring
    if not any(flags):
        return None
    # rotate so we start at the first inside segment after an outside one
    i0 = next(i for i in range(len(parts)) if flags[i] and not flags[i - 1])
    parts = parts[i0:] + parts[:i0]
    flags = flags[i0:] + flags[:i0]
    out = []
    pending_exit = None
    for s, f in zip(parts, flags):
        if f:
            if pending_exit is not None:
                out.append(Line(pending_exit, s.start()))
                pending_exit = None
            out.append(s)
        elif pending_exit is None:
            pending_exit = s.start()
    if pending_exit is not None:
        out.append(Line(pending_exit, out[0].start()))
    return out


def clip_shape(shape, n, k):
    out = []
    for ring in shape:
        r = clip_ring(ring, n, k)
        if r:
            out.append(r)
    return out


def half(shape, axis, value, keep):
    """keep: 'lt' or 'gt' side of x=value (axis 'x') or y=value."""
    n = (1.0, 0.0) if axis == "x" else (0.0, 1.0)
    if keep == "gt":
        n = (-n[0], -n[1])
        value = -value
    return clip_shape(shape, n, value)


# ---- output -------------------------------------------------------------

def fmt(v):
    s = f"{v:.3f}".rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def svg_d(shape, ox=0.0, oy=0.0, scale=1.0):
    out = []
    for ring in shape:
        p = ring[0].start()
        out.append(f"M{fmt((p[0] - ox) * scale)} {fmt((p[1] - oy) * scale)}")
        for s in ring:
            if isinstance(s, Line):
                q = s.p1
                out.append(f"L{fmt((q[0] - ox) * scale)} {fmt((q[1] - oy) * scale)}")
            else:
                sweep = abs(s.a1 - s.a0)
                pieces = max(1, math.ceil(sweep / 179.0))
                for i in range(pieces):
                    a = s.a0 + (s.a1 - s.a0) * (i + 1) / pieces
                    q = add(s.c, u(a), s.r)
                    flag = 1 if s.a1 > s.a0 else 0
                    rr = fmt(s.r * scale)
                    out.append(f"A{rr} {rr} 0 0 {flag} {fmt((q[0] - ox) * scale)} {fmt((q[1] - oy) * scale)}")
        out.append("Z")
    return " ".join(out)


def flatten(shape, step=2.0):
    return [[r[0].start()] + [p for s in r for p in s.flat(step)][:-1] for r in shape]


def bbox(shape):
    pts = [p for ring in flatten(shape, 1.0) for p in ring]
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return min(xs), min(ys), max(xs), max(ys)


# ---- colour ---------------------------------------------------------------

def lum(hexc):
    h = hexc.lstrip("#")
    out = 0.0
    for i, w in zip((0, 2, 4), (0.2126, 0.7152, 0.0722)):
        c = int(h[i:i + 2], 16) / 255
        c = c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
        out += w * c
    return out


def contrast(a, b):
    la, lb = sorted((lum(a), lum(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


def translate(shape, dx, dy):
    out = []
    for ring in shape:
        r = []
        for s in ring:
            if isinstance(s, Line):
                r.append(Line((s.p0[0] + dx, s.p0[1] + dy), (s.p1[0] + dx, s.p1[1] + dy)))
            else:
                r.append(Arc((s.c[0] + dx, s.c[1] + dy), s.r, s.a0, s.a1))
        out.append(r)
    return out
