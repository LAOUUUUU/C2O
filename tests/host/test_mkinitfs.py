#!/usr/bin/env python3
"""Tests of tools/mkinitfs.py: the archive's bytes, and what it refuses to
build. test_initfs reads the real archive with the kernel's own parser.
Our own code."""
import os
import struct
import subprocess
import sys
import tempfile

TOOL = os.path.join(os.path.dirname(__file__), "..", "..", "tools", "mkinitfs.py")
checks = fails = 0


def check(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1
        print("test_mkinitfs: FAIL " + what, file=sys.stderr)


with tempfile.TemporaryDirectory() as d:
    out, prog = os.path.join(d, "a.img"), os.path.join(d, "prog")
    with open(prog, "wb") as f:
        f.write(b"hello")

    def build(*entries):
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([sys.executable, "-I", TOOL, out, *entries], capture_output=True, text=True)
        return r.returncode, r.stderr

    f_c2o = "file:bin/c2o=" + prog
    rc, err = build("dir:bin", f_c2o, "link:bin/ping=c2o", "link:bin/up=../bin/c2o", "link:abs=/bin/c2o")
    check(rc == 0, "a good archive: " + err)
    if rc == 0:
        with open(out, "rb") as f:
            b = f.read()
        want = b"C2OINIT1" + struct.pack("<II", 2, 5)
        want += struct.pack("<IIQ", 2, 3, 0) + b"bin".ljust(8, b"\0")
        want += struct.pack("<IIQ", 1, 7, 5) + b"bin/c2o".ljust(8, b"\0") + b"hello".ljust(8, b"\0")
        want += struct.pack("<IIQ", 3, 8, 3) + b"bin/ping" + b"c2o".ljust(8, b"\0")
        want += struct.pack("<IIQ", 3, 6, 10) + b"bin/up".ljust(8, b"\0") + b"../bin/c2o".ljust(16, b"\0")
        want += struct.pack("<IIQ", 3, 3, 8) + b"abs".ljust(8, b"\0") + b"/bin/c2o"
        check(b == want, "the bytes")
    # A link may come before what it leads to.
    check(build("dir:bin", "link:bin/ping=c2o", f_c2o)[0] == 0, "a link first")
    for what, entries in {
        "leads nowhere": ["dir:bin", "link:bin/ping=c2o"],
        "leads out of the archive": ["dir:bin", f_c2o, "link:bin/ping=../../bin/c2o"],
        "no target": ["dir:bin", "link:bin/ping="],
        "no = at all": ["dir:bin", "link:bin/ping"],
        "a target too long": ["dir:bin", f_c2o, "link:bin/l=" + "./" * 2047 + "c2o"],
        "twice": ["dir:bin", f_c2o, "link:bin/c2o=c2o"],
        "a link to itself": ["dir:bin", "link:bin/a=a"],
        "two links in a ring": ["dir:bin", "link:bin/a=b", "link:bin/b=a"],
        "inside a link": ["dir:bin", "link:b=bin", "file:b/x=" + prog],
        "inside a file": ["dir:bin", f_c2o, "file:bin/c2o/x=" + prog],
        "a bad name": ["dir:bin", f_c2o, "link:bin/../ping=c2o"],
        "a kind it doesn't know": ["node:x"],
    }.items():
        rc, err = build(*entries)
        check(rc != 0 and err.startswith("mkinitfs: ") and not os.path.exists(out), what)

print("mkinitfs: %d checks, %d failed" % (checks, fails))
sys.exit(1 if fails else 0)
