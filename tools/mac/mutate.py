#!/usr/bin/env python3
"""Mac track M1 mutation checks. Our own code. Runs inside a SCRATCH COPY
(argv[1]), never the live checkout:

    rsync -a --delete --exclude build ./ SCRATCH/ && python3 tools/mac/mutate.py SCRATCH [ids...]

Each mutant edits one spot of a pristine copy of the file, rebuilds and runs
the tests that cover it, then restores the file (in `finally`, at exit and
on SIGINT/SIGTERM). Host mutants run the host tests (fuzz cut to 60,000
inputs); "boot" mutants change the kernel module and run one boot case.
Prints CAUGHT / SURVIVED / NOBUILD / BADMUT per mutant and a total."""
import atexit, os, signal, subprocess, sys

ROOT = os.path.abspath(sys.argv[1])
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if os.path.samefile(ROOT, HERE) or os.path.isdir(os.path.join(ROOT, ".git")):
    sys.exit("mutate.py: %s looks like a live checkout; give it a scratch copy" % ROOT)
os.chdir(ROOT)
ONLY = sys.argv[2:]
ENV = dict(os.environ, MACHO_FUZZ="60000", PATH=os.environ.get("PATH", "") + ":/opt/homebrew/opt/llvm/bin")

T_MACHO = "nice -n 10 make -s build/host/test_macho && build/host/test_macho"
T_DARWIN = "nice -n 10 make -s build/host/test_macho_darwin && build/host/test_macho_darwin"
def T_BOOT(case):
    # A mutant that doesn't build must say so (exit 99), not run the old image.
    return ("nice -n 10 make -s -j3 build/c2o.img >/dev/null 2>&1 || "
            "{ echo 'error: build'; exit 99; }; ONLY='^%s$' sh tools/mac/boot.sh build/c2o.img" % case)

M, D, G = "packs/mac/macho.c", "packs/mac/darwin_sys.c", "packs/mac/darwin.c"
MUTANTS = [
    ("probe-len", M, "    if (len < 8) return 0;", "    if (len < 4) return 0;", T_MACHO),
    ("probe-fat-room", M, " || len < 8 + esz) return 0;", " || len < 8 + esz - esz) return 0;", T_MACHO),
    ("probe-cpu", M, "    return known_cpu(be32(p + 8));", "    return known_cpu(be32(p + 8)) || 1;", T_MACHO),
    ("fat-count", M, "    if (n < 1 || n > MACHO_FAT_MAX) return -MACHO_E_FAT_COUNT;", "    if (n < 1 || n > MACHO_FAT_MAX + 1) return -MACHO_E_FAT_COUNT;", T_MACHO),
    ("fat-table", M, "    if (table_end > len) return -MACHO_E_FAT_TABLE;", "", T_MACHO),
    ("fat-bounds-size", M, "        if (e[i].off > len || e[i].size > len - e[i].off) return -MACHO_E_FAT_BOUNDS;", "        if (e[i].off > len) return -MACHO_E_FAT_BOUNDS;", T_MACHO),
    ("fat-align", M, "        if (align > FAT_ALIGN_MAX || e[i].off & ((1ull << align) - 1)) return -MACHO_E_FAT_ALIGN;", "        if (align > FAT_ALIGN_MAX) return -MACHO_E_FAT_ALIGN;", T_MACHO),
    # Equivalent by construction: a slice inside the table reads table bytes as
    # its Mach-O header and fails FAT_HEADER first (kept as defence in depth).
    ("fat-on-table", M, "        if (e[i].off < table_end) return -MACHO_E_FAT_OVERLAP;", "", T_MACHO),
    ("fat-overlap", M, "if (e[i].off < e[j].off + e[j].size && e[j].off < e[i].off + e[i].size) return -MACHO_E_FAT_OVERLAP;", "if (e[i].off == e[j].off) return -MACHO_E_FAT_OVERLAP;", T_MACHO),
    ("fat-subtype-agree", M, "            (le32(s + 8) & ~CPU_SUBTYPE_MASK) != (e[i].sub & ~CPU_SUBTYPE_MASK))", "            0)", T_MACHO),
    ("fat-magic-agree", M, "        if (e[i].size < 12 || le32(s) != want ||", "        if (e[i].size < 12 || (le32(s) != want && 0) ||", T_MACHO),
    ("fat-dup", M, "            if (found >= 0) return -MACHO_E_FAT_DUP;", "", T_MACHO),
    ("fat-why-order", M, "        return arm64e ? -MACHO_E_ARM64E : other_arm ? -MACHO_E_SUBTYPE : intel ? -MACHO_E_INTEL : -MACHO_E_NO_ARM64;", "        return intel ? -MACHO_E_INTEL : arm64e ? -MACHO_E_ARM64E : other_arm ? -MACHO_E_SUBTYPE : -MACHO_E_NO_ARM64;", T_MACHO),
    ("fat-base", M, "        e->offset = base + s->fileoff;", "        e->offset = base * 0 + s->fileoff;", T_MACHO),
    ("thin-arm64e", M, "    if (sub == CPU_SUBTYPE_ARM64E) return -MACHO_E_ARM64E;", "", T_MACHO),
    ("thin-subtype", M, "    if (sub != CPU_SUBTYPE_ARM64_ALL && sub != CPU_SUBTYPE_ARM64_V8) return -MACHO_E_SUBTYPE;", "", T_MACHO),
    ("thin-filetype", M, "    if (le32(f + 12) != MH_EXECUTE) return -MACHO_E_FILETYPE;", "", T_MACHO),
    ("cmds-fit", M, "    if (end > len) return -MACHO_E_CMDS;", "", T_MACHO),
    ("cmd-header-room", M, "        if (end - off < 8) return -MACHO_E_CMDSIZE;", "", T_MACHO),
    ("cmd-mult8", M, "        if (cmdsize < 8 || cmdsize % 8 || cmdsize > end - off) return -MACHO_E_CMDSIZE;", "        if (cmdsize < 8 || cmdsize > end - off) return -MACHO_E_CMDSIZE;", T_MACHO),
    ("cmd-sum", M, "    if (off != end) return -MACHO_E_CMDSIZE;", "", T_MACHO),
    ("entry-both", M, "    if (ps.main && ps.thread) return -MACHO_E_ENTRY_BOTH;", "", T_MACHO),
    ("pie", M, "    if (flags & MH_PIE) return -MACHO_E_PIE;", "    if (flags & MH_PIE && 0) return -MACHO_E_PIE;", T_MACHO),
    ("segsize-wrap", M, "72 + 80 * (uint64_t)le32(c + 64) != cmdsize", "72 + 80 * le32(c + 64) != cmdsize", T_MACHO),
    ("thread-dup", M, "        if (ps->thread++) return -MACHO_E_CMD_DUP;", "        ps->thread++;", T_MACHO),
    ("thread-count", M, " ||\n            le32(c + 12) != ARM_THREAD_STATE64_COUNT)", ")", T_MACHO),
    ("thread-pc", M, "        ps->pc = le64(c + THREAD_PC_AT);", "        ps->pc = le64(c + THREAD_PC_AT - 8);", T_MACHO),
    ("encrypted", M, "        return le32(c + 16) ? -MACHO_E_ENCRYPTED : 0;", "        return 0;", T_MACHO),
    ("platform", M, "        return le32(c + 8) == PLATFORM_MACOS ? 0 : -MACHO_E_PLATFORM;", "        return 0;", T_MACHO),
    ("req-dyld", M, "        return cmd & LC_REQ_DYLD ? -MACHO_E_REQ_DYLD : 0;", "        return 0;", T_MACHO),
    ("obsolete", M, "        return -MACHO_E_OBSOLETE;", "        return 0;", T_MACHO),
    ("seg-wx", M, "            (s->initprot & (VM_PROT_W | VM_PROT_X)) == (VM_PROT_W | VM_PROT_X))", "            0)", T_MACHO),
    ("seg-maxprot", M, "s->initprot & ~s->maxprot ||", "", T_MACHO),
    ("seg-filesize", M, " || s->filesize > s->vmsize) return -MACHO_E_SEG_FILE;", ") return -MACHO_E_SEG_FILE;", T_MACHO),
    ("seg-align", M, "        if (s->vmaddr % MACHO_PAGE || s->vmsize % MACHO_PAGE || s->fileoff % MACHO_PAGE) return -MACHO_E_SEG_ALIGN;", "        if (s->vmaddr % MACHO_PAGE) return -MACHO_E_SEG_ALIGN;", T_MACHO),
    ("seg-range-wrap", M, "        if (s->vmaddr > USER_IMAGE_TOP || s->vmsize > USER_IMAGE_TOP - s->vmaddr) return -MACHO_E_SEG_RANGE;", "        if (s->vmaddr + s->vmsize > USER_IMAGE_TOP) return -MACHO_E_SEG_RANGE;", T_MACHO),
    ("seg-reserve-file", M, "            if (s->filesize) return -MACHO_E_SEG_PROT;", "", T_MACHO),
    ("seg-user-min", M, "        if (s->vmaddr < USER_MIN) return -MACHO_E_SEG_RANGE;", "", T_MACHO),
    ("seg-count", M, "        if (ps->nseg == MACHO_SEG_MAX) return -MACHO_E_SEG_COUNT;", "        if (ps->nseg == MACHO_SEG_MAX + 1) return -MACHO_E_SEG_COUNT;", T_MACHO),
    ("seg-big", M, "        if (total > USER_IMAGE_MAX) return -MACHO_E_SEG_BIG;", "        if (total >= USER_IMAGE_MAX) return -MACHO_E_SEG_BIG;", T_MACHO),
    ("seg-overlap", M, "a->vmaddr < b->vmaddr + b->vmsize && b->vmaddr < a->vmaddr + a->vmsize", "a->vmaddr == b->vmaddr", T_MACHO),
    ("text-covers", M, "text->fileoff || text->filesize < end ||", "text->fileoff ||", T_MACHO),
    ("entry-align", M, "    if (!entry_ok || ps.pc % 4) return -MACHO_E_ENTRY;", "    if (!entry_ok) return -MACHO_E_ENTRY;", T_MACHO),
    ("entry-end", M, "ps.pc - s->vmaddr < s->vmsize) entry_ok = 1;", "ps.pc - s->vmaddr <= s->vmsize) entry_ok = 1;", T_MACHO),
    ("text-readable", M, " || !(text->initprot & VM_PROT_R)) return -MACHO_E_TEXT;", ") return -MACHO_E_TEXT;", T_MACHO),
    ("sig-linkedit-end", M, " || b > linkedit->fileoff + linkedit->filesize)", ")", T_MACHO),
    ("fat-slice-size", M, "        return r ? r : thin(f + base, size, base, img);", "        return r ? r : thin(f + base, len - base, base, img);", T_MACHO),
    ("fat-slice-16k", M, "    if (e[found].off % MACHO_PAGE) return -MACHO_E_FAT_ALIGN;", "", T_MACHO),
    ("entry-exec", M, "(s->initprot & VM_PROT_X) && ps.pc", "ps.pc", T_MACHO),
    ("sig-start", M, "if (!linkedit || a < linkedit->fileoff ||", "if (!linkedit ||", T_MACHO),
    ("map-reservation", M, "            e->flags = SEG_RESERVE;", "            e->flags = SEG_R;", T_MACHO),
    ("maxflags", M, "        e->maxflags = prot_flags(s->maxprot);", "        e->maxflags = prot_flags(s->maxprot | VM_PROT_W);", T_MACHO),
    ("ds-x1", D, "    f->x[1] = 0;\n}", "}", T_DARWIN),
    ("ds-result-op", D, "    ops->result(f, r);", "    darwin_result(f, r);", T_DARWIN),
    ("boot-map-error", G, "static long map_error(long err) { return darwin_errno(err); }", "static long map_error(long err) { return -err; }", T_BOOT("mac-errors")),
    ("ds-carry-clear", D, "        f->spsr &= ~DARWIN_SPSR_C;", "", T_DARWIN),
    ("ds-x16-64", D, "    int32_t t = (int32_t)(uint32_t)x16;", "    int64_t t = (int64_t)x16;", T_DARWIN),
    ("ds-nr-16", D, "    uint32_t nr = (uint32_t)x16 & 0xffff;", "    uint32_t nr = (uint32_t)x16;", T_DARWIN),
    ("ds-indirect-args", D, "        a = &f->x[1];", "", T_DARWIN),
    ("ds-exit-value", D, "        ops->exit((uint32_t)a[0]);", "        ops->exit((uint32_t)a[0] & 0xff);", T_DARWIN),
    ("ds-fd-int", D, "ops->write((int32_t)(uint32_t)a[0], a[1], a[2])", "ops->write((int64_t)a[0], a[1], a[2])", T_DARWIN),
    ("ds-len-max", D, "        r = a[2] > 0x7fffffff ? C2O_EINVAL", "        r = a[2] > 0x80000000u ? C2O_EINVAL", T_DARWIN),
    ("ds-efault", D, "    case C2O_EFAULT: return DARWIN_EFAULT;\n", "", T_DARWIN),
    ("ds-default-errno", D, "    default: return DARWIN_EIO;", "    default: return 0;", T_DARWIN),
    ("ds-mach-ret", D, "        f->x[0] = KERN_INVALID_ARGUMENT;          /* no Mach traps in M1 */", "        ops->result(f, KERN_INVALID_ARGUMENT);", T_DARWIN),
    ("ds-platform", D, "        ops->kill_badsys(0x80000000u, x16);      /* thread pointer calls come in M2 */\n        return;", "        f->x[0] = 0;\n        return;", T_DARWIN),
    ("boot-kill-returns", G, "    S->proc_kill(C2O_STATUS_BADSYS);\n}", "}", T_BOOT("mac-unknown")),
    ("boot-gate", G, "{ \"darwin\", DARWIN_SVC_IMM, DARWIN_NR_REG, dispatch, &darwin_ops }", "{ \"darwin\", 0x81, DARWIN_NR_REG, dispatch, &darwin_ops }", T_BOOT("mac-hello")),
    ("boot-unregister", G, "    int a = S->personality_unregister(&darwin), b = S->binfmt_unregister(&macho_format);", "    int a = 0, b = S->binfmt_unregister(&macho_format);", T_BOOT("mac-unload-refused")),
    ("boot-carry-ret", G, "PERS_OPS_VERSION, 0, PERS_RET_CARRY, 0, map_error,", "PERS_OPS_VERSION, 0, PERS_RET_NATIVE, 0, map_error,", T_BOOT("mac-errors")),
]

pristine = {}
def restore():
    for path, text in pristine.items():
        with open(path, "w") as fh:
            fh.write(text)
atexit.register(restore)
for s in (signal.SIGINT, signal.SIGTERM):
    signal.signal(s, lambda *a: sys.exit(1))

results = {}
for mid, path, old, new, test in MUTANTS:
    if ONLY and mid not in ONLY:
        continue
    if path not in pristine:
        pristine[path] = open(path).read()
    src = pristine[path]
    if src.count(old) != 1:
        print("BADMUT   %s (%d matches)" % (mid, src.count(old)), flush=True)
        results[mid] = "BADMUT"
        continue
    try:
        with open(path, "w") as fh:
            fh.write(src.replace(old, new))
        # make 3.81 compares times to the second: a mutant written in the
        # same second as the last build would not be rebuilt. Remove what
        # the tests build from these files, so every mutant is compiled.
        for stale in ["build/host/test_macho", "build/host/test_macho_darwin"] + \
                     ["build/mac/mod/%s.o" % m for m in ("macho", "darwin_sys", "darwin")]:
            if os.path.exists(stale):
                os.unlink(stale)
        p = subprocess.run(test, shell=True, env=ENV, capture_output=True, text=True, errors="replace", timeout=900)
        out = p.stdout + p.stderr
        if p.returncode == 99 or p.returncode != 0 and ("error:" in out and "CHECK" not in out and "FAIL" not in out and "runtime error" not in out
                                  and "AddressSanitizer" not in out):
            verdict = "NOBUILD"
        else:
            verdict = "CAUGHT" if p.returncode != 0 else "SURVIVED"
    finally:
        with open(path, "w") as fh:
            fh.write(src)
    results[mid] = verdict
    print("%-9s%s" % (verdict, mid), flush=True)

n = len(results)
caught = sum(v == "CAUGHT" for v in results.values())
print("mac mutants: %d run, %d caught, %d survived, %d other" %
      (n, caught, sum(v == "SURVIVED" for v in results.values()), n - caught - sum(v == "SURVIVED" for v in results.values())))
