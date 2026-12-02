#!/usr/bin/env python3
"""Packs square PNGs into one .ico (PNG-compressed entries, Vista and later).

  python3 scripts/favicon-ico.py public/favicon.ico \\
      ../brand/png/c2o-mark-16.png ../brand/png/c2o-mark-32.png ../brand/png/c2o-mark-64.png

The site's favicon.ico holds the full C2O mark at 16, 32 and 64 px (Lao,
2026-12-01). Python standard library only.
"""
import struct
import sys


def main(out, sources):
    images = []
    for path in sources:
        data = open(path, "rb").read()
        if data[:8] != b"\x89PNG\r\n\x1a\n":
            raise SystemExit(f"{path}: not a PNG")
        width, height = struct.unpack(">II", data[16:24])
        if width != height or width > 256:
            raise SystemExit(f"{path}: {width}x{height}; icons are square, at most 256 px")
        images.append((width, data))
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = len(header) + 16 * len(images)
    entries = b""
    for width, data in images:
        size = width % 256  # 0 means 256
        entries += struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    with open(out, "wb") as f:
        f.write(header + entries + b"".join(data for _, data in images))


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__.strip())
    main(sys.argv[1], sys.argv[2:])
