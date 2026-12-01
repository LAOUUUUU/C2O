#!/usr/bin/env python3
"""Make broken copies of a pack for the boot tests. Our own code.
Usage: damage.py IN OUT payload|unsigned"""
import sys

data = bytearray(open(sys.argv[1], "rb").read())
if sys.argv[3] == "payload":
    poff = int.from_bytes(data[16:24], "little")
    data[poff + 40] ^= 0x01            # a byte inside the first file (the module)
elif sys.argv[3] == "unsigned":
    data[-80:] = bytes(80)             # no signature block at all
else:
    raise SystemExit("payload or unsigned")
open(sys.argv[2], "wb").write(bytes(data))
