/* The Mach-O parser of the darwin pack (Mac track M1). Pure code: it reads
 * the file it is given and fills an exec_image; it calls nothing, so the
 * same file runs in the kernel module and in the host tests. Every field
 * is read byte by byte (files are untrusted and unaligned), every sum is
 * checked for overflow, and nothing outside [file, file + len) is read.
 *
 * What it accepts: a static arm64 MH_EXECUTE (M1: LC_UNIXTHREAD, no
 * dyld), a dynamic one (M2: LC_MAIN + LC_LOAD_DYLINKER, PIE) and our dyld
 * (M2: MH_DYLINKER), thin or as the one arm64 slice of a fat file. The rules and the
 * reasons for them are in research/mac-track/RESEARCH.md (recommendation
 * 2). Layouts and numbers are facts of the public Mach-O format, written
 * down in our own words (docs/CLEANROOM.md). Our own code. */
#include "macho.h"
#include "c2o_abi.h"

/* Load commands we look at. */
#define LC_SEGMENT             0x1u            /* 32-bit */
#define LC_SYMSEG              0x3u            /* obsolete */
#define LC_THREAD              0x4u
#define LC_UNIXTHREAD          0x5u
#define LC_LOADFVMLIB          0x6u            /* obsolete, 6-0xa and 0x10 */
#define LC_IDFVMLIB            0x7u
#define LC_IDENT               0x8u
#define LC_FVMFILE             0x9u
#define LC_PREPAGE             0xau
#define LC_LOAD_DYLIB          0xcu
#define LC_ID_DYLIB            0xdu
#define LC_LOAD_DYLINKER       0xeu
#define LC_ID_DYLINKER         0xfu
#define LC_PREBOUND_DYLIB      0x10u
#define LC_SEGMENT_64          0x19u
#define LC_CODE_SIGNATURE      0x1du
#define LC_LAZY_LOAD_DYLIB     0x20u
#define LC_ENCRYPTION_INFO     0x21u
#define LC_DYLD_INFO           0x22u
#define LC_VERSION_MIN_MACOSX  0x24u
#define LC_VERSION_MIN_IPHONEOS 0x25u
#define LC_DYLD_ENVIRONMENT    0x27u
#define LC_ENCRYPTION_INFO_64  0x2cu
#define LC_VERSION_MIN_TVOS    0x2fu
#define LC_VERSION_MIN_WATCHOS 0x30u
#define LC_BUILD_VERSION       0x32u
#define LC_LOAD_WEAK_DYLIB     (0x18u | LC_REQ_DYLD)
#define LC_RPATH               (0x1cu | LC_REQ_DYLD)
#define LC_REEXPORT_DYLIB      (0x1fu | LC_REQ_DYLD)
#define LC_DYLD_INFO_ONLY      (0x22u | LC_REQ_DYLD)
#define LC_LOAD_UPWARD_DYLIB   (0x23u | LC_REQ_DYLD)
#define LC_MAIN                (0x28u | LC_REQ_DYLD)
#define LC_DYLD_EXPORTS_TRIE   (0x33u | LC_REQ_DYLD)
#define LC_DYLD_CHAINED_FIXUPS (0x34u | LC_REQ_DYLD)

#define PLATFORM_MACOS 1u
#define SG_PROTECTED_VERSION_1 0x8u
#define VM_PROT_R 1u
#define VM_PROT_W 2u
#define VM_PROT_X 4u
#define ARM_THREAD_STATE64 6u
#define ARM_THREAD_STATE64_COUNT 68u   /* 32-bit words: x0-x28, fp, lr, sp, pc, cpsr, pad */
#define THREAD_CMD_SIZE (16u + ARM_THREAD_STATE64_COUNT * 4u)
#define THREAD_PC_AT (16u + 32u * 8u)  /* pc follows x0-x28, fp, lr, sp */
#define FAT_ALIGN_MAX 15u              /* 2^15: lipo writes 12 or 14 */

/* Every segment command we accept fits the image (reservations included). */
_Static_assert(MACHO_SEG_MAX <= EXEC_MAX_SEGS, "MACHO_SEG_MAX must fit an exec_image");

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

static int same_name(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 16; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}
static int is_name(const uint8_t *a, const char *s) {
    int i = 0;
    for (; s[i]; i++)
        if (a[i] != (uint8_t)s[i]) return 0;
    for (; i < 16; i++)
        if (a[i]) return 0;
    return 1;
}

/* A known CPU type in a fat entry (the probe's plausibility test). */
static int known_cpu(uint32_t t) {
    return t == 7 || t == CPU_TYPE_X86_64 || t == 12 || t == CPU_TYPE_ARM64 || t == 0x0200000cu || t == 18 ||
           t == 0x01000012u;
}

int macho_probe(const void *head, size_t len) {
    const uint8_t *p = head;
    if (len < 8) return 0;
    if (le32(p) == MH_MAGIC_64) {
        uint32_t cpu = le32(p + 4);
        return cpu == CPU_TYPE_ARM64 || cpu == CPU_TYPE_X86_64;
    }
    uint32_t m = be32(p);
    if (m != FAT_MAGIC && m != FAT_MAGIC_64) return 0;
    uint32_t n = be32(p + 4);
    size_t esz = m == FAT_MAGIC_64 ? 32 : 20;
    if (n < 1 || n > MACHO_FAT_MAX || len < 8 + esz) return 0;
    return known_cpu(be32(p + 8));
}

/* ---- fat files: find the one arm64 slice ---- */
struct fat_entry { uint32_t cpu, sub; uint64_t off, size; };

static int fat_slice(const uint8_t *f, size_t len, uint64_t *base, uint64_t *size) {
    if (len < 8) return -MACHO_E_SHORT;
    int is64 = be32(f) == FAT_MAGIC_64;
    uint32_t n = be32(f + 4);
    if (n < 1 || n > MACHO_FAT_MAX) return -MACHO_E_FAT_COUNT;
    uint64_t esz = is64 ? 32 : 20, table_end = 8 + esz * n;
    if (table_end > len) return -MACHO_E_FAT_TABLE;
    struct fat_entry e[MACHO_FAT_MAX];
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *p = f + 8 + esz * i;
        uint32_t align;
        e[i].cpu = be32(p);
        e[i].sub = be32(p + 4);
        if (is64) {
            e[i].off = be64(p + 8);
            e[i].size = be64(p + 16);
            align = be32(p + 24);
        } else {
            e[i].off = be32(p + 8);
            e[i].size = be32(p + 12);
            align = be32(p + 16);
        }
        if (e[i].off > len || e[i].size > len - e[i].off) return -MACHO_E_FAT_BOUNDS;
        if (align > FAT_ALIGN_MAX || e[i].off & ((1ull << align) - 1)) return -MACHO_E_FAT_ALIGN;
        if (e[i].off < table_end) return -MACHO_E_FAT_OVERLAP;
    }
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t j = 0; j < i; j++)
            if (e[i].off < e[j].off + e[j].size && e[j].off < e[i].off + e[i].size) return -MACHO_E_FAT_OVERLAP;
    /* Every slice's own header must agree with its entry: a table that lies
     * about one slice isn't trusted about another. */
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *s = f + e[i].off;
        uint32_t want = e[i].cpu & CPU_ARCH_ABI64 ? MH_MAGIC_64 : MH_MAGIC;
        if (e[i].size < 12 || le32(s) != want || le32(s + 4) != e[i].cpu ||
            (le32(s + 8) & ~CPU_SUBTYPE_MASK) != (e[i].sub & ~CPU_SUBTYPE_MASK))
            return -MACHO_E_FAT_HEADER;
    }
    int found = -1, arm64e = 0, intel = 0, other_arm = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t sub = e[i].sub & ~CPU_SUBTYPE_MASK;
        if (e[i].cpu == CPU_TYPE_ARM64 && (sub == CPU_SUBTYPE_ARM64_ALL || sub == CPU_SUBTYPE_ARM64_V8)) {
            if (found >= 0) return -MACHO_E_FAT_DUP;
            found = (int)i;
        } else if (e[i].cpu == CPU_TYPE_ARM64 && sub == CPU_SUBTYPE_ARM64E) {
            arm64e = 1;
        } else if (e[i].cpu == CPU_TYPE_ARM64) {
            other_arm = 1;
        } else if (e[i].cpu == CPU_TYPE_X86_64) {
            intel = 1;
        }
    }
    if (found < 0)
        return arm64e ? -MACHO_E_ARM64E : other_arm ? -MACHO_E_SUBTYPE : intel ? -MACHO_E_INTEL : -MACHO_E_NO_ARM64;
    /* Its segments' file offsets are 16 KiB aligned within the slice; the
     * slice itself must be too, so they stay aligned in the file (file
     * mappings later). lipo writes 2^14 for arm64. */
    if (e[found].off % MACHO_PAGE) return -MACHO_E_FAT_ALIGN;
    *base = e[found].off;
    *size = e[found].size;
    return 0;
}

/* ---- one thin arm64 executable at f[0, len) (base: where f is in the file) ---- */
struct seg {
    const uint8_t *name;
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t maxprot, initprot, flags;
};

struct parse {
    struct seg seg[MACHO_SEG_MAX];
    int nseg;
    int thread, main, dylinker, id_dylinker, libs, dyld_info, platform, signature, encryption;
    uint64_t pc;                 /* LC_UNIXTHREAD */
    uint64_t entryoff, stacksize;   /* LC_MAIN */
    uint32_t sig_off, sig_size;
};

/* The name in a dylinker command (an lc_str: offset from the command's
 * start, NUL-terminated inside the command) is exactly s. */
static int lc_str_is(const uint8_t *c, uint32_t cmdsize, const char *s) {
    uint32_t off = le32(c + 8);
    if (off < 12 || off >= cmdsize) return 0;
    uint32_t i = 0;
    for (; s[i]; i++)
        if (off + i >= cmdsize || c[off + i] != (uint8_t)s[i]) return 0;
    return off + i < cmdsize && c[off + i] == 0;
}

/* One load command at c (cmdsize bytes, already inside the commands). */
static int command(struct parse *ps, const uint8_t *c, uint32_t cmd, uint32_t cmdsize) {
    switch (cmd) {
    case LC_SEGMENT_64: {
        if (cmdsize < 72 || 72 + 80 * (uint64_t)le32(c + 64) != cmdsize) return -MACHO_E_SEGSIZE;
        if (ps->nseg == MACHO_SEG_MAX) return -MACHO_E_SEG_COUNT;
        for (int i = 0; i < ps->nseg; i++)
            if (same_name(ps->seg[i].name, c + 8)) return -MACHO_E_SEG_DUP;
        struct seg *s = &ps->seg[ps->nseg++];
        s->name = c + 8;
        s->vmaddr = le64(c + 24);
        s->vmsize = le64(c + 32);
        s->fileoff = le64(c + 40);
        s->filesize = le64(c + 48);
        s->maxprot = le32(c + 56);
        s->initprot = le32(c + 60);
        s->flags = le32(c + 68);
        return 0;
    }
    case LC_UNIXTHREAD:
        if (ps->thread++) return -MACHO_E_CMD_DUP;
        if (cmdsize != THREAD_CMD_SIZE || le32(c + 8) != ARM_THREAD_STATE64 ||
            le32(c + 12) != ARM_THREAD_STATE64_COUNT)
            return -MACHO_E_THREAD;
        ps->pc = le64(c + THREAD_PC_AT);
        return 0;
    case LC_THREAD:
        return -MACHO_E_THREAD;
    case LC_MAIN:
        if (ps->main++) return -MACHO_E_CMD_DUP;
        if (cmdsize < 24) return -MACHO_E_CMDSIZE;
        ps->entryoff = le64(c + 8);
        ps->stacksize = le64(c + 16);
        return 0;
    case LC_LOAD_DYLINKER:
        if (ps->dylinker++) return -MACHO_E_CMD_DUP;
        if (cmdsize < 16) return -MACHO_E_CMDSIZE;
        /* Only Apple's own path: ours is mapped in its place (never the
         * file at that path, which C2O doesn't have). */
        return lc_str_is(c, cmdsize, MACHO_DYLD_NAME) ? 0 : -MACHO_E_DYLD_NAME;
    case LC_ID_DYLINKER:
        if (ps->id_dylinker++) return -MACHO_E_CMD_DUP;
        return cmdsize < 16 ? -MACHO_E_CMDSIZE : 0;
    case LC_LOAD_DYLIB: case LC_LAZY_LOAD_DYLIB: case LC_LOAD_WEAK_DYLIB: case LC_REEXPORT_DYLIB:
    case LC_LOAD_UPWARD_DYLIB:
        ps->libs = 1;
        return 0;
    case LC_DYLD_INFO: case LC_DYLD_ENVIRONMENT: case LC_RPATH: case LC_DYLD_INFO_ONLY:
    case LC_DYLD_EXPORTS_TRIE: case LC_DYLD_CHAINED_FIXUPS:
        ps->dyld_info = 1;
        return 0;
    case LC_CODE_SIGNATURE:
        if (ps->signature++) return -MACHO_E_CMD_DUP;
        if (cmdsize != 16) return -MACHO_E_CMDSIZE;
        ps->sig_off = le32(c + 8);
        ps->sig_size = le32(c + 12);
        return 0;
    case LC_ENCRYPTION_INFO: case LC_ENCRYPTION_INFO_64:
        if (ps->encryption++) return -MACHO_E_CMD_DUP;
        if (cmdsize < (cmd == LC_ENCRYPTION_INFO ? 20u : 24u)) return -MACHO_E_CMDSIZE;
        return le32(c + 16) ? -MACHO_E_ENCRYPTED : 0;
    case LC_BUILD_VERSION:
        if (cmdsize < 24 || 24 + 8 * (uint64_t)le32(c + 20) != cmdsize) return -MACHO_E_CMDSIZE;
        if (ps->platform++) return -MACHO_E_CMD_DUP;
        return le32(c + 8) == PLATFORM_MACOS ? 0 : -MACHO_E_PLATFORM;
    case LC_VERSION_MIN_MACOSX:
        if (cmdsize < 16) return -MACHO_E_CMDSIZE;
        return ps->platform++ ? -MACHO_E_CMD_DUP : 0;
    case LC_VERSION_MIN_IPHONEOS: case LC_VERSION_MIN_TVOS: case LC_VERSION_MIN_WATCHOS:
        return -MACHO_E_PLATFORM;
    case LC_SEGMENT: case LC_SYMSEG: case LC_LOADFVMLIB: case LC_IDFVMLIB: case LC_IDENT: case LC_FVMFILE:
    case LC_PREPAGE: case LC_PREBOUND_DYLIB:
        /* Obsolete, or a 32-bit segment in a 64-bit file: refused, not
         * skipped (tools disagree about such files; LC_SEGMENT maps memory). */
        return -MACHO_E_OBSOLETE;
    case LC_ID_DYLIB:
        return -MACHO_E_FILETYPE;               /* a library */
    default:
        /* Unknown: skipped, unless dyld would have to understand it. */
        return cmd & LC_REQ_DYLD ? -MACHO_E_REQ_DYLD : 0;
    }
}

static unsigned prot_flags(uint32_t prot) {
    return (prot & VM_PROT_R ? SEG_R : 0) | (prot & VM_PROT_W ? SEG_W : 0) | (prot & VM_PROT_X ? SEG_X : 0);
}

static int thin(const uint8_t *f, uint64_t len, uint64_t base, struct exec_image *img) {
    if (len < 32) return -MACHO_E_SHORT;
    if (le32(f) != MH_MAGIC_64) return -MACHO_E_MAGIC;
    uint32_t cpu = le32(f + 4), sub = le32(f + 8) & ~CPU_SUBTYPE_MASK;
    if (cpu == CPU_TYPE_X86_64) return -MACHO_E_INTEL;
    if (cpu != CPU_TYPE_ARM64) return -MACHO_E_NO_ARM64;
    if (sub == CPU_SUBTYPE_ARM64E) return -MACHO_E_ARM64E;
    if (sub != CPU_SUBTYPE_ARM64_ALL && sub != CPU_SUBTYPE_ARM64_V8) return -MACHO_E_SUBTYPE;
    uint32_t filetype = le32(f + 12);
    if (filetype != MH_EXECUTE && filetype != MH_DYLINKER) return -MACHO_E_FILETYPE;
    uint32_t ncmds = le32(f + 16), sizeofcmds = le32(f + 20), flags = le32(f + 24);
    uint64_t end = 32 + (uint64_t)sizeofcmds, off = 32;
    if (end > len) return -MACHO_E_CMDS;

    static const struct parse zero;
    struct parse ps = zero;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (end - off < 8) return -MACHO_E_CMDSIZE;
        uint32_t cmd = le32(f + off), cmdsize = le32(f + off + 4);
        if (cmdsize < 8 || cmdsize % 8 || cmdsize > end - off) return -MACHO_E_CMDSIZE;
        int r = command(&ps, f + off, cmd, cmdsize);
        if (r) return r;
        off += cmdsize;
    }
    if (off != end) return -MACHO_E_CMDSIZE;
    if (ps.main && ps.thread) return -MACHO_E_ENTRY_BOTH;
    enum { STATIC, DYNAMIC, DYLD } kind;
    if (filetype == MH_DYLINKER) {
        /* Ours: says it is a dyld, loads nothing, rebases itself. */
        if (!ps.id_dylinker || ps.dylinker || ps.libs) return -MACHO_E_DYLD_FILE;
        if (!ps.main && !ps.thread) return -MACHO_E_NO_ENTRY;
        if (!(flags & MH_PIE)) return -MACHO_E_NOT_PIE;
        kind = DYLD;
    } else if (ps.id_dylinker) {
        return -MACHO_E_FILETYPE;               /* a program claiming to be dyld */
    } else if (ps.dylinker) {
        if (!ps.main) return -MACHO_E_NO_ENTRY;   /* dyld starts LC_MAIN programs only */
        if (!(flags & MH_PIE)) return -MACHO_E_NOT_PIE;
        if (ps.stacksize > EXEC_STACK_MAX) return -MACHO_E_STACK;
        kind = DYNAMIC;
    } else {
        /* Static: nothing would apply fixups, load libraries or start main. */
        if (ps.libs || ps.dyld_info || ps.main) return -MACHO_E_NEEDS_DYLD;
        if (!ps.thread) return -MACHO_E_NO_ENTRY;
        if (flags & MH_PIE) return -MACHO_E_PIE;
        kind = STATIC;
    }

    /* Segments: each on its own, then against each other. */
    uint64_t total = 0;
    for (int i = 0; i < ps.nseg; i++) {
        struct seg *s = &ps.seg[i];
        uint32_t known = VM_PROT_R | VM_PROT_W | VM_PROT_X;
        if (s->flags & SG_PROTECTED_VERSION_1) return -MACHO_E_PROTECTED;
        if ((s->initprot | s->maxprot) & ~known || s->initprot & ~s->maxprot ||
            (s->initprot & (VM_PROT_W | VM_PROT_X)) == (VM_PROT_W | VM_PROT_X))
            return -MACHO_E_SEG_PROT;
        if (s->fileoff > len || s->filesize > len - s->fileoff || s->filesize > s->vmsize) return -MACHO_E_SEG_FILE;
        if (!s->vmsize) continue;                 /* empty: nothing to map or reserve */
        if (s->vmaddr % MACHO_PAGE || s->fileoff % MACHO_PAGE) return -MACHO_E_SEG_ALIGN;
        /* The size may end inside a page (ld64.lld leaves __LINKEDIT's
         * unrounded; macOS maps the whole page): the segment owns it. */
        if (s->vmaddr > USER_IMAGE_TOP || s->vmsize > USER_IMAGE_TOP - s->vmaddr) return -MACHO_E_SEG_RANGE;
        s->vmsize = (s->vmsize + MACHO_PAGE - 1) & ~(MACHO_PAGE - 1);
        if (s->vmsize > USER_IMAGE_TOP - s->vmaddr) return -MACHO_E_SEG_RANGE;
        if (!s->initprot) {
            /* No access: a reservation (__PAGEZERO). Never mapped, so it
             * may start below USER_MIN; it may not carry file bytes. */
            if (s->filesize) return -MACHO_E_SEG_PROT;
            continue;
        }
        if (s->vmaddr < USER_MIN) return -MACHO_E_SEG_RANGE;
        total += s->vmsize;                       /* each <= USER_IMAGE_TOP: no wrap */
        if (total > USER_IMAGE_MAX) return -MACHO_E_SEG_BIG;
    }
    for (int i = 0; i < ps.nseg; i++)
        for (int j = 0; j < i; j++) {
            const struct seg *a = &ps.seg[i], *b = &ps.seg[j];
            if (a->vmsize && b->vmsize && a->vmaddr < b->vmaddr + b->vmsize && b->vmaddr < a->vmaddr + a->vmsize)
                return -MACHO_E_SEG_OVERLAP;
        }

    /* __TEXT maps the header and the commands (dyld reads them there later). */
    const struct seg *text = 0, *linkedit = 0;
    for (int i = 0; i < ps.nseg; i++) {
        if (is_name(ps.seg[i].name, "__TEXT")) text = &ps.seg[i];
        if (is_name(ps.seg[i].name, "__LINKEDIT")) linkedit = &ps.seg[i];
    }
    if (!text || text->fileoff || text->filesize < end || !(text->initprot & VM_PROT_R)) return -MACHO_E_TEXT;
    /* Only __TEXT maps the header: the kernel and dyld find the program's
     * mach_header as the segment with the file's first bytes. */
    for (int i = 0; i < ps.nseg; i++)
        if (&ps.seg[i] != text && ps.seg[i].vmsize && !ps.seg[i].fileoff && ps.seg[i].filesize) return -MACHO_E_TEXT;

    /* LC_MAIN's entry is an offset into __TEXT (which starts the file). */
    if (ps.main) {
        if (ps.entryoff >= text->vmsize) return -MACHO_E_ENTRY;
        ps.pc = text->vmaddr + ps.entryoff;
    }

    /* The entry point: an instruction in an executable segment. */
    int entry_ok = 0;
    for (int i = 0; i < ps.nseg; i++) {
        const struct seg *s = &ps.seg[i];
        if (s->vmsize && (s->initprot & VM_PROT_X) && ps.pc >= s->vmaddr && ps.pc - s->vmaddr < s->vmsize) entry_ok = 1;
    }
    if (!entry_ok || ps.pc % 4) return -MACHO_E_ENTRY;

    /* The code signature: only where it is (inside __LINKEDIT's bytes). */
    if (ps.signature) {
        uint64_t a = ps.sig_off, b = a + ps.sig_size;
        /* __LINKEDIT's bytes are already inside the slice (no wrap: both are
         * 32-bit), so this keeps the signature inside the file too. */
        if (!linkedit || a < linkedit->fileoff || b > linkedit->fileoff + linkedit->filesize)
            return -MACHO_E_SIGNATURE;
    }

    /* The image: segments in load-command order. A no-access segment is a
     * reservation (SEG_RESERVE: nothing ever mapped there); the others keep
     * maxprot as the most mprotect may grant later. A static program is
     * fixed with the personality's default stack; a dynamic program and
     * dyld move in 16 KiB steps (the program to MACHO_MAIN_SLIDE, dyld
     * where the personality asks), the program with a Mac-sized stack
     * (pages appear on first touch). */
    img->entry = ps.pc;
    img->flags = kind == STATIC ? 0 : IMG_RELOC;
    img->align = kind == STATIC ? 0 : MACHO_PAGE;
    img->slide = kind == DYNAMIC ? MACHO_MAIN_SLIDE : 0;
    /* LC_MAIN's stack size is a wish for more, never less than the default. */
    img->stack_size = kind != DYNAMIC ? 0
                      : ps.stacksize > MACHO_STACK_DEFAULT ? (ps.stacksize + MACHO_PAGE - 1) & ~(MACHO_PAGE - 1)
                                                           : MACHO_STACK_DEFAULT;
    img->stack_commit = 0;
    img->nseg = 0;
    for (int i = 0; i < ps.nseg; i++) {
        const struct seg *s = &ps.seg[i];
        if (!s->vmsize) continue;
        struct exec_seg *e = &img->seg[img->nseg++];
        e->vaddr = s->vmaddr;
        e->memsz = s->vmsize;
        if (!s->initprot) {
            e->offset = e->filesz = 0;
            e->flags = SEG_RESERVE;
            e->maxflags = 0;
            continue;
        }
        e->offset = base + s->fileoff;
        e->filesz = s->filesize;
        e->flags = prot_flags(s->initprot);
        e->maxflags = prot_flags(s->maxprot);
    }
    static const char pers[] = "darwin";
    for (unsigned i = 0; i < sizeof pers; i++) img->personality[i] = pers[i];
    return 0;
}

int macho_load(const void *file, size_t len, struct exec_image *img) {
    const uint8_t *f = file;
    if (len < 4) return -MACHO_E_SHORT;
    uint32_t m = be32(f);
    if (m == FAT_MAGIC || m == FAT_MAGIC_64) {
        uint64_t base, size;
        int r = fat_slice(f, len, &base, &size);
        return r ? r : thin(f + base, size, base, img);
    }
    return thin(f, len, 0, img);
}

static const char *const reasons[MACHO_E_COUNT] = {
    [MACHO_OK] = "ok",
    [MACHO_E_SHORT] = "shorter than its header",
    [MACHO_E_MAGIC] = "not a 64-bit Mach-O file",
    [MACHO_E_FAT_COUNT] = "fat file with no slices or more than 16",
    [MACHO_E_FAT_TABLE] = "fat table runs past the end of the file",
    [MACHO_E_FAT_BOUNDS] = "fat slice outside the file",
    [MACHO_E_FAT_ALIGN] = "fat slice not aligned as its entry says",
    [MACHO_E_FAT_OVERLAP] = "fat slices overlap each other or the table",
    [MACHO_E_FAT_HEADER] = "a fat slice's header disagrees with its entry",
    [MACHO_E_FAT_DUP] = "two arm64 slices in one fat file",
    [MACHO_E_ARM64E] = "arm64e program: needs pointer authentication (not yet)",
    [MACHO_E_INTEL] = "Intel program: needs the x86-64 translator (not yet)",
    [MACHO_E_NO_ARM64] = "no arm64 code in it",
    [MACHO_E_SUBTYPE] = "an arm64 CPU subtype this loader doesn't know",
    [MACHO_E_FILETYPE] = "not a program (a library, bundle or object file)",
    [MACHO_E_CMDS] = "load commands run past the end of the file",
    [MACHO_E_CMDSIZE] = "a load command has the wrong size",
    [MACHO_E_CMD_DUP] = "a load command allowed once appears twice",
    [MACHO_E_REQ_DYLD] = "an unknown load command dyld must understand",
    [MACHO_E_NEEDS_DYLD] = "libraries, fixups or LC_MAIN but no LC_LOAD_DYLINKER",
    [MACHO_E_ENTRY_BOTH] = "both LC_MAIN and LC_UNIXTHREAD",
    [MACHO_E_THREAD] = "LC_THREAD, or an LC_UNIXTHREAD that isn't arm64 thread state",
    [MACHO_E_NO_ENTRY] = "no entry point (LC_MAIN with dyld, or LC_UNIXTHREAD)",
    [MACHO_E_ENTRY] = "the entry point isn't in executable code",
    [MACHO_E_SEGSIZE] = "a segment command's size doesn't match its sections",
    [MACHO_E_SEG_FILE] = "a segment's file bytes are outside the file or bigger than the segment",
    [MACHO_E_SEG_ALIGN] = "a segment isn't 16 KiB aligned",
    [MACHO_E_SEG_PROT] = "a segment's protections are wrong (W+X, unknown, above maxprot, or file bytes with no access)",
    [MACHO_E_SEG_RANGE] = "a segment is outside the user address range",
    [MACHO_E_SEG_OVERLAP] = "two segments overlap",
    [MACHO_E_SEG_COUNT] = "too many segments",
    [MACHO_E_SEG_BIG] = "the segments add up to more than 256 MiB",
    [MACHO_E_SEG_DUP] = "two segments with the same name",
    [MACHO_E_PROTECTED] = "an encrypted segment (SG_PROTECTED_VERSION_1)",
    [MACHO_E_ENCRYPTED] = "an encrypted program (App Store encryption)",
    [MACHO_E_TEXT] = "no __TEXT segment holding the header",
    [MACHO_E_PLATFORM] = "built for another Apple platform, not macOS",
    [MACHO_E_SIGNATURE] = "the code signature isn't inside __LINKEDIT",
    [MACHO_E_PIE] = "a static PIE: nothing would relocate it",
    [MACHO_E_OBSOLETE] = "an obsolete load command (or a 32-bit segment)",
    [MACHO_E_DYLD_NAME] = "LC_LOAD_DYLINKER names a dyld other than /usr/lib/dyld",
    [MACHO_E_NOT_PIE] = "a dynamic program that isn't position-independent (MH_PIE)",
    [MACHO_E_DYLD_FILE] = "a dyld file that loads libraries or doesn't say it is dyld",
    [MACHO_E_STACK] = "LC_MAIN asks for a stack over 256 MiB",
};

const char *macho_strerror(int err) {
    if (err < 0) err = -err;
    return err < MACHO_E_COUNT && reasons[err] ? reasons[err] : "unknown Mach-O error";
}
