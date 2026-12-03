#!/usr/bin/env python3
"""Writes expected.json for test/panic.test.mjs from the reference decoder.

  make-expected.py PATH/TO/tools/panic-decode.py > expected.json

Reads kernel-boot.txt (URLs printed by real kernel panics under QEMU) and
host-fuzz.txt (URLs from the kernel's host test of fuzzed reports) next to
this file, decodes each with the kernel's reference decoder and prints, per
URL, the fields the browser decoder must produce. Numbers are strings
(decimal for cpu, uptime and flags; 16 hex digits for registers): JSON
numbers in JavaScript lose precision past 2^53.
"""
import importlib.util
import json
import pathlib
import sys

spec = importlib.util.spec_from_file_location("panic_decode", sys.argv[1])
ref = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ref)
here = pathlib.Path(__file__).parent
cases = []
for name in ("kernel-boot.txt", "host-fuzz.txt"):
    for url in (here / name).read_text().split():
        _, r = ref.decode(url)
        out = {"url": url, "message": r["message"], "unknown_tags": r["unknown_tags"]}
        for key in ("build", "thread", "log"):
            if key in r:
                out[key] = r[key]
        for key in ("flags", "cpu", "uptime_ms"):
            if key in r:
                out[key] = str(r[key])
        if "fault" in r:
            f = r["fault"]
            out["fault"] = {"vector": f["vector"], **{k: f"{f[k]:016x}" for k in ref.FRAME}}
        cases.append(out)
json.dump(cases, sys.stdout, indent=1, ensure_ascii=False)
print()
