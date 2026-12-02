"""Tiny PNG reader/writer (8-bit RGB/RGBA, no interlace) and an ICO
writer, standard library only. Used to check small sizes and to pack
favicon.ico from exported PNGs."""
from __future__ import annotations

import struct
import zlib


def read(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    pos, idat, w = 8, b"", 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and interlace == 0 and ctype in (2, 6), (path, depth, ctype, interlace)
            bpp = 4 if ctype == 6 else 3
        elif kind == b"IDAT":
            idat += body
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    px = []
    for line in rows:
        r = []
        for x in range(w):
            q = line[x * bpp:(x + 1) * bpp]
            r.append(tuple(q) if bpp == 4 else (q[0], q[1], q[2], 255))
        px.append(r)
    return px


def write(path, px):
    h, w = len(px), len(px[0])
    raw = b"".join(b"\x00" + bytes(c for p in row for c in p) for row in px)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def over(px, bg):
    out = []
    for row in px:
        r = []
        for (cr, cg, cb, a) in row:
            r.append(tuple((c * a + k * (255 - a) + 127) // 255 for c, k in zip((cr, cg, cb), bg)) + (255,))
        out.append(r)
    return out


def scale(px, k):
    return [[p for p in row for _ in range(k)] for row in px for _ in range(k)]


def place(canvas, px, x0, y0):
    for y, row in enumerate(px):
        for x, p in enumerate(row):
            canvas[y0 + y][x0 + x] = p


def ico(path, pngs):
    """Pack PNG files (square, <= 256 px) into one .ico."""
    blobs = [open(p, "rb").read() for p in pngs]
    sizes = [struct.unpack(">II", b[16:24]) for b in blobs]
    head = struct.pack("<HHH", 0, 1, len(blobs))
    off = 6 + 16 * len(blobs)
    entries = b""
    for b, (w, h) in zip(blobs, sizes):
        entries += struct.pack("<BBBBHHII", w % 256, h % 256, 0, 0, 1, 32, len(b), off)
        off += len(b)
    with open(path, "wb") as f:
        f.write(head + entries + b"".join(blobs))
