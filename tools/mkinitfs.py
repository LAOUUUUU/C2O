#!/usr/bin/env python3
"""Build the initial file system archive (format: kernel/include/initfs.h).

Usage: mkinitfs.py OUT ENTRY...
  dir:NAME            a directory
  file:NAME=SOURCE    a file with SOURCE's bytes
Parents must be listed before what's inside them. Our own tool."""
import struct
import sys


def pad(n):
    return b"\0" * ((8 - n % 8) % 8)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out, entries = sys.argv[1], []
    seen = set()
    for arg in sys.argv[2:]:
        kind, _, rest = arg.partition(":")
        if kind == "dir":
            name, data, t = rest, b"", 2
        elif kind == "file":
            name, _, src = rest.partition("=")
            with open(src, "rb") as f:
                data = f.read()
            t = 1
        else:
            sys.exit("mkinitfs: bad entry " + arg)
        parts = name.split("/")
        if not name or any(p in ("", ".", "..") or len(p) > 63 for p in parts) or len(name) >= 256:
            sys.exit("mkinitfs: bad name " + name)
        if len(parts) > 1 and "/".join(parts[:-1]) not in seen:
            sys.exit("mkinitfs: %s comes before its directory" % name)
        if name in seen:
            sys.exit("mkinitfs: %s twice" % name)
        seen.add(name)
        entries.append((t, name.encode(), data))
    blob = b"C2OINIT1" + struct.pack("<II", 1, len(entries))
    for t, name, data in entries:
        blob += struct.pack("<IIQ", t, len(name), len(data)) + name + pad(len(name)) + data + pad(len(data))
    with open(out, "wb") as f:
        f.write(blob)


main()
