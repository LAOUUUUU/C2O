#!/usr/bin/env python3
"""Decode a C2O panic QR URL (format 1): the reference decoder.

The format is written down in docs/modules/panic.md; the getc2o.com/panic
page does the same in the browser. Our own code, standard library only.

  panic-decode.py URL              the report, readable
  panic-decode.py --json URL       the report as JSON
  panic-decode.py --batch FILE     one URL per line; per line "ok HEX" (the
                                   inflated record) or "fail REASON" (tests)
"""
import json
import sys
import zlib

PREFIX = "https://getc2o.com/panic#"
# Limits for untrusted input (docs/modules/panic.md, "Decoding untrusted
# input"): anyone can send a link with any fragment.
MAX_DIGITS = 8000          # version 40-L holds 7,089 digits
MAX_RECORD = 64 * 1024     # the kernel's records are under 20 KiB
MAX_ULEB = 10              # bytes; values fit 64 bits
TAGS = {1: "message", 2: "flags", 3: "build", 4: "cpu", 5: "uptime_ms", 6: "thread", 7: "fault", 8: "log"}
FLAGS = {1: "log_cut", 2: "message_cut", 4: "nested"}
KINDS = ["sync", "irq", "fiq", "serror"]
SOURCES = ["EL1t", "EL1h", "EL0 (AArch64)", "EL0 (AArch32)"]
FRAME = [f"x{i}" for i in range(31)] + ["sp_el0", "elr", "spsr", "esr", "far"]


class Bad(Exception):
    pass


def digits_for_bits(r):
    return 1 if r <= 3 else 2 if r <= 6 else 3 if r <= 9 else 4


def digits_to_bytes(d):
    """13 bits per 4 digits; the last group has 1-4 digits for 1-13 bits."""
    if not d:
        return b""
    if len(d) > MAX_DIGITS:
        raise Bad(f"more than {MAX_DIGITS} digits")
    if not d.isascii() or not d.isdigit():
        raise Bad("data is not all digits")
    groups = (len(d) + 3) // 4
    last = len(d) - 4 * (groups - 1)
    n = (13 * (groups - 1) + [3, 6, 9, 13][last - 1]) // 8
    r = 8 * n - 13 * (groups - 1)
    if r < 1 or r > 13 or digits_for_bits(r) != last:
        raise Bad("digit count doesn't match any byte length")
    acc = 0
    for g in range(groups - 1):
        v = int(d[4 * g:4 * g + 4])
        if v >= 1 << 13:
            raise Bad("a 4-digit group is over 8191")
        acc = acc << 13 | v
    v = int(d[4 * (groups - 1):])
    if v >= 1 << r:
        raise Bad("the last group is too big")
    acc = acc << r | v
    return acc.to_bytes(n, "big")


def uleb(b, i):
    v = 0
    for k in range(MAX_ULEB):
        if i >= len(b):
            raise Bad("record ends inside a number")
        c = b[i]
        i += 1
        v |= (c & 0x7F) << (7 * k)
        if not c & 0x80:
            if v >= 1 << 64:
                raise Bad("number over 64 bits")
            return v, i
    raise Bad("number too long")


def parse_record(rec):
    out = {"unknown_tags": []}
    i = 0
    while i < len(rec):
        tag = rec[i]
        n, i = uleb(rec, i + 1)
        if i + n > len(rec):
            raise Bad("field runs past the record")
        val = rec[i:i + n]
        i += n
        name = TAGS.get(tag)
        if name in ("message", "build", "thread", "log"):
            out[name] = val.decode("utf-8", "replace")
        elif name in ("flags", "cpu", "uptime_ms"):
            out[name], _ = uleb(val, 0)
        elif name == "fault":
            if len(val) != 1 + 8 * len(FRAME):
                raise Bad("fault field has the wrong size")
            out["fault"] = {"vector": val[0], "kind": KINDS[val[0] & 3], "from": SOURCES[(val[0] >> 2) & 3]}
            for k, reg in enumerate(FRAME):
                out["fault"][reg] = int.from_bytes(val[1 + 8 * k:9 + 8 * k], "little")
        else:
            out["unknown_tags"].append(tag)
    if "message" not in out:
        raise Bad("no message field")
    return out


def decode(url):
    url = url.strip()
    if not url.startswith(PREFIX):
        raise Bad("not a C2O panic URL")
    version, dot, data = url[len(PREFIX):].partition(".")
    if version != "1" or not dot:
        raise Bad(f"unknown format version {version!r}")
    z = zlib.decompressobj()
    try:
        rec = z.decompress(digits_to_bytes(data), MAX_RECORD + 1)
    except zlib.error as e:
        raise Bad(f"zlib: {e}")
    if len(rec) > MAX_RECORD:
        raise Bad(f"record over {MAX_RECORD} bytes")
    if not z.eof:
        raise Bad("zlib stream ends early")
    if z.unused_data or z.unconsumed_tail:
        raise Bad("bytes after the zlib stream")
    return rec, parse_record(rec)


def readable(r):
    lines = [f"C2O PANIC: {r['message']}"]
    flags = r.get("flags", 0)
    if flags:
        lines.append("flags: " + ", ".join(v for k, v in FLAGS.items() if flags & k))
    lines.append(f"build {r.get('build', '?')}, cpu {r.get('cpu', '?')}, uptime {r.get('uptime_ms', 0) / 1000:.3f} s"
                 + (f", thread '{r['thread']}'" if "thread" in r else ""))
    f = r.get("fault")
    if f:
        lines.append(f"exception: {f['kind']} from {f['from']}")
        lines.append(f"  ESR 0x{f['esr']:016x} ELR 0x{f['elr']:016x} FAR 0x{f['far']:016x} SPSR 0x{f['spsr']:x}")
        for i in range(0, 31, 2):
            if i == 30:
                lines.append(f"  x30 0x{f['x30']:016x}  sp_el0 0x{f['sp_el0']:016x}")
            else:
                lines.append(f"  x{i:<2} 0x{f[f'x{i}']:016x}  x{i + 1:<2} 0x{f[f'x{i + 1}']:016x}")
    if "log" in r:
        lines.append("--- log before the panic" + (" (older lines cut)" if flags & 1 else "") + " ---")
        lines.append(r["log"].rstrip("\n"))
    return "\n".join(lines)


def main(argv):
    if len(argv) == 3 and argv[1] == "--batch":
        with open(argv[2]) as f:
            for line in f:
                try:
                    rec, _ = decode(line)
                    print("ok " + rec.hex())
                except Bad as e:
                    print(f"fail {e}")
        return 0
    as_json = len(argv) == 3 and argv[1] == "--json"
    if len(argv) != 2 and not as_json:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    try:
        _, r = decode(argv[-1])
    except Bad as e:
        print(f"not a valid report: {e}", file=sys.stderr)
        return 1
    print(json.dumps(r, indent=1) if as_json else readable(r))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
