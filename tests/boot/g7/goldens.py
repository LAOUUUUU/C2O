#!/usr/bin/env python3
"""Golden frames for the G7 boot cases (the text demo).

  goldens.py check DIR           the host replay's PPMs must match
                                 tests/boot/g7/goldens
  goldens.py record DIR [FILE]   write the goldens from those PPMs, into FILE
                                 if given (record the committed ones only
                                 after looking at the frames)

SHA-256 of QEMU's screendump format (binary PPM), as in
tests/boot/display/frames.py, whose png and diff commands work on these
frames too. Our own code; standard library only.
"""
import hashlib
import os
import sys

GOLDENS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "goldens")


def main(argv):
    if len(argv) not in (3, 4) or argv[1] not in ("check", "record") or (argv[1] == "check" and len(argv) != 3):
        print(__doc__)
        return 2
    d = argv[2]
    got = {f[:-4]: hashlib.sha256(open(os.path.join(d, f), "rb").read()).hexdigest()
           for f in sorted(os.listdir(d)) if f.endswith(".ppm")}
    if argv[1] == "record":
        path = argv[3] if len(argv) == 4 else GOLDENS
        with open(path, "w") as out:
            out.write("# SHA-256 of each golden frame as QEMU's screendump writes it (binary PPM).\n")
            out.write("# Written by goldens.py record from textdemo_replay's frames.\n")
            for tag in sorted(got):
                out.write("%s %s\n" % (tag, got[tag]))
        print("g7 goldens: %d recorded" % len(got))
        return 0
    want = {}
    for line in open(GOLDENS):
        parts = line.split("#", 1)[0].split()
        if len(parts) == 2:
            want[parts[0]] = parts[1]
    bad = [t for t in got if want.get(t) != got[t]] + [t for t in want if t not in got]
    for t in bad:
        print("g7 goldens: %s: host %s, golden %s" % (t, got.get(t), want.get(t)))
    print("g7 goldens: %d host frames, %d goldens, %d differ" % (len(got), len(want), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
