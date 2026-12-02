#!/usr/bin/env python3
"""Reference QR matrices for test_qr.c from an independent encoder (the
`qrcode` Python package, used only as a test oracle when it is installed;
none of its code is in C2O).

stdin, one job per line:  VERSION L|M MASK MODE:HEX [MODE:HEX ...]
  MODE is n (numeric), a (alphanumeric) or b (byte); HEX is the segment's
  bytes in hex (may be empty).
stdout, per job: SIZE lines of '#'/'.', then an empty line.
Exit 3 if the package is missing (the test then skips this oracle)."""
import sys

try:
    import qrcode
    import qrcode.util as u
except ImportError:
    sys.exit(3)

MODES = {"n": u.MODE_NUMBER, "a": u.MODE_ALPHA_NUM, "b": u.MODE_8BIT_BYTE}
LEVELS = {"L": qrcode.constants.ERROR_CORRECT_L, "M": qrcode.constants.ERROR_CORRECT_M}

out = []
for line in sys.stdin:
    f = line.split()
    if not f:
        continue
    q = qrcode.QRCode(version=int(f[0]), error_correction=LEVELS[f[1]], border=0, mask_pattern=int(f[2]))
    for seg in f[3:]:
        mode, _, hx = seg.partition(":")
        q.add_data(u.QRData(bytes.fromhex(hx), mode=MODES[mode], check_data=False))
    q.make(fit=False)
    for row in q.modules:
        out.append("".join("#" if c else "." for c in row))
    out.append("")
sys.stdout.write("\n".join(out) + "\n")
