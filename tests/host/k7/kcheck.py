#!/usr/bin/env python3
"""The K7 kernel objects (built for aarch64 with the kernel's flags) may
only call these outside themselves: the kernel's own mem/str functions and
each other. Anything else (a compiler helper such as __multi3, a libc call)
would fail to link in part 2, so catch it now.
Usage: kcheck.py OBJ... Our own code."""
import subprocess, sys

ALLOWED = {
    "memcpy", "memset", "memcmp", "strcmp",
    "sha512_init", "sha512_update", "sha512_final", "sha512",
    "ed25519_verify_pieces", "c2sig_check",
}

bad = 0
for obj in sys.argv[1:]:
    out = subprocess.run(["llvm-nm", "-u", obj], check=True, capture_output=True, text=True).stdout
    for sym in (line.split()[-1] for line in out.splitlines() if line.strip()):
        if sym not in ALLOWED:
            print("%s calls %s" % (obj, sym))
            bad += 1
print("kcheck: %d objects, %s" % (len(sys.argv) - 1, "only allowed calls" if not bad else "%d bad calls" % bad))
sys.exit(1 if bad else 0)
