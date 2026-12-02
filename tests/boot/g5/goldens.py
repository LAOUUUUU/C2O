#!/usr/bin/env python3
"""Golden frames for the G5 boot cases (the paint demo).

  goldens.py check DIR    the host replay's PPMs (build/host/g5/frames) must
                          match tests/boot/g5/goldens
  goldens.py record DIR   write the goldens from those PPMs (only after
                          looking at them: they are what paint drew)

SHA-256 of QEMU's screendump format (binary PPM), as in
tests/boot/display/frames.py, whose png and diff commands work on these
frames too. Our own code; standard library only.
"""
import hashlib
import os
import sys

GOLDENS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "goldens")


def main(argv):
    if len(argv) != 3 or argv[1] not in ("check", "record"):
        print(__doc__)
        return 2
    d = argv[2]
    got = {f[:-4]: hashlib.sha256(open(os.path.join(d, f), "rb").read()).hexdigest()
           for f in sorted(os.listdir(d)) if f.endswith(".ppm")}
    if argv[1] == "record":
        with open(GOLDENS, "w") as out:
            out.write("# SHA-256 of each golden frame as QEMU's screendump writes it (binary PPM).\n")
            out.write("# Written by goldens.py record from paint_replay's frames after checking them by eye.\n")
            for tag in sorted(got):
                out.write("%s %s\n" % (tag, got[tag]))
        print("g5 goldens: %d recorded" % len(got))
        return 0
    want = {}
    for line in open(GOLDENS):
        parts = line.split("#", 1)[0].split()
        if len(parts) == 2:
            want[parts[0]] = parts[1]
    bad = [t for t in got if want.get(t) != got[t]] + [t for t in want if t not in got]
    for t in bad:
        print("g5 goldens: %s: host %s, golden %s" % (t, got.get(t), want.get(t)))
    print("g5 goldens: %d host frames, %d goldens, %d differ" % (len(got), len(want), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
