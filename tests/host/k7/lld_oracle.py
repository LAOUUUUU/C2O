#!/usr/bin/env python3
"""The module loader's independent oracle: build sample modules with clang
for aarch64 (several flag sets), link each with our loader (build/k7/modlink)
and with ld.lld at the same addresses, and compare every region byte for
byte. ld.lld is only a test tool here: nothing of it goes into C2O.
Usage: lld_oracle.py BUILDDIR. Our own code."""
import os, struct, subprocess, sys

TEXT, RODATA, DATA = 0xffff000044000000, 0xffff000044200000, 0xffff000044400000
EXPORTS = {  # pretend kernel addresses, all within a CALL26's reach of TEXT
    "kprintf": 0xffff000040201000, "memcpy": 0xffff000040202040, "memset": 0xffff000040203080,
    "personality_register": 0xffff0000402040c0,
}
KFLAGS = ["--target=aarch64-none-elf", "-ffreestanding", "-fno-builtin", "-nostdlib", "-mgeneral-regs-only",
          "-fno-stack-protector", "-fno-pic", "-mno-outline-atomics", "-ffixed-x18", "-fno-common",
          "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-std=c11", "-Wall", "-Werror",
          "-Ikernel/include", "-DC2O_KERNEL"]
VARIANTS = {
    "O2": ["-O2", "-mcmodel=small"],
    "O0": ["-O0", "-mcmodel=small"],
    "Os": ["-Os", "-mcmodel=small"],
    "O2-sections": ["-O2", "-mcmodel=small", "-ffunction-sections", "-fdata-sections"],
    "O2-large": ["-O2", "-mcmodel=large"],
    "O1-debug": ["-O1", "-g", "-mcmodel=small"],
}


def sections(obj):
    """Section names by index, from the object's own section headers."""
    d = open(obj, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 40)
    shnum, shstrndx = struct.unpack_from("<HH", d, 60)
    def hdr(i):
        return struct.unpack_from("<IIQQQQIIQQ", d, shoff + 64 * i)
    stroff = hdr(shstrndx)[4]
    names = {}
    for i in range(shnum):
        n = hdr(i)[0]
        names[i] = d[stroff + n:d.index(b"\0", stroff + n)].decode()
    return names


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw).stdout


def check(build, name, flags):
    out = os.path.join(build, "k7", "oracle", name)
    os.makedirs(out, exist_ok=True)
    obj = os.path.join(out, "sample.o")
    run(["clang"] + KFLAGS + flags + ["-c", "tests/host/k7/mods/sample.c", "-o", obj])
    relocs = run(["llvm-readelf", "-r", obj])
    kinds = sorted({w for w in relocs.split() if w.startswith("R_AARCH64_")})

    ours = run([os.path.join(build, "k7", "modlink"), obj, out, hex(TEXT), hex(RODATA), hex(DATA)] +
               ["%s=%s" % (k, hex(v)) for k, v in EXPORTS.items()])
    names = sections(obj)
    place = {"text": [], "rodata": [], "data": []}
    info = {}
    for line in ours.splitlines():
        w = line.split()
        if w[0] == "section":
            place[w[2]].append((int(w[3]), names[int(w[1])]))
        elif w[0] in ("init", "exit", "veneers", "name"):
            info[w[0]] = w[1]
        elif w[0] == "error":
            raise SystemExit("%s: our loader refused it: %s" % (name, line))
    for r in place:
        if len({n for _, n in place[r]}) != len(place[r]):
            raise SystemExit("%s: two sections share a name; the script can't place them" % name)

    script = ["SECTIONS {"]
    for r, base in (("text", TEXT), ("rodata", RODATA), ("data", DATA)):
        script.append("  .c2o_%s 0x%x : {" % (r, base))
        for off, n in sorted(place[r]):
            script.append("    . = 0x%x; KEEP(*(%s))" % (base + off, n))
        script.append("  }")
    script.append("}")
    ld = os.path.join(out, "link.ld")
    with open(ld, "w") as f:
        f.write("\n".join(script) + "\n")
    elf = os.path.join(out, "lld.elf")
    # -O0: no SHF_MERGE string merging, which would move strings (our
    # loader copies such sections as they are, which is also correct).
    run(["ld.lld", "-O0", "-T", ld, "-o", elf, "--no-relax"] + ["--defsym=%s=0x%x" % kv for kv in EXPORTS.items()] +
        [obj], cwd=None)

    bad = []
    for r in ("text", "rodata", "data"):
        theirs = os.path.join(out, "%s.lld" % r)
        run(["llvm-objcopy", "-O", "binary", "--only-section=.c2o_%s" % r, elf, theirs])
        a = open(os.path.join(out, "%s.bin" % r), "rb").read()
        b = open(theirs, "rb").read() if place[r] else b""
        if a[:len(b)] != b:
            at = next(i for i in range(len(b)) if a[i] != b[i])
            bad.append("%s differs at +0x%x (ours %s, lld %s)" % (r, at, a[at:at + 8].hex(), b[at:at + 8].hex()))
        elif any(a[len(b):]):
            bad.append("%s: our region has non-zero bytes after lld's end (0x%x)" % (r, len(b)))
    syms = {}
    for line in run(["llvm-nm", elf]).splitlines():
        w = line.split()
        if len(w) == 3:
            syms[w[2]] = int(w[0], 16)
    if int(info["init"], 16) != syms.get("sample_init") or int(info["exit"], 16) != syms.get("sample_exit"):
        bad.append("init/exit differ from lld's sample_init/sample_exit")
    if info.get("name") != "sample":
        bad.append("descriptor name %r" % info.get("name"))
    print("%-12s %s %s" % (name, "OK  " if not bad else "FAIL", " ".join(k[10:] for k in kinds)))
    for b in bad:
        print("    " + b)
    return not bad


if __name__ == "__main__":
    build = sys.argv[1]
    ok = all([check(build, n, f) for n, f in VARIANTS.items()])
    print("lld oracle: %s" % ("all variants match" if ok else "MISMATCH"))
    sys.exit(0 if ok else 1)
