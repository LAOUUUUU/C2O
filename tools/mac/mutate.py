#!/usr/bin/env python3
"""Mac track mutation checks (M1, M2). Our own code. Runs inside a SCRATCH COPY
(argv[1]), never the live checkout:

    rsync -a --delete --exclude build ./ SCRATCH/ && python3 tools/mac/mutate.py SCRATCH [ids...]

Each mutant edits one spot of a pristine copy of the file, rebuilds and runs
the tests that cover it, then restores the file (in `finally`, at exit and
on SIGINT/SIGTERM). Host mutants run the host tests (fuzz cut to 60,000
inputs); "boot" mutants change the kernel module and run one boot case.
Prints CAUGHT / SURVIVED / NOBUILD / BADMUT per mutant and a total."""
import atexit, glob, os, signal, subprocess, sys

ROOT = os.path.abspath(sys.argv[1])
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if os.path.samefile(ROOT, HERE) or os.path.isdir(os.path.join(ROOT, ".git")):
    sys.exit("mutate.py: %s looks like a live checkout; give it a scratch copy" % ROOT)
os.chdir(ROOT)
ONLY = sys.argv[2:]
ENV = dict(os.environ, MACHO_FUZZ="60000", PATH=os.environ.get("PATH", "") + ":/opt/homebrew/opt/llvm/bin")

T_MACHO = "nice -n 10 make -s build/host/test_macho && build/host/test_macho"
T_DARWIN = "nice -n 10 make -s build/host/test_macho_darwin && build/host/test_macho_darwin"
T_DYLD = "nice -n 10 make -s build/host/test_dyld && C2O_FUZZ_DYLD=20000 build/host/test_dyld"
def T_LS(name):
    return "rm -f build/host/test_ls_%s; nice -n 10 make -s build/host/test_ls_%s && build/host/test_ls_%s" % (name, name, name)
def T_BOOT(case):
    # A mutant that doesn't build must say so (exit 99), not run the old image.
    return ("nice -n 10 make -s -j3 build/c2o.img >/dev/null 2>&1 || "
            "{ echo 'error: build'; exit 99; }; ONLY='^%s$' sh tools/mac/boot.sh build/c2o.img" % case)

M, D, G = "packs/mac/macho.c", "packs/mac/darwin_sys.c", "packs/mac/darwin.c"
F, Y = "packs/mac/dyld/fixups.c", "packs/mac/dyld/dyld.c"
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
    ("thin-filetype", M, "    if (filetype != MH_EXECUTE && filetype != MH_DYLINKER) return -MACHO_E_FILETYPE;", "", T_MACHO),
    ("cmds-fit", M, "    if (end > len) return -MACHO_E_CMDS;", "", T_MACHO),
    ("cmd-header-room", M, "        if (end - off < 8) return -MACHO_E_CMDSIZE;", "", T_MACHO),
    ("cmd-mult8", M, "        if (cmdsize < 8 || cmdsize % 8 || cmdsize > end - off) return -MACHO_E_CMDSIZE;", "        if (cmdsize < 8 || cmdsize > end - off) return -MACHO_E_CMDSIZE;", T_MACHO),
    ("cmd-sum", M, "    if (off != end) return -MACHO_E_CMDSIZE;", "", T_MACHO),
    ("entry-both", M, "    if (ps.main && ps.thread) return -MACHO_E_ENTRY_BOTH;", "", T_MACHO),
    ("pie", M, "        if (flags & MH_PIE) return -MACHO_E_PIE;", "        if (flags & MH_PIE && 0) return -MACHO_E_PIE;", T_MACHO),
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
    ("seg-align", M, "        if (s->vmaddr % MACHO_PAGE || s->fileoff % MACHO_PAGE) return -MACHO_E_SEG_ALIGN;", "        if (s->vmaddr % MACHO_PAGE) return -MACHO_E_SEG_ALIGN;", T_MACHO),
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
    ("sig-linkedit-end", M, " || b > linkedit->fileoff + linkedit->filesize)", " || b > ~0ull)", T_MACHO),
    ("fat-slice-size", M, "        return r ? r : thin(f + base, size, base, img);", "        return r ? r : thin(f + base, len - base, base, img);", T_MACHO),
    ("fat-slice-16k", M, "    if (e[found].off % MACHO_PAGE) return -MACHO_E_FAT_ALIGN;", "", T_MACHO),
    ("entry-exec", M, "(s->initprot & VM_PROT_X) && ps.pc", "ps.pc", T_MACHO),
    ("sig-start", M, "if (!linkedit || a < linkedit->fileoff ||", "if (!linkedit ||", T_MACHO),
    ("map-reservation", M, "            e->flags = SEG_RESERVE;", "            e->flags = SEG_R;", T_MACHO),
    ("maxflags", M, "        e->maxflags = prot_flags(s->maxprot);", "        e->maxflags = prot_flags(s->maxprot | VM_PROT_W);", T_MACHO),
    ("ds-x1", D, "    f->x[1] = 0;\n}", "}", T_DARWIN),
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
    ("ds-mach-ret", D, "        else f->x[0] = KERN_INVALID_ARGUMENT;", "        else ops->result(f, KERN_INVALID_ARGUMENT);", T_DARWIN),
    ("ds-platform", D, "        else ops->kill_badsys(0x80000000u, x16);", "        else f->x[0] = 0;", T_DARWIN),
    ("boot-kill-returns", G, "    S->proc_kill(C2O_STATUS_BADSYS);\n}", "}", T_BOOT("mac-unknown")),
    ("boot-gate", G, "{ \"darwin\", DARWIN_SVC_IMM, DARWIN_NR_REG, dispatch, &darwin_ops }", "{ \"darwin\", 0x81, DARWIN_NR_REG, dispatch, &darwin_ops }", T_BOOT("mac-hello")),
    ("boot-unregister", G, "    int a = S->personality_unregister(&darwin), b = S->binfmt_unregister(&macho_format);", "    int a = 0, b = S->binfmt_unregister(&macho_format);", T_BOOT("mac-unload-refused")),
    # ---- M2: the parser's new rules ----
    ("m2-dyld-name", M, "        return lc_str_is(c, cmdsize, MACHO_DYLD_NAME) ? 0 : -MACHO_E_DYLD_NAME;", "        return lc_str_is(c, cmdsize, MACHO_DYLD_NAME) || 1 ? 0 : -MACHO_E_DYLD_NAME;", T_MACHO),
    ("m2-lcstr-nul", M, "    return off + i < cmdsize && c[off + i] == 0;", "    return off + i <= cmdsize;", T_MACHO),
    # Equivalent: an offset under 12 points into cmd/cmdsize/offset, whose bytes can't spell "/usr/lib/dyld" (0x0e, a multiple of 8, the offset itself).
    ("m2-lcstr-off", M, "    if (off < 12 || off >= cmdsize) return 0;", "    if (off >= cmdsize) return 0;", T_MACHO),
    ("m2-dyld-pie", M, "        if (!ps.main && !ps.thread) return -MACHO_E_NO_ENTRY;\n        if (!(flags & MH_PIE)) return -MACHO_E_NOT_PIE;", "        if (!ps.main && !ps.thread) return -MACHO_E_NO_ENTRY;", T_MACHO),
    ("m2-main-pie", M, "        if (!ps.main) return -MACHO_E_NO_ENTRY;   /* dyld starts LC_MAIN programs only */\n        if (!(flags & MH_PIE)) return -MACHO_E_NOT_PIE;", "        if (!ps.main) return -MACHO_E_NO_ENTRY;   /* dyld starts LC_MAIN programs only */", T_MACHO),
    ("m2-dyld-libs", M, "        if (!ps.id_dylinker || ps.dylinker || ps.libs) return -MACHO_E_DYLD_FILE;", "        if (!ps.id_dylinker || ps.dylinker) return -MACHO_E_DYLD_FILE;", T_MACHO),
    ("m2-dyld-id", M, "        if (!ps.id_dylinker || ps.dylinker || ps.libs) return -MACHO_E_DYLD_FILE;", "        if (ps.dylinker || ps.libs) return -MACHO_E_DYLD_FILE;", T_MACHO),
    ("m2-prog-id", M, "    } else if (ps.id_dylinker) {\n        return -MACHO_E_FILETYPE;", "    } else if (ps.id_dylinker && 0) {\n        return -MACHO_E_FILETYPE;", T_MACHO),
    ("m2-main-needed", M, "        if (!ps.main) return -MACHO_E_NO_ENTRY;   /* dyld starts LC_MAIN programs only */", "", T_MACHO),
    ("m2-stack-max", M, "        if (ps.stacksize > EXEC_STACK_MAX) return -MACHO_E_STACK;", "", T_MACHO),
    ("m2-static-main", M, "        if (ps.libs || ps.dyld_info || ps.main) return -MACHO_E_NEEDS_DYLD;", "        if (ps.libs || ps.dyld_info) return -MACHO_E_NEEDS_DYLD;", T_MACHO),
    # Equivalent in practice: an entry past __TEXT can't wrap back into it (entryoff < 2^64), so the executable-segment check refuses it too; kept as defence.
    ("m2-entryoff", M, "        if (ps.entryoff >= text->vmsize) return -MACHO_E_ENTRY;", "", T_MACHO),
    ("m2-entry-base", M, "        ps.pc = text->vmaddr + ps.entryoff;", "        ps.pc = ps.entryoff;", T_MACHO),
    ("m2-slide", M, "    img->slide = kind == DYNAMIC ? MACHO_MAIN_SLIDE : 0;", "    img->slide = 0;", T_MACHO),
    ("m2-align", M, "    img->align = kind == STATIC ? 0 : MACHO_PAGE;", "    img->align = 0;", T_MACHO),
    ("m2-stack-round", M, "? (ps.stacksize + MACHO_PAGE - 1) & ~(MACHO_PAGE - 1)", "? ps.stacksize", T_MACHO),
    ("m2-stack-min", M, ": ps.stacksize > MACHO_STACK_DEFAULT ?", ": ps.stacksize ?", T_MACHO),
    ("m2-text-only", M, "        if (&ps.seg[i] != text && ps.seg[i].vmsize && !ps.seg[i].fileoff && ps.seg[i].filesize) return -MACHO_E_TEXT;", "", T_MACHO),
    ("m2-vmsize-round", M, "        s->vmsize = (s->vmsize + MACHO_PAGE - 1) & ~(MACHO_PAGE - 1);\n", "", T_MACHO),
    # ---- M2: the call layer's translations ----
    ("ds-open-acc3", D, "    if ((d & DARWIN_O_ACCMODE) == DARWIN_O_ACCMODE) return C2O_EINVAL;", "", T_DARWIN),
    ("ds-open-trunc", D, "    if (d & DARWIN_O_TRUNC) r |= C2O_O_TRUNC;", "", T_DARWIN),
    ("ds-mmap-fixed-align", D, "        if (addr % DARWIN_PAGE) return C2O_EINVAL;\n        m->addr = addr;", "        m->addr = addr;", T_DARWIN),
    ("ds-mmap-round", D, "    *out = (len + DARWIN_PAGE - 1) & ~(DARWIN_PAGE - 1);", "    *out = len;", T_DARWIN),
    ("ds-mmap-jit", D, "    if (flags & DARWIN_MAP_JIT) return DARWIN_ERR_NOTSUP;", "", T_DARWIN),
    ("ds-mmap-shared-w", D, "    if (!(flags & DARWIN_MAP_PRIVATE) && (m->prot & C2O_PROT_WRITE)) return DARWIN_ERR_NOTSUP;", "", T_DARWIN),
    ("ds-mmap-anon-fd", D, "        m->fd = -1;", "        m->fd = fd;", T_DARWIN),
    ("ds-range-align", D, "    if (addr % DARWIN_PAGE) return C2O_EINVAL;\n    return page_round(len, rlen);", "    (void)addr;\n    return page_round(len, rlen);", T_DARWIN),
    ("ds-stat-size", D, "    put64(out + 96, in->size);", "    put64(out + 104, in->size);", T_DARWIN),
    ("ds-sysctl-prefix", D, "        if (k == len && !tab[i].name[k]) {", "        if (k == len) {", T_DARWIN),
    ("ds-ns-rem", D, " + count % frq * 1000000000ull / frq;", ";", T_DARWIN),
    ("ds-plat-get", D, "        else if (f->x[3] == DARWIN_PLAT_GET_TSD) f->x[0] = ops->get_tsd();", "        else if (f->x[3] == DARWIN_PLAT_GET_TSD) ops->get_tsd();", T_DARWIN),
    ("ds-timebase-arg", D, "ops->timebase(f->x[0]);", "ops->timebase(f->x[1]);", T_DARWIN),
    ("ds-known-entropy", D, "case DARWIN_SYS_FSTAT64: case DARWIN_SYS_GETENTROPY:\n        return 1;", "case DARWIN_SYS_FSTAT64:\n        return 1;", T_DARWIN),
    # ---- M2: dyld's fixup walker and trie reader ----
    ("fx-version", F, "    if (cf_rd32(b) != 0) return -CF_E_HEADER;   /* fixups_version */", "", T_DYLD),
    ("fx-starts-min", F, "    if (h->starts < CF_HEADER_SIZE || h->starts > im->blob_size - 4) return -CF_E_HEADER;", "    if (h->starts > im->blob_size - 4) return -CF_E_HEADER;", T_DYLD),
    ("fx-sfmt", F, "    if (h->sfmt != 0) return -CF_E_SYMBOLS_FORMAT;", "", T_DYLD),
    ("fx-imports-bound", F, "(uint64_t)h->count * esz > im->blob_size - h->imports", "h->count > im->blob_size - h->imports", T_DYLD),
    ("fx-ord8", F, "out->ordinal = ord > 0xf0 ? (int)ord - 0x100 : (int)ord;", "out->ordinal = ord >= 0xf0 ? (int)ord - 0x100 : (int)ord;", T_DYLD),
    ("fx-ord16", F, "out->ordinal = ord > 0xfff0 ? (int)ord - 0x10000 : (int)ord;", "out->ordinal = ord > 0xfff1 ? (int)ord - 0x10000 : (int)ord;", T_DYLD),
    ("fx-weak", F, "        out->weak = (int)((v >> 8) & 1);", "        out->weak = (int)((v >> 9) & 1);", T_DYLD),
    ("fx-addend32", F, "(int64_t)(int32_t)cf_rd32(e + 4)", "(int64_t)cf_rd32(e + 4)", T_DYLD),
    ("fx-name-nul", F, "    if (at >= im->blob_size) return -CF_E_NAME;", "    if (at >= im->blob_size) return -CF_E_NAME;\n    out->name = (const char *)im->blob + at;\n    return 0;", T_DYLD),
    ("fx-loc-page", F, "        if (loc < page_lo || loc + 8 > page_hi || loc + 8 > s->vmsize) return -CF_E_LOCATION;", "        (void)page_hi;\n        if (loc < page_lo || loc + 8 > s->vmsize) return -CF_E_LOCATION;", T_DYLD),
    ("fx-writable", F, "        if (!s->writable) return -CF_E_LOCATION;", "", T_DYLD),
    ("fx-bind-reserved", F, "            if ((v >> 32) & 0x7ffff) return -CF_E_RESERVED;", "            if ((v >> 33) & 0x3ffff) return -CF_E_RESERVED;", T_DYLD),
    ("fx-addend8", F, "            uint64_t addend = (v >> 24) & 0xff;", "            uint64_t addend = (v >> 24) & 0x7f;", T_DYLD),
    ("fx-no-binds", F, "            if (!nvalue) return -CF_E_NO_BINDS;", "", T_DYLD),
    ("fx-ordinal", F, "            if (ord >= nvalue) return -CF_E_ORDINAL;", "            if (ord > nvalue) return -CF_E_ORDINAL;", T_DYLD),
    ("fx-target36", F, "uint64_t target = v & 0xfffffffffull,", "uint64_t target = v & 0xffffffffull,", T_DYLD),
    ("fx-high8-fmt2", F, "                nv = (target + im->slide) | high8 << 56;", "                nv = target + im->slide;", T_DYLD),
    ("fx-high8-fmt6", F, "                nv = (high8 << 56 | target) + im->base + im->slide;", "                nv = target + im->base + im->slide;", T_DYLD),
    ("fx-rebase-reserved", F, "            if ((v >> 44) & 0x7f) return -CF_E_RESERVED;", "", T_DYLD),
    ("fx-inside-end", F, "a - im->seg[i].vmaddr <= im->seg[i].vmsize) return 1;", "a - im->seg[i].vmaddr < im->seg[i].vmsize) return 1;", T_DYLD),
    ("fx-target-check", F, "                if (!inside(im, target)) return -CF_E_TARGET;", "", T_DYLD),
    ("fx-stride", F, "        loc += next * 4;", "        loc += next * 8;", T_DYLD),
    ("fx-segcount", F, "    if (nseg != im->nseg || nseg > CF_SEG_MAX) return -CF_E_SEG_COUNT;", "    if (nseg > im->nseg) return -CF_E_SEG_COUNT;", T_DYLD),
    ("fx-segoff", F, "        if (s->vmaddr < im->base || seg_off != s->vmaddr - im->base) return -CF_E_STARTS;", "        (void)seg_off;", T_DYLD),
    ("fx-multi", F, "            if (start & START_MULTI || start >= page_size || start % 4) return -CF_E_PAGE;", "            if (start % 4) return -CF_E_PAGE;", T_DYLD),
    ("fx-pagesize", F, "        if ((page_size != 0x4000 && page_size != 0x1000) || (uint64_t)pages * page_size > s->vmsize + page_size - 1)", "        if ((uint64_t)pages * page_size > s->vmsize + page_size - 1)", T_DYLD),
    ("fx-format", F, "        if (fmt != CF_PTR_64 && fmt != CF_PTR_64_OFFSET) return -CF_E_FORMAT;", "", T_DYLD),
    ("fx-seg-size", F, "        if (size < 22 + 2u * pages || ss + 22 + 2u * pages > im->blob_size) return -CF_E_STARTS;", "        (void)size;\n        if (ss + 22 + 2u * pages > im->blob_size) return -CF_E_STARTS;", T_DYLD),
    ("trie-uleb63", F, "        if (shift == 63 && part > 1) return -1;", "", T_DYLD),
    ("trie-child0", F, "                if (!child || child >= size) return -1;", "                if (child >= size) return -1;", T_DYLD),
    ("trie-label-empty", F, "            if (match && label) {", "            if (match) {", T_DYLD),
    ("trie-term-bounds", F, "        if (uleb(t, size, &at, &tsize) || tsize > size - at) return -1;", "        if (uleb(t, size, &at, &tsize)) return -1;", T_DYLD),
    ("trie-reexport-nul", F, "                if (at >= end) return -1;", "", T_DYLD),
    ("trie-resolver", F, "                if (out->flags & TRIE_STUB_AND_RESOLVER && uleb(t, end, &at, &out->other)) return -1;", "", T_DYLD),
    # ---- M2: module glue, dyld and libSystem on a boot ----
    ("b-exec-setup", G, "    if (!(x->img->flags & IMG_RELOC)) return 0;   /* static (M1): starts at its own entry */", "    return 0;", T_BOOT("mac-m2-hello")),
    ("b-dyld-program", G, "    if (type != MH_EXECUTE) {", "    if (0) {", T_BOOT("mac-m2-refusals")),
    ("b-stack-header", G, "    if (dyn) vec[v++] = main_header(x);", "    if (dyn) vec[v++] = 0;", T_BOOT("mac-m2-hello")),
    ("b-stack-apple", G, "        uint64_t count = part == 0 ? x->argc : part == 1 ? x->envc : napple;", "        uint64_t count = part == 0 ? x->argc : part == 1 ? x->envc : 0;", T_BOOT("mac-m2-args")),
    ("b-transfer-loop", G, "        if ((uint64_t)r < n) break;", "        break;", T_BOOT("mac-m2-file")),
    ("b-open-len", G, "    return native(SYS_OPEN, path, (uint64_t)n, cflags);", "    return native(SYS_OPEN, path, (uint64_t)n - 1, cflags);", T_BOOT("mac-m2-file")),
    ("b-pread-back", G, "    native(SYS_SEEK, (uint64_t)fd, (uint64_t)was, C2O_SEEK_SET);\n    return r;", "    return r;", T_BOOT("mac-m2-file")),
    ("b-fstat", G, "    darwin_stat(&st, out);", "    for (int i = 0; i < DARWIN_STAT_SIZE; i++) out[i] = 0;", T_BOOT("mac-m2-file")),
    ("b-tsd", G, "static void d_set_tsd(uint64_t v) { S->proc_set_tpidrro(v); }", "static void d_set_tsd(uint64_t v) { (void)v; }", T_BOOT("mac-m2-hello")),
    ("b-dyld-hint", G, "DYLD_HINT_BASE + (seq % 16) * DYLD_HINT_STEP", "DYLD_HINT_BASE + (seq % 16) * 0", T_BOOT("mac-m2-slides")),
    ("d-self-rebase", Y, "    if (cf_walk(&ci, 0, 0, &n)) return -1;", "    (void)ci;\n    (void)n;", T_BOOT("mac-m2-hello")),
    ("d-protect-libs", Y, "    for (int i = 0; i < nimg; i++) protect(&img[i], i > 0);", "    protect(&img[0], 0);", T_BOOT("mac-m2-hello")),
    ("d-inits", Y, "    run_inits(0);", "    if (0) run_inits(0);", T_BOOT("mac-m2-args")),
    ("d-weak", Y, "        else if (imp.weak) value[i] = 0;           /* a weak import that isn't there is NULL */", "", T_BOOT("mac-m2-missing")),
    ("d-stubs", Y, "        if (stubgot[i] == (uint64_t)at) return;   /* reached only through a stub: a function */", "        if (stubgot[i] == (uint64_t)at && 0) return;", T_BOOT("mac-m2-missing")),
    # Not exercised: our libSystem's file-backed segments end on page boundaries (lld pads them), so nothing past filesize shares a page with file bytes.
    ("d-zero-tail", Y, "        if (sg[i].fs < fmap) memset(at + sg[i].fs, 0, fmap - sg[i].fs);", "", T_BOOT("mac-m2-malloc")),
    ("d-exit", Y, "    if (found) ((void (*)(int))ex)(r);", "    if (found && 0) ((void (*)(int))ex)(r);", T_BOOT("mac-m2-tables")),
    ("b-sysctl-4byte", G, "            if (n64 <= 0xffffffffu) vlen = 4;", "            if (n64 <= 0xffffffffu && 0) vlen = 4;", T_BOOT("mac-m2-badptr")),
    ("b-mmap-zero", G, "        if (!a[1]) return 0;                      /* XNU (measured): length 0 maps nothing and returns 0 */", "", T_BOOT("mac-m2-badptr")),
    ("b-entropy-max", G, "    if (len > DARWIN_ENTROPY_MAX) return C2O_EINVAL;", "    if (len > DARWIN_ENTROPY_MAX * 2) return C2O_EINVAL;", T_BOOT("mac-m2-badptr")),
    ("l-sysctl-namelen", "packs/mac/libsystem/exit.c", "    return __ls_sys_sysctlbyname(name, LS(strlen)(name), oldp, oldlenp, newp, newlen);", "    return __ls_sys_sysctlbyname(name, LS(strlen)(name) - 1, oldp, oldlenp, newp, newlen);", T_BOOT("mac-m2-file")),
    ("l-readonly-main", "packs/mac/libsystem/init.c", "    if (vars) add_image(vars->mh);", "    (void)vars;", T_BOOT("mac-m2-printf")),
    ("l-malloc-owned", "packs/mac/libsystem/malloc.c", "    if (!p || ((uintptr_t)p & 15) || !owned((uintptr_t)p - HDR, HDR)) return 0;", "    if (!p || ((uintptr_t)p & 15) || (!owned((uintptr_t)p - HDR, HDR) && 0)) return 0;", T_LS("malloc")),
    ("l-percent-n", "packs/mac/libsystem/printf.c", "            if (!__ls_readonly(o->fmt)) __ls_fatal(\"%n in a writable format string\");", "", T_LS("printf")),
    ("l-strlcpy-chk", "packs/mac/libsystem/string.c", "LS_API size_t LS(__strlcpy_chk)(char *d, const char *s, size_t n, size_t dl) {\n    if (n > dl) overflow();", "LS_API size_t LS(__strlcpy_chk)(char *d, const char *s, size_t n, size_t dl) {\n    (void)dl;", T_LS("string")),
    ("l-fgets-olderr", "packs/mac/libsystem/stdio.c", "            if (i == 0 || (!had_err && (f->flags & LS_F_ERR))) return 0;", "            if (i == 0 || (had_err * 0 + (f->flags & LS_F_ERR))) return 0;", T_LS("stdio")),
    ("l-ftell-neg", "packs/mac/libsystem/stdio.c", "    if (pos < 0) {                        /* pushed back before the start: macOS says -1 */", "    if (pos < 0 && 0) {", T_LS("stdio")),
    # The check is the test: it is what catches b-tsd (a platform call that doesn't stick).
    ("l-tsd-check", "packs/mac/libsystem/init.c", "    if (__ls_get_tsd() != &main_tsd) __ls_fatal(\"the thread's TSD base didn't stick\");", "", T_BOOT("mac-m2-hello")),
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
        for stale in ["build/host/test_macho", "build/host/test_macho_darwin", "build/host/test_dyld"] + \
                     ["build/mac/mod/%s.o" % m for m in ("macho", "darwin_sys", "darwin")] + \
                     glob.glob("build/mac/dyld-obj/*.o") + glob.glob("build/mac/ls-obj/*.o"):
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
