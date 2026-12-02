#!/usr/bin/env python3
"""Golden frames for the display boot cases (G1-G2).

  frames.py check-host DIR   the host test's PPMs (build/host/display/frames)
                             must match tests/boot/display/goldens
  frames.py record DIR       write the goldens from those PPMs (only after
                             looking at them: they are what we drew)
  frames.py diff A B OUT.png a failure as an image: differing pixels red,
                             the rest dimmed
  frames.py png IN.ppm OUT.png

Goldens are SHA-256 hashes of QEMU's screendump format (binary PPM, P6),
so a host frame and a QEMU screendump of the same pixels hash the same.
Our own code; standard library only.
"""
import hashlib
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
GOLDENS = os.path.join(HERE, "goldens")


def read_ppm(path):
    data = open(path, "rb").read()
    parts, pos = [], 0
    while len(parts) < 4:              # magic, width, height, maxval
        while data[pos:pos + 1].isspace():
            pos += 1
        start = pos
        while not data[pos:pos + 1].isspace():
            pos += 1
        parts.append(data[start:pos])
    if parts[0] != b"P6" or parts[3] != b"255":
        raise ValueError("%s: not a P6 PPM" % path)
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[pos + 1:pos + 1 + w * h * 3]


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, body):
        c = kind + body
        return struct.pack(">I", len(body)) + c + struct.pack(">I", zlib.crc32(c) & 0xffffffff)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)


def frames(d):
    return sorted(f for f in os.listdir(d) if f.endswith(".ppm"))


def main(argv):
    if len(argv) == 3 and argv[1] in ("check-host", "record"):
        d = argv[2]
        got = {f[:-4]: hashlib.sha256(open(os.path.join(d, f), "rb").read()).hexdigest() for f in frames(d)}
        if argv[1] == "record":
            with open(GOLDENS, "w") as out:
                out.write("# SHA-256 of each golden frame as QEMU's screendump writes it (binary PPM).\n")
                out.write("# Written by frames.py record from the host test's frames after checking them by eye.\n")
                for tag in sorted(got):
                    out.write("%s %s\n" % (tag, got[tag]))
            print("frames: %d goldens recorded" % len(got))
            return 0
        want = {}
        for line in open(GOLDENS):
            line = line.split("#", 1)[0].split()
            if len(line) == 2:
                want[line[0]] = line[1]
        bad = [t for t in got if want.get(t) != got[t]] + [t for t in want if t not in got]
        for t in bad:
            print("frames: %s: host %s, golden %s" % (t, got.get(t), want.get(t)))
        print("frames: %d host frames, %d goldens, %d differ" % (len(got), len(want), len(bad)))
        return 1 if bad else 0
    if len(argv) == 5 and argv[1] == "diff":
        wa, ha, a = read_ppm(argv[2])
        wb, hb, b = read_ppm(argv[3])
        if (wa, ha) != (wb, hb):
            print("frames: sizes differ: %dx%d and %dx%d" % (wa, ha, wb, hb))
            return 1
        out = bytearray(a)
        n = 0
        for i in range(0, len(a), 3):
            if a[i:i + 3] != b[i:i + 3]:
                out[i:i + 3] = b"\xff\x00\x00"
                n += 1
            else:
                out[i:i + 3] = bytes(v // 4 for v in a[i:i + 3])
        write_png(argv[4], wa, ha, bytes(out))
        print("frames: %d pixels differ" % n)
        return 1 if n else 0
    if len(argv) == 4 and argv[1] == "png":
        w, h, rgb = read_ppm(argv[2])
        write_png(argv[3], w, h, rgb)
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
