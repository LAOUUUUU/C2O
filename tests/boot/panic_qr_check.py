#!/usr/bin/env python3
"""Boot test check for the panic QR code (tests/boot/run.sh). Our own code.

  panic_qr_check.py SERIAL_LOG DECODED_URL [--fault] [--build ID]

DECODED_URL is what an independent decoder (tools/qr-oracle.swift, CoreImage)
read off the QR code drawn in SERIAL_LOG. The report inside it must match
what the serial console printed: the URL line, the panic message, the CPU
and thread, the registers of a fault report, the build id, and its log
must be the lines printed before the panic. Prints one line; exit 1 on a
mismatch."""
import importlib.util
import os
import re
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("panic_decode", os.path.join(here, "..", "..", "tools", "panic-decode.py"))
pd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pd)


def fail(why):
    print(f"panic-qr check FAIL: {why}")
    sys.exit(1)


def main(argv):
    if len(argv) < 3:
        fail("usage: panic_qr_check.py SERIAL_LOG DECODED_URL [--fault] [--build ID]")
    serial = open(argv[1], encoding="utf-8", errors="replace").read().replace("\r", "")
    url = argv[2].strip()
    want_fault = "--fault" in argv
    build = argv[argv.index("--build") + 1] if "--build" in argv else None

    printed = re.search(r"^c2o: panic url: (\S+)$", serial, re.M)
    if not printed:
        fail("no 'c2o: panic url:' line")
    if printed.group(1) != url:
        fail("the code's URL differs from the printed one")
    try:
        _, r = pd.decode(url)
    except pd.Bad as e:
        fail(f"decoder: {e}")

    m = re.search(r"^C2O PANIC: (.*)$", serial, re.M)
    if not m:
        fail("no C2O PANIC line")
    cut = r.get("flags", 0) & 2
    if len(m.group(1)) > 1023:          # panic() keeps 1,023 bytes and says so
        if not cut or r["message"] != m.group(1)[:1023]:
            fail(f"a {len(m.group(1))}-byte message: code has {len(r['message'])} bytes, cut flag {bool(cut)}")
    elif cut or r["message"] != m.group(1):
        fail(f"message {r.get('message')!r} != printed {m.group(1)!r}")
    if build and r.get("build") != build:
        fail(f"build {r.get('build')!r} != {build!r}")
    if not re.fullmatch(r"[0-9a-f]{12}(-dirty)?|unknown", r.get("build", "")):
        fail(f"odd build id {r.get('build')!r}")

    head = serial[:serial.index("C2O PANIC:")]
    log = r.get("log", "")
    checked = ["message cut to 1,023 bytes, flagged"] if len(m.group(1)) > 1023 else []
    if want_fault:
        f = r.get("fault")
        if not f:
            fail("no fault field")
        regs = re.search(r"ESR 0x([0-9a-f]+) ELR 0x([0-9a-f]+) FAR 0x([0-9a-f]+) SPSR 0x([0-9a-f]+)", serial)
        if not regs:
            fail("no ESR/ELR/FAR/SPSR line printed")
        for name, val in zip(("esr", "elr", "far", "spsr"), regs.groups()):
            if f[name] != int(val, 16):
                fail(f"{name} 0x{f[name]:x} != printed 0x{val}")
        for i, a, b in re.findall(r"^  x(\d+) +0x([0-9a-f]+)  x\d+ +0x([0-9a-f]+)$", serial, re.M):
            i = int(i)
            if f[f"x{i}"] != int(a, 16) or f[f"x{i + 1}"] != int(b, 16):
                fail(f"x{i}/x{i + 1} differ from the printed report")
        x30 = re.search(r"^  x30 0x([0-9a-f]+)  sp_el0 0x([0-9a-f]+)$", serial, re.M)
        if not x30 or f["x30"] != int(x30.group(1), 16) or f["sp_el0"] != int(x30.group(2), 16):
            fail("x30/sp_el0 differ from the printed report")
        cpu = re.search(r"^c2o: cpu (\d+), thread '([^']*)'", serial, re.M)
        if cpu and (r.get("cpu") != int(cpu.group(1)) or r.get("thread") != cpu.group(2)):
            fail("cpu/thread differ from the printed report")
        if f["kind"] != "sync" or f["from"] != "EL1h":
            fail(f"vector {f['kind']} from {f['from']}")
        checked.append("fault registers")
        # The fault report's own lines come after the log's end mark.
        head = serial[:serial.index("C2O EXCEPTION")]
        head = head[:head.rfind("c2o: cpu ")] if "c2o: cpu " in head else head
    elif "fault" in r:
        fail("a fault field in a plain panic")

    # The log: whole lines, all printed before the panic, ending right there
    # (the report starts with "\n", printed after the log's end mark).
    if head.endswith("\n\n"):
        head = head[:-1]
    if not r.get("uptime_ms"):
        fail("no uptime")
    if not log:
        fail("no log lines in the code")
    if not log.endswith("\n"):
        fail("the log doesn't end with a whole line")
    if not head.endswith(log):
        fail("the log isn't the serial output right before the panic")
    lines = log.count("\n")
    print(f"panic-qr check ok: message, build {r.get('build')}, cpu {r.get('cpu')}, "
          f"uptime {r.get('uptime_ms')} ms, {lines} log lines"
          + (", " + ", ".join(checked) if checked else "") + (", older lines cut" if r.get("flags", 0) & 1 else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
