#!/usr/bin/env python3
"""Write a text stub (.tbd, TAPI version 4) for one of our own Mac
libraries (Mac track M2): its install name and the symbols it exports, so
programs can be linked against C2O's libSystem with clang + ld64.lld and no
Apple SDK. Generated from the dylib we just built (llvm-nm), never copied
from Apple's .tbd files. Our own code.

usage: mktbd.py DYLIB INSTALL_NAME OUT
"""
import os
import subprocess
import sys


def main(dylib, install_name, out):
    nm = os.environ.get("LLVM_NM", "llvm-nm")
    lines = subprocess.run([nm, "--extern-only", "--defined-only", "--just-symbol-name", dylib],
                           check=True, capture_output=True, text=True).stdout.split()
    syms = sorted(set(s for s in lines if s.startswith("_") and not s.startswith("__mh_")))
    if not syms:
        sys.exit(f"{dylib}: no exported symbols")
    body = ",\n                       ".join(f"'{s}'" for s in syms)
    text = f"""--- !tapi-tbd
tbd-version:     4
targets:         [ arm64-macos ]
install-name:    '{install_name}'
current-version: 1
compatibility-version: 1
exports:
  - targets:         [ arm64-macos ]
    symbols:         [ {body} ]
...
"""
    with open(out, "w") as f:
        f.write(text)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
