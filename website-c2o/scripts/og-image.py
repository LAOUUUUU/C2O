#!/usr/bin/env python3
"""Draws public/assets/og.png (1200 x 630), the image link previews show: the
full C2O mark centred on black.

  python3 scripts/og-image.py ../brand/c2o-mark-geometry.json public/assets/og.png

The mark's geometry file lists every region as straight-edged polygons in
paint order (brand/README.md, "Coordinates"), so a plain even-odd polygon
fill draws it exactly; 4 x 4 samples per pixel smooth the edges. Python
standard library only.
"""
import json
import struct
import sys
import zlib

WIDTH, HEIGHT = 1200, 630
MARK_HEIGHT = 300          # px; clear space well over a quarter of it on every side
SAMPLES = 4                # per pixel, each way
BACKGROUND = (0, 0, 0)


def rgb(hex_colour):
    h = hex_colour.lstrip("#")
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


def coverage(rings, x0, y0, x1, y1):
    """Fraction of each pixel in [x0, x1) x [y0, y1) inside the rings (even-odd)."""
    edges = [(a, b) for ring in rings for a, b in zip(ring, ring[1:] + ring[:1]) if a[1] != b[1]]
    cover = {}
    for py in range(y0, y1):
        for j in range(SAMPLES):
            y = py + (j + 0.5) / SAMPLES
            xs = sorted(ax + (y - ay) * (bx - ax) / (by - ay)
                        for (ax, ay), (bx, by) in edges if min(ay, by) <= y < max(ay, by))
            for left, right in zip(xs[0::2], xs[1::2]):
                # Sample columns x = px + (i + 0.5) / SAMPLES with left <= x < right.
                first = max(int(left * SAMPLES - 0.5 + 0.999999), x0 * SAMPLES)
                last = min(int(right * SAMPLES - 0.5 + 0.999999), x1 * SAMPLES)
                for s in range(first, last):
                    key = (s // SAMPLES, py)
                    cover[key] = cover.get(key, 0) + 1
    return {k: n / (SAMPLES * SAMPLES) for k, n in cover.items()}


def main(geometry_path, out_path):
    mark = json.load(open(geometry_path))["full"]
    scale = MARK_HEIGHT / mark["height"]
    left = (WIDTH - mark["width"] * scale) / 2
    top = (HEIGHT - MARK_HEIGHT) / 2
    pixels = [[list(BACKGROUND) for _ in range(WIDTH)] for _ in range(HEIGHT)]
    for name in mark["paint_order"]:
        region = mark["regions"][name]
        if region.get("fill_rule", "evenodd") != "evenodd":
            raise SystemExit(f"{name}: only even-odd fills are supported")
        rings = [[(left + x * scale, top + y * scale) for x, y in ring] for ring in region["rings"]]
        xs = [x for ring in rings for x, _ in ring]
        ys = [y for ring in rings for _, y in ring]
        colour = rgb(region["colour"])
        box = (int(min(xs)), int(min(ys)), int(max(xs)) + 1, int(max(ys)) + 1)
        for (px, py), a in coverage(rings, *box).items():
            p = pixels[py][px]
            for c in range(3):
                p[c] = p[c] * (1 - a) + colour[c] * a
    raw = b"".join(b"\0" + bytes(round(v) for p in row for v in p) for row in pixels)
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    with open(out_path, "wb") as f:
        f.write(png)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.strip())
    main(sys.argv[1], sys.argv[2])
