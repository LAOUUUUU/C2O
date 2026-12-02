#!/usr/bin/env python3
"""Compare the darwin pack's Mach-O parser with llvm-objdump (Mac track M1).

llvm-objdump is an independent reading of the same files: for every file
our parser accepts, its entry point and segments must be exactly what
llvm-objdump prints (segments with a size; no-access ones as reservations;
offsets from the start of the file, fat slices included). Inputs: the committed
fixtures, then mutants of them (seeded, written to a temporary folder)
until --accepted of them pass our parser.

    tools/mac/macho_oracle.py [--accepted N] [--seed S]
        (needs build/host/test_macho and llvm-objdump on PATH, or
         LLVM_OBJDUMP=/path/to/llvm-objdump)

Exit 0 when every accepted file agrees. A file we accept that
llvm-objdump calls malformed is reported; the only such cases allowed are
complaints about commands the kernel never reads (symbol tables), listed
in IGNORED. Our own code.
"""
import argparse
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FIX = os.path.join(ROOT, "tests", "fixtures", "mac")
SHOW = os.path.join(ROOT, "build", "host", "test_macho")
OBJDUMP = os.environ.get("LLVM_OBJDUMP") or shutil.which("llvm-objdump")
SEEDS = ["hello.macho", "errors.macho", "hello-signed.macho", "hello-fat.macho", "hello-fat64.macho"]
# What llvm-objdump may check that the kernel deliberately doesn't read.
IGNORED = re.compile(r"LC_SYMTAB|LC_DYSYMTAB|symoff|stroff|nsyms|strsize|symbol table|string table|LC_UUID|"
                     r"LC_SOURCE_VERSION|section|sectname|LC_CODE_SIGNATURE")
# llvm-objdump 23 sometimes prints a command after an obsolete one (LC_IDENT)
# with the wrong name and no thread state; otool (on a Mac) is the second
# opinion for the entry point then.
OTOOL = shutil.which("otool")
CPU_ARM64 = 0x0100000C
PROT = {"r": 1, "w": 2, "x": 4}


def ours(paths):
    """Our parser's verdict per file: None (refused) or (entry, [segments])."""
    out = []
    for i in range(0, len(paths), 500):
        p = subprocess.run([SHOW, "--show"] + paths[i:i + 500], capture_output=True, text=True)
        for line in p.stdout.splitlines():
            if line.startswith("accepted"):
                f = line.split()
                entry = int(f[1].split("=")[1], 16)
                segs = [tuple(int(v, 0) for v in x.split("=")[1].split(",")) for x in f[2:]]
                out.append((entry, segs))
            else:
                out.append(None)
    assert len(out) == len(paths), "test_macho --show printed the wrong number of lines"
    return out


def arm64_slice(path):
    """Offset of the arm64 slice of a fat file (0 for a thin one), from the file itself."""
    with open(path, "rb") as fh:
        head = fh.read(8 + 32 * 16)
    magic = struct.unpack(">I", head[:4])[0]
    if magic not in (0xCAFEBABE, 0xCAFEBABF):
        return 0
    n = struct.unpack(">I", head[4:8])[0]
    size = 32 if magic == 0xCAFEBABF else 20
    for i in range(n):
        e = head[8 + size * i: 8 + size * (i + 1)]
        cpu, sub = struct.unpack(">II", e[:8])
        off = struct.unpack(">Q", e[8:16])[0] if size == 32 else struct.unpack(">I", e[8:12])[0]
        if cpu == CPU_ARM64 and (sub & 0x00FFFFFF) in (0, 1):
            return off
    return None


def llvm(path):
    """llvm-objdump's reading: ('ok', entry, segments) or ('error', message)."""
    base = arm64_slice(path)
    if base is None:
        return ("error", "no arm64 slice found by the script")
    cmd = [OBJDUMP, "--macho", "--private-headers"] + (["--arch", "arm64"] if base else []) + [path]
    p = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if p.returncode != 0 or "truncated or malformed" in p.stderr or "error" in p.stderr.lower():
        return ("error", (p.stderr.strip() or "exit %d" % p.returncode).splitlines()[-1])
    segs, entry, cur, in_seg = [], None, {}, False
    for line in p.stdout.splitlines():
        t = line.split()
        if not t:
            continue
        if t[0] == "cmd":
            if in_seg and cur:
                segs.append(cur)
            in_seg, cur = t[1] == "LC_SEGMENT_64", {}
        elif in_seg and t[0] in ("vmaddr", "vmsize", "fileoff", "filesize") and "sectname" not in cur:
            cur[t[0]] = int(t[1], 0)
        elif in_seg and t[0] == "initprot" and "sectname" not in cur:
            cur["prot"] = sum(PROT[c] for c in t[1] if c in PROT)
        elif in_seg and t[0] == "sectname":
            cur.setdefault("sectname", True)
        m = re.search(r"\bpc (0x[0-9a-f]+)", line)
        if m:
            entry = int(m.group(1), 16)
    if in_seg and cur:
        segs.append(cur)
    if entry is None and OTOOL:
        o = subprocess.run([OTOOL, "-l"] + (["-arch", "arm64"] if base else []) + [path], capture_output=True,
                           text=True, errors="replace")
        m = re.search(r"\bpc (0x[0-9a-f]+)", o.stdout)
        entry = int(m.group(1), 16) if m else None
    # Mapped segments, and no-access ones as reservations (SEG_RESERVE = 8).
    mapped = [(s["vmaddr"], s["vmsize"], base + s["fileoff"], s["filesize"], s["prot"]) if s.get("prot")
              else (s["vmaddr"], s["vmsize"], 0, 0, 8) for s in segs if s.get("vmsize")]
    return ("ok", entry, mapped)


def mutate(data, rnd):
    b = bytearray(data)
    base = 0x4000 if len(b) > 0x4400 and rnd.random() < 0.5 else 0
    vals = [0, 1, 4, 8, 16, 24, 0x4000, 0x8000, 0x19, 0x1B, 0x2A, 0x7F, 0x80000000, 0xFFFFFFFF, 7, 5, 3, 1]
    for _ in range(rnd.randint(1, 3)):
        span = min(1024, len(b) - base)
        at = base + rnd.randrange(span)
        k = rnd.random()
        if k < 0.4:
            b[at] = rnd.randrange(256)
        elif k < 0.8 and at + 4 <= len(b):
            a4 = at & ~3
            b[a4:a4 + 4] = struct.pack("<I", rnd.choice(vals))
        elif at + 8 <= len(b):
            a8 = at & ~7
            b[a8:a8 + 8] = struct.pack("<Q", rnd.choice(vals) << rnd.choice([0, 14, 32]))
    return bytes(b)


def compare(path, mine, theirs, problems, allowed):
    if theirs[0] == "error":
        if IGNORED.search(theirs[1]):
            allowed.append((path, theirs[1]))
        else:
            problems.append("%s: we accept it, llvm-objdump says: %s" % (path, theirs[1]))
        return
    _, entry, segs = theirs
    if entry != mine[0]:
        problems.append("%s: entry 0x%x, llvm-objdump 0x%x" % (path, mine[0], entry or 0))
    if [tuple(s) for s in segs] != mine[1]:
        problems.append("%s: segments %s, llvm-objdump %s" % (path, mine[1], segs))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--accepted", type=int, default=600)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--max-tries", type=int, default=40000)
    a = ap.parse_args()
    if not OBJDUMP or not os.access(SHOW, os.X_OK):
        sys.exit("needs llvm-objdump and %s (make build/host/test_macho)" % SHOW)
    problems, allowed = [], []
    fixtures = sorted(os.path.join(FIX, f) for f in os.listdir(FIX) if f.endswith(".macho"))
    nacc = 0
    for path, mine in zip(fixtures, ours(fixtures)):
        if mine:
            nacc += 1
            compare(path, mine, llvm(path), problems, allowed)
    print("macho_oracle: %d fixtures, %d accepted, compared" % (len(fixtures), nacc))

    rnd = random.Random(a.seed)
    seeds = [open(os.path.join(FIX, s), "rb").read() for s in SEEDS]
    tmp = tempfile.mkdtemp(prefix="macho-oracle-")
    accepted = tried = 0
    try:
        while accepted < a.accepted and tried < a.max_tries:
            batch = []
            for i in range(400):
                p = os.path.join(tmp, "m%06d" % (tried + i))
                with open(p, "wb") as fh:
                    fh.write(mutate(rnd.choice(seeds), rnd))
                batch.append(p)
            tried += len(batch)
            for path, mine in zip(batch, ours(batch)):
                if mine and accepted < a.accepted:
                    accepted += 1
                    compare(path, mine, llvm(path), problems, allowed)
                elif not mine:
                    os.unlink(path)
    finally:
        if not problems:
            shutil.rmtree(tmp)
    print("macho_oracle: %d mutants tried, %d accepted and compared with llvm-objdump" % (tried, accepted))
    if allowed:
        print("macho_oracle: %d accepted files llvm-objdump calls malformed in parts the kernel never reads, e.g. %s"
              % (len(allowed), allowed[0][1]))
    for p in problems[:20]:
        print("MISMATCH " + p)
    if problems:
        print("macho_oracle: %d mismatches (mutants kept in %s)" % (len(problems), tmp))
        sys.exit(1)
    print("macho_oracle: ok")


if __name__ == "__main__":
    main()
