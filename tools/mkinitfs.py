#!/usr/bin/env python3
"""Build the initial file system archive (format: kernel/include/initfs.h).

Usage: mkinitfs.py OUT ENTRY...
  dir:NAME            a directory
  file:NAME=SOURCE    a file with SOURCE's bytes
  link:NAME=TARGET    a symbolic link; TARGET (from the link's directory, or
                      from the root with a / first) has to be in the archive
Parents must be listed before what's inside them. Our own tool."""
import posixpath
import struct
import sys


def pad(n):
    return b"\0" * ((8 - n % 8) % 8)


def leads(kinds, links, name):
    """Does the link end at something in the archive?"""
    for _ in range(8):
        at = posixpath.normpath(posixpath.join("/", posixpath.dirname(name), links[name]))[1:]
        if at not in kinds:
            return False
        if kinds[at] != 3:
            return not links[name].startswith("../" * (name.count("/") + 1))   # not out at the top
        name = at
    return False


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out, entries = sys.argv[1], []
    kinds, links = {}, {}
    for arg in sys.argv[2:]:
        kind, _, rest = arg.partition(":")
        if kind == "dir":
            name, data, t = rest, b"", 2
        elif kind == "file":
            name, _, src = rest.partition("=")
            with open(src, "rb") as f:
                data = f.read()
            t = 1
        elif kind == "link":
            name, _, target = rest.partition("=")
            data, t = target.encode(), 3
            if not data or len(data) >= 4096:
                sys.exit("mkinitfs: bad target in " + arg)
            links[name] = target
        else:
            sys.exit("mkinitfs: bad entry " + arg)
        parts = name.split("/")
        if not name or any(p in ("", ".", "..") or len(p) > 63 for p in parts) or len(name) >= 256:
            sys.exit("mkinitfs: bad name " + name)
        if len(parts) > 1 and kinds.get("/".join(parts[:-1])) != 2:
            sys.exit("mkinitfs: %s comes before its directory" % name)
        if name in kinds:
            sys.exit("mkinitfs: %s twice" % name)
        kinds[name] = t
        entries.append((t, name.encode(), data))
    for name in links:
        if not leads(kinds, links, name):
            sys.exit("mkinitfs: %s leads to %s, which isn't there" % (name, links[name]))
    blob = b"C2OINIT1" + struct.pack("<II", 2, len(entries))
    for t, name, data in entries:
        blob += struct.pack("<IIQ", t, len(name), len(data)) + name + pad(len(name)) + data + pad(len(data))
    with open(out, "wb") as f:
        f.write(blob)


main()
