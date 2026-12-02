/* c2o-dyld v0 (Mac track M2): C2O's own dynamic loader for Mac programs.
 *
 * The kernel maps the program (at a slide) and this dyld (at a slide of
 * its own), then starts dyld at __dyld_start with XNU's start-up frame on
 * the stack. dyld then:
 *   1. rebases itself (its own chained fixups, before any of its pointers
 *      is used; fixups.h has the rule this imposes on the code);
 *   2. reads the program's load commands in memory and maps every library
 *      it names (recursively) with mmap, from the pack's files;
 *   3. resolves every import through the libraries' export tries and
 *      writes every chained fixup (pointer formats 2 and 6);
 *   4. makes read-only what should be (SG_READ_ONLY, the final protections);
 *   5. runs initializers, libraries first, then calls main(argc, argv,
 *      envp, apple) and passes its result to libSystem's exit.
 * A missing function is bound to a stub that says which function was
 * called and stops the program; a missing data symbol stops the launch.
 *
 * What is not here yet (M3): dlopen and the dyld API, @rpath and friends,
 * re-exports, thread-local variables, the classic opcode tables.
 *
 * Formats are the public Mach-O format (docs/modules/mac-dyld.md; the
 * SDK's mach-o headers read as documentation). Our own code: no code from
 * Apple's dyld, Darling or any other loader. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "fixups.h"

/* ---- raw system calls (start.S): value, or -errno ---- */
long dy_exit(long status);
long dy_read(long fd, void *buf, uint64_t n);
long dy_write(long fd, const void *buf, uint64_t n);
long dy_open(const char *path, long flags, long mode);
long dy_close(long fd);
long dy_munmap(void *a, uint64_t n);
long dy_mprotect(void *a, uint64_t n, long prot);
long dy_pread(long fd, void *buf, uint64_t n, uint64_t off);
long dy_mmap(void *a, uint64_t n, long prot, long flags, long fd, uint64_t off);
long dy_fstat(long fd, void *st);

#define PROT_R 1
#define PROT_W 2
#define PROT_X 4
#define MAP_PRIVATE 0x2
#define MAP_FIXED 0x10
#define MAP_ANON 0x1000
#define PAGE 0x4000ull                         /* Darwin's page, what mmap and mprotect take */
#define DYLD_FAIL 127                          /* exit status when a launch can't go on */

/* ---- Mach-O values we read ---- */
#define MH_MAGIC_64 0xfeedfacfu
#define CPU_TYPE_ARM64 0x0100000cu
#define MH_EXECUTE 2u
#define MH_DYLIB 6u
#define LC_REQ_DYLD 0x80000000u
#define LC_SEGMENT_64 0x19u
#define LC_LOAD_DYLIB 0xcu
#define LC_ID_DYLIB 0xdu
#define LC_LAZY_LOAD_DYLIB 0x20u
#define LC_LOAD_WEAK_DYLIB (0x18u | LC_REQ_DYLD)
#define LC_REEXPORT_DYLIB (0x1fu | LC_REQ_DYLD)
#define LC_LOAD_UPWARD_DYLIB (0x23u | LC_REQ_DYLD)
#define LC_DYLD_INFO 0x22u
#define LC_DYLD_INFO_ONLY (0x22u | LC_REQ_DYLD)
#define LC_MAIN (0x28u | LC_REQ_DYLD)
#define LC_DYLD_EXPORTS_TRIE (0x33u | LC_REQ_DYLD)
#define LC_DYLD_CHAINED_FIXUPS (0x34u | LC_REQ_DYLD)
#define SG_READ_ONLY 0x10u
#define SECTION_TYPE 0xffu
#define S_SYMBOL_STUBS 0x8u
#define S_MOD_INIT_FUNC_POINTERS 0x9u
#define S_THREAD_LOCAL_REGULAR 0x11u
#define S_THREAD_LOCAL_INIT_FUNCTION_POINTERS 0x15u
#define S_INIT_FUNC_OFFSETS 0x16u
#define CMDS_MAX 0x10000u                      /* load commands we read from a library */

#define IMAGE_MAX 32
#define DEP_MAX 32
#define MISSING_MAX 256
#define STUBGOT_MAX 4096

/* ---- small helpers (no library) ---- */
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
__attribute__((visibility("hidden"))) void *memset(void *d, int c, size_t n) {
    uint8_t *p = d;
    while (n--) *p++ = (uint8_t)c;
    return d;
}
__attribute__((visibility("hidden"))) void *memcpy(void *d, const void *s, size_t n) {
    uint8_t *p = d;
    const uint8_t *q = s;
    while (n--) *p++ = *q++;
    return d;
}
static uint64_t slen(const char *s) {
    uint64_t n = 0;
    while (s[n]) n++;
    return n;
}
static int streq(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}
static int prefix(const char *s, const char *p) {
    while (*p)
        if (*s++ != *p++) return 0;
    return 1;
}
static uint64_t page_up(uint64_t a) { return (a + PAGE - 1) & ~(PAGE - 1); }

/* Messages to fd 2: strings and numbers, written in one go. */
static char msg[512];
static uint64_t msg_len;
static void put(const char *s) {
    while (*s && msg_len < sizeof msg) msg[msg_len++] = *s++;
}
static void put_hex(uint64_t v) {
    char b[19];
    int i = 18;
    b[i] = 0;
    do b[--i] = "0123456789abcdef"[v & 15]; while (v >>= 4);
    b[--i] = 'x';
    b[--i] = '0';
    put(b + i);
}
static void put_dec(long v) {
    char b[24];
    int i = 23;
    uint64_t u = v < 0 ? -(uint64_t)v : (uint64_t)v;
    b[i] = 0;
    do b[--i] = (char)('0' + u % 10); while (u /= 10);
    if (v < 0) b[--i] = '-';
    put(b + i);
}
static void say(void) {
    put("\n");
    dy_write(2, msg, msg_len);
    msg_len = 0;
}
static const char *prog = "program";
__attribute__((noreturn)) static void fail(void) {
    say();
    dy_exit(DYLD_FAIL);
    __builtin_unreachable();
}

/* Bump memory for dyld's own tables (never freed: a launch is short). */
static uint8_t *pool;
static uint64_t pool_left;
static void *alloc(uint64_t n) {
    n = (n + 15) & ~15ull;
    if (n > pool_left) {
        uint64_t size = page_up(n > (1u << 20) ? n : (1u << 20));
        long p = dy_mmap(0, size, PROT_R | PROT_W, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p < 0) {
            put("dyld: out of memory");
            fail();
        }
        pool = (uint8_t *)p;
        pool_left = size;
    }
    void *r = pool;
    pool += n;
    pool_left -= n;
    return r;
}

/* ---- images ---- */
struct image {
    const char *name;                          /* install name, or the program's path */
    uint8_t *mh;                               /* its mach_header now */
    uint64_t base, slide;                      /* unslid header address; runtime = unslid + slide */
    struct cf_seg seg[CF_SEG_MAX];
    uint64_t seg_fileoff[CF_SEG_MAX], seg_filesize[CF_SEG_MAX];
    uint32_t seg_prot[CF_SEG_MAX], seg_flags[CF_SEG_MAX];
    const uint8_t *seg_cmd[CF_SEG_MAX];        /* its LC_SEGMENT_64, for the sections */
    uint32_t nseg;
    const uint8_t *fixups, *trie;
    uint64_t fixups_size, trie_size;
    int dep[DEP_MAX];                          /* image index per library ordinal (1-based), -1: weak and absent */
    int ndep;
    int has_main;
    uint64_t entryoff;
    int initialized, visiting;
};
static struct image img[IMAGE_MAX];
static int nimg;
static int show;                               /* C2O_DYLD_SHOW=1: say where everything went */

/* A linkedit blob (dataoff, datasize) as an address now, or 0. */
static const uint8_t *linkedit(const struct image *im, uint32_t off, uint32_t size) {
    for (uint32_t i = 0; i < im->nseg; i++) {
        uint64_t fo = im->seg_fileoff[i], fs = im->seg_filesize[i];
        if (fs && off >= fo && (uint64_t)off + size <= fo + fs) return im->seg[i].mem + (off - fo);
    }
    return 0;
}

/* Read the load commands of an image mapped at mh (sizeofcmds already
 * checked against what's mapped). Records segments, fixups, trie, entry;
 * calls dep() for each library it loads. 0, or -1 with a message. */
static int parse(struct image *im, uint8_t *mh, int (*dep)(struct image *, const uint8_t *cmd, uint32_t kind)) {
    uint32_t ncmds = cf_rd32(mh + 16), sizeofcmds = cf_rd32(mh + 20);
    const uint8_t *c = mh + 32, *end = c + sizeofcmds;
    uint32_t fix_off = 0, fix_size = 0, trie_off = 0, trie_size = 0;
    int have_fix = 0, have_trie = 0;
    im->mh = mh;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (end - c < 8) goto bad;
        uint32_t cmd = cf_rd32(c), size = cf_rd32(c + 4);
        if (size < 8 || size % 8 || size > (uint64_t)(end - c)) goto bad;
        switch (cmd) {
        case LC_SEGMENT_64: {
            if (im->nseg == CF_SEG_MAX || size < 72) goto bad;
            uint32_t n = im->nseg++;
            im->seg[n].vmaddr = cf_rd64(c + 24);
            im->seg[n].vmsize = cf_rd64(c + 32);
            im->seg_fileoff[n] = cf_rd64(c + 40);
            im->seg_filesize[n] = cf_rd64(c + 48);
            im->seg_prot[n] = cf_rd32(c + 60);
            im->seg_flags[n] = cf_rd32(c + 68);
            im->seg_cmd[n] = c;
            if (72 + 80 * (uint64_t)cf_rd32(c + 64) != size) goto bad;
            if (im->seg_fileoff[n] == 0 && im->seg_filesize[n]) im->base = im->seg[n].vmaddr;
            break;
        }
        case LC_DYLD_CHAINED_FIXUPS:
            if (size < 16) goto bad;
            fix_off = cf_rd32(c + 8);
            fix_size = cf_rd32(c + 12);
            have_fix = 1;
            break;
        case LC_DYLD_EXPORTS_TRIE:
            if (size < 16) goto bad;
            trie_off = cf_rd32(c + 8);
            trie_size = cf_rd32(c + 12);
            have_trie = 1;
            break;
        case LC_DYLD_INFO:
        case LC_DYLD_INFO_ONLY:
            put("dyld: ");
            put(im->name);
            put(" uses the classic dyld opcode tables (built for macOS 11): not yet (M3)");
            return -1;
        case LC_MAIN:
            if (size < 24) goto bad;
            im->has_main = 1;
            im->entryoff = cf_rd64(c + 8);
            break;
        case LC_LOAD_DYLIB:
        case LC_LOAD_WEAK_DYLIB:
        case LC_REEXPORT_DYLIB:
        case LC_LOAD_UPWARD_DYLIB:
        case LC_LAZY_LOAD_DYLIB:
            if (size < 24 || !dep || dep(im, c, cmd)) return dep ? -1 : (put("dyld: libraries where none may be"), -1);
            break;
        default:
            break;
        }
        c += size;
    }
    im->slide = (uint64_t)mh - im->base;
    for (uint32_t i = 0; i < im->nseg; i++) {
        im->seg[i].mem = (uint8_t *)(im->seg[i].vmaddr + im->slide);
        im->seg[i].writable = (im->seg_prot[i] & PROT_W) != 0;
    }
    if (have_fix && !(im->fixups = linkedit(im, fix_off, fix_size))) goto bad;
    if (have_trie && !(im->trie = linkedit(im, trie_off, trie_size))) goto bad;
    im->fixups_size = fix_size;
    im->trie_size = trie_size;
    return 0;
bad:
    put("dyld: ");
    put(im->name);
    put(": malformed load commands");
    return -1;
}

/* ---- the self-rebase ----
 * Runs first, before any of dyld's own pointers is fixed: nothing it
 * calls may read a pointer from static data. The image struct lives on
 * the stack; string literals and code addresses are PC-relative. */
/* The linker's symbol for our own header (asm name: no extra underscore). */
extern const uint8_t self_header[] __asm__("__mh_execute_header") __attribute__((visibility("hidden")));

/* A pointer in static data the self-rebase must fix: afterwards it holds
 * the address the code computes PC-relative, or dyld stops. */
static const char rebase_probe[] = "c2o-dyld";
static const char *const volatile rebase_probe_ptr = rebase_probe;

static int rebase_self(struct image *self) {
    if (parse(self, (uint8_t *)self_header, 0)) return -1;
    if (!self->fixups) return -1;
    struct cf_image ci = { self->fixups, self->fixups_size, self->seg, self->nseg, self->base, self->slide, 0, 0 };
    uint64_t n;
    if (cf_walk(&ci, 0, 0, &n)) return -1;
    return rebase_probe_ptr == rebase_probe ? 0 : -1;
}

/* ---- loading libraries ---- */
/* Install names to the pack's files: /usr/lib/<name> is /packs/mac/usr/lib/<name>. */
static const char pack_root[] = "/packs/mac";

static int find_loaded(const char *name) {
    for (int i = 0; i < nimg; i++)
        if (streq(img[i].name, name)) return i;
    return -1;
}

static int load_library(const char *name);

static int add_dep(struct image *im, const uint8_t *c, uint32_t kind) {
    uint32_t size = cf_rd32(c + 4), off = cf_rd32(c + 8);
    if (off < 24 || off >= size) return put("dyld: bad library command"), -1;
    const char *name = (const char *)c + off;
    uint64_t k = off;
    while (k < size && c[k]) k++;
    if (k == size) return put("dyld: bad library command"), -1;
    if (im->ndep == DEP_MAX) return put("dyld: too many libraries"), -1;
    if (kind == LC_REEXPORT_DYLIB) {
        put("dyld: ");
        put(im->name);
        put(" re-exports ");
        put(name);
        put(": not yet (M3)");
        return -1;
    }
    int idx = load_library(name);
    if (idx == -2) return -1;                  /* a message is waiting */
    if (idx < 0) {
        if (kind != LC_LOAD_WEAK_DYLIB) {
            put("dyld: library not loaded: ");
            put(name);
            put(" (needed by ");
            put(im->name);
            put("; C2O's Mac pack doesn't have it)");
            return -1;
        }
        if (show) {
            put("dyld: weak library ");
            put(name);
            put(" isn't there: its symbols are 0");
            say();
        }
    }
    im->dep[im->ndep++] = idx;
    return 0;
}

/* Map a library file: -1 if it isn't there, -2 after a message, else its index. */
static int load_library(const char *name) {
    int idx = find_loaded(name);
    if (idx >= 0) return idx;
    if (!prefix(name, "/usr/lib/")) return -1;   /* @rpath, frameworks: M3 */
    uint64_t nl = slen(name);
    char *path = alloc(sizeof pack_root + nl);
    memcpy(path, pack_root, sizeof pack_root - 1);
    memcpy(path + sizeof pack_root - 1, name, nl + 1);
    long fd = dy_open(path, 0, 0);
    if (fd < 0) return -1;
    if (nimg == IMAGE_MAX) {
        put("dyld: too many images");
        return -2;
    }
    struct image *im = &img[nimg];
    memset(im, 0, sizeof *im);
    im->name = name;
    uint8_t st[144], h[32];
    if (dy_fstat(fd, st) < 0 || dy_pread(fd, h, 32, 0) != 32) goto bad;
    uint64_t fsize = cf_rd64(st + 96);
    uint32_t sizeofcmds = cf_rd32(h + 20), ncmds = cf_rd32(h + 16);
    if (cf_rd32(h) != MH_MAGIC_64 || cf_rd32(h + 4) != CPU_TYPE_ARM64 || (cf_rd32(h + 8) & 0xffffff) > 1 ||
        cf_rd32(h + 12) != MH_DYLIB || sizeofcmds > CMDS_MAX || 32 + (uint64_t)sizeofcmds > fsize)
        goto bad;
    uint8_t *cmds = alloc(32 + sizeofcmds);
    if (dy_pread(fd, cmds, 32 + sizeofcmds, 0) != 32 + (long)sizeofcmds) goto bad;
    /* The segments: 16 KiB aligned, inside the file, no W+X, no overlaps;
     * their span is reserved first, then each is mapped into it. */
    uint64_t lo = ~0ull, hi = 0;
    struct { uint64_t va, vs, fo, fs; uint32_t prot; } sg[CF_SEG_MAX];
    int n = 0;
    const uint8_t *c = cmds + 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (cmds + 32 + sizeofcmds - c < 8) goto bad;
        uint32_t cmd = cf_rd32(c), size = cf_rd32(c + 4);
        if (size < 8 || size > (uint64_t)(cmds + 32 + sizeofcmds - c)) goto bad;
        if (cmd == LC_SEGMENT_64) {
            if (size < 72 || n == CF_SEG_MAX) goto bad;
            sg[n].va = cf_rd64(c + 24);
            sg[n].vs = cf_rd64(c + 32);
            sg[n].fo = cf_rd64(c + 40);
            sg[n].fs = cf_rd64(c + 48);
            sg[n].prot = cf_rd32(c + 60);
            if (sg[n].vs) {
                if (sg[n].va % PAGE || sg[n].fo % PAGE || sg[n].fs > sg[n].vs || sg[n].fo > fsize ||
                    sg[n].fs > fsize - sg[n].fo || sg[n].vs > (1ull << 36) || sg[n].va > (1ull << 46) ||
                    (sg[n].prot & (PROT_W | PROT_X)) == (PROT_W | PROT_X) || (sg[n].prot & ~7u))
                    goto bad;
                sg[n].vs = page_up(sg[n].vs);     /* ld64.lld leaves __LINKEDIT's size unrounded */
                for (int j = 0; j < n; j++)
                    if (sg[j].vs && sg[n].va < sg[j].va + sg[j].vs && sg[j].va < sg[n].va + sg[n].vs) goto bad;
                if (sg[n].va < lo) lo = sg[n].va;
                if (page_up(sg[n].va + sg[n].vs) > hi) hi = page_up(sg[n].va + sg[n].vs);
                if (!sg[n].fo && sg[n].fs < 32 + (uint64_t)sizeofcmds) goto bad;
            }
            n++;
        }
        c += size;
    }
    if (hi <= lo) goto bad;
    long base = dy_mmap(0, hi - lo, 0, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (base < 0) goto bad;
    uint64_t slide = (uint64_t)base - lo;
    uint8_t *mh = 0;
    for (int i = 0; i < n; i++) {
        if (!sg[i].vs) continue;
        uint8_t *at = (uint8_t *)(sg[i].va + slide);
        uint64_t fmap = page_up(sg[i].fs);
        if (fmap > sg[i].vs) fmap = sg[i].vs;
        /* Writable until the fixups are done; the final protection later. */
        if (sg[i].fs && dy_mmap(at, fmap, PROT_R | PROT_W, MAP_FIXED | MAP_PRIVATE, fd, sg[i].fo) != (long)at) goto bad;
        if (sg[i].vs > fmap &&
            dy_mmap(at + fmap, sg[i].vs - fmap, PROT_R | PROT_W, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0) != (long)(at + fmap))
            goto bad;
        /* The file's bytes after the segment's in its last page belong to
         * the next segment: zeros here. */
        if (sg[i].fs < fmap) memset(at + sg[i].fs, 0, fmap - sg[i].fs);
        if (!sg[i].fo && sg[i].fs) mh = at;
    }
    dy_close(fd);
    fd = -1;
    if (!mh) goto bad;
    nimg++;
    if (parse(im, mh, add_dep)) return -2;
    /* parse saw the real protections; everything is writable until fixups. */
    for (uint32_t i = 0; i < im->nseg; i++) im->seg[i].writable = 1;
    if (show) {
        put("dyld: ");
        put(name);
        put(" at ");
        put_hex((uint64_t)mh);
        say();
    }
    return (int)(im - img);
bad:
    if (fd >= 0) dy_close(fd);
    put("dyld: ");
    put(path);
    put(": not a library dyld can map");
    return -2;
}

/* ---- binding ---- */
static uint64_t lookup(struct image *in, const char *name, int *found) {
    struct trie_export e;
    *found = 0;
    if (!in->trie) return 0;
    int r = trie_find(in->trie, in->trie_size, name, &e);
    if (r < 0) {
        put("dyld: ");
        put(in->name);
        put(": malformed export trie");
        fail();
    }
    if (!r) return 0;
    uint64_t kind = e.flags & TRIE_KIND_MASK;
    if (e.flags & TRIE_REEXPORT) {
        put("dyld: ");
        put(name);
        put(" is re-exported by ");
        put(in->name);
        put(": not yet (M3)");
        fail();
    }
    if (kind == TRIE_KIND_THREAD_LOCAL) {
        put("dyld: ");
        put(name);
        put(" is a thread-local variable: not yet (M3)");
        fail();
    }
    *found = 1;
    if (kind == TRIE_KIND_ABSOLUTE) return e.value;
    /* Regular, or stub-and-resolver: the stub calls the resolver itself. */
    return (uint64_t)in->mh + e.value;
}

/* Missing functions get a stub each: x0 = the name, then missing_called. */
struct missing {
    const char *name;
    const struct image *by;
    uint64_t stub;
};
static struct missing missing[MISSING_MAX];
static int nmissing;
static uint32_t *stub_page;                    /* the stubs, RW until made RX */
static uint64_t stub_page_size;

__attribute__((noreturn, used)) static void missing_called(const char *name) {
    put("dyld: ");
    put(prog);
    put(" called ");
    put(name);
    put(", which C2O's Mac libraries don't have yet");
    fail();
}

static uint64_t missing_stub(const char *name, const struct image *by) {
    for (int i = 0; i < nmissing; i++)
        if (streq(missing[i].name, name)) return missing[i].stub;
    if (nmissing == MISSING_MAX) {
        put("dyld: too many missing symbols");
        fail();
    }
    if (!stub_page) {
        stub_page_size = page_up(MISSING_MAX * 32);
        long p = dy_mmap(0, stub_page_size, PROT_R | PROT_W, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p < 0) {
            put("dyld: out of memory");
            fail();
        }
        stub_page = (uint32_t *)p;
    }
    /* ldr x0, #16; ldr x16, #20; br x16; nop; .quad name; .quad missing_called */
    uint32_t *s = stub_page + nmissing * 8;
    s[0] = 0x58000080u;
    s[1] = 0x580000b0u;
    s[2] = 0xd61f0200u;
    s[3] = 0xd503201fu;
    uint64_t a = (uint64_t)name, b = (uint64_t)missing_called;
    memcpy(&s[4], &a, 8);
    memcpy(&s[6], &b, 8);
    missing[nmissing] = (struct missing){ name, by, (uint64_t)s };
    return missing[nmissing++].stub;
}

/* The GOT slots a stub jumps through (adrp x16 + ldr x16, [x16, #n]): a
 * missing import bound only there is a function. */
static uint64_t stubgot[STUBGOT_MAX];
static int nstubgot;
static void collect_stubs(const struct image *im) {
    for (uint32_t i = 0; i < im->nseg; i++) {
        const uint8_t *c = im->seg_cmd[i];
        uint32_t nsect = cf_rd32(c + 64);
        for (uint32_t k = 0; k < nsect; k++) {
            const uint8_t *s = c + 72 + 80 * k;
            if ((cf_rd32(s + 64) & SECTION_TYPE) != S_SYMBOL_STUBS || cf_rd32(s + 72) != 12) continue;   /* reserved2: stub size */
            uint64_t va = cf_rd64(s + 32), size = cf_rd64(s + 40), addr = va + im->slide;
            /* inside its segment, as the load command says */
            if (!size || va < im->seg[i].vmaddr || size > im->seg[i].vmsize ||
                va - im->seg[i].vmaddr > im->seg[i].vmsize - size)
                continue;
            for (uint64_t o = 0; o + 12 <= size && nstubgot < STUBGOT_MAX; o += 12) {
                const uint8_t *p = (const uint8_t *)(addr + o);
                uint32_t adrp = cf_rd32(p), ldr = cf_rd32(p + 4);
                if ((adrp & 0x9f00001fu) != 0x90000010u || (ldr & 0xffc003ffu) != 0xf9400210u) continue;
                int64_t imm = (int64_t)(((adrp >> 29) & 3) | ((adrp >> 5) & 0x7ffff) << 2);
                imm = (imm << 43) >> 43;          /* 21 bits, signed */
                uint64_t page = ((addr + o) & ~0xfffull) + (uint64_t)(imm << 12);
                stubgot[nstubgot++] = page + ((ldr >> 10) & 0xfff) * 8;
            }
        }
    }
}

struct bind_ctx {
    const struct image *im;
    const uint64_t *value;
    const uint8_t *is_missing;
};
static void bind_seen(void *ctx, uint8_t *at, uint32_t ord) {
    struct bind_ctx *b = ctx;
    if (!b->is_missing[ord]) return;
    for (int i = 0; i < nstubgot; i++)
        if (stubgot[i] == (uint64_t)at) return;   /* reached only through a stub: a function */
    struct cf_image ci = { b->im->fixups, b->im->fixups_size, b->im->seg, b->im->nseg, b->im->base, b->im->slide, 0, 0 };
    struct cf_import imp;
    cf_import(&ci, ord, &imp);
    put("dyld: ");
    put(b->im->name);
    put(" needs data ");
    put(imp.name);
    put(", which C2O's Mac libraries don't have yet");
    fail();
}

static void bind_image(struct image *im) {
    if (!im->fixups) return;
    struct cf_image ci = { im->fixups, im->fixups_size, im->seg, im->nseg, im->base, im->slide, 0, 0 };
    uint32_t count;
    int r = cf_check(&ci, &count);
    if (r) goto bad;
    uint64_t *value = alloc((uint64_t)count * 8 + 8);
    uint8_t *is_missing = alloc((uint64_t)count + 1);
    nstubgot = 0;
    collect_stubs(im);
    for (uint32_t i = 0; i < count; i++) {
        struct cf_import imp;
        if ((r = cf_import(&ci, i, &imp))) goto bad;
        int found = 0;
        uint64_t v = 0;
        if (imp.ordinal > 0) {
            if (imp.ordinal > im->ndep) {
                put("dyld: ");
                put(im->name);
                put(": import ");
                put(imp.name);
                put(" names library ");
                put_dec(imp.ordinal);
                put(", which it doesn't load");
                fail();
            }
            int d = im->dep[imp.ordinal - 1];
            if (d >= 0) v = lookup(&img[d], imp.name, &found);
        } else if (imp.ordinal == 0) {
            v = lookup(im, imp.name, &found);
        } else if (imp.ordinal == -1) {
            v = lookup(&img[0], imp.name, &found);
        } else if (imp.ordinal == -2 || imp.ordinal == -3) {
            for (int k = 0; k < nimg && !found; k++) v = lookup(&img[k], imp.name, &found);
        } else {
            put("dyld: unknown library ordinal ");
            put_dec(imp.ordinal);
            fail();
        }
        is_missing[i] = 0;
        if (found) value[i] = v + (uint64_t)imp.addend;
        else if (imp.weak) value[i] = 0;           /* a weak import that isn't there is NULL */
        else {
            value[i] = missing_stub(imp.name, im);
            is_missing[i] = 1;
        }
    }
    struct bind_ctx bc = { im, value, is_missing };
    ci.bind_seen = bind_seen;
    ci.ctx = &bc;
    uint64_t done;
    if ((r = cf_walk(&ci, value, count, &done))) goto bad;
    return;
bad:
    put("dyld: ");
    put(im->name);
    put(": bad chained fixups (");
    put_dec(r);
    put(")");
    fail();
}

/* Final protections: each segment's own, read-only for SG_READ_ONLY. */
static void protect(struct image *im, int all) {
    for (uint32_t i = 0; i < im->nseg; i++) {
        if (!im->seg[i].vmsize) continue;
        uint32_t prot = im->seg_prot[i];
        if (im->seg_flags[i] & SG_READ_ONLY) prot &= ~(uint32_t)PROT_W;
        if (!all && !(im->seg_flags[i] & SG_READ_ONLY)) continue;
        if (!prot) continue;                       /* __PAGEZERO: the kernel's reservation */
        if (dy_mprotect(im->seg[i].mem, page_up(im->seg[i].vmsize), prot) < 0) {
            put("dyld: can't protect ");
            put(im->name);
            fail();
        }
    }
}

/* ---- initializers ---- */
struct program_vars {
    const void *mh;
    int *argc;
    char ***argv;
    char ***envp;
    const char **progname;
};
typedef void (*init_fn)(int, char **, char **, char **, const struct program_vars *);

static int g_argc;
static char **g_argv, **g_envp, **g_apple;
static const char *g_progname;

static void check_tlv(const struct image *im) {
    for (uint32_t i = 0; i < im->nseg; i++) {
        const uint8_t *c = im->seg_cmd[i];
        for (uint32_t k = 0; k < cf_rd32(c + 64); k++) {
            uint32_t t = cf_rd32(c + 72 + 80 * k + 64) & SECTION_TYPE;
            if (t >= S_THREAD_LOCAL_REGULAR && t <= S_THREAD_LOCAL_INIT_FUNCTION_POINTERS) {
                put("dyld: ");
                put(im->name);
                put(" has thread-local variables: not yet (M3)");
                fail();
            }
        }
    }
}

static void run_inits(int i) {
    struct image *im = &img[i];
    if (im->initialized || im->visiting) return;
    im->visiting = 1;
    for (int d = 0; d < im->ndep; d++)
        if (im->dep[d] >= 0) run_inits(im->dep[d]);
    im->visiting = 0;
    im->initialized = 1;
    struct program_vars vars = { img[0].mh, &g_argc, &g_argv, &g_envp, &g_progname };
    for (uint32_t s = 0; s < im->nseg; s++) {
        const uint8_t *c = im->seg_cmd[s];
        for (uint32_t k = 0; k < cf_rd32(c + 64); k++) {
            const uint8_t *sec = c + 72 + 80 * k;
            uint32_t type = cf_rd32(sec + 64) & SECTION_TYPE;
            uint64_t addr = cf_rd64(sec + 32), size = cf_rd64(sec + 40);
            if (type != S_MOD_INIT_FUNC_POINTERS && type != S_INIT_FUNC_OFFSETS) continue;
            if (addr < im->seg[s].vmaddr || size > im->seg[s].vmsize || addr - im->seg[s].vmaddr > im->seg[s].vmsize - size) {
                put("dyld: ");
                put(im->name);
                put(": initializer section outside its segment");
                fail();
            }
            uint8_t *p = (uint8_t *)(addr + im->slide);
            if (type == S_MOD_INIT_FUNC_POINTERS)
                for (uint64_t o = 0; o + 8 <= size; o += 8) ((init_fn)cf_rd64(p + o))(g_argc, g_argv, g_envp, g_apple, &vars);
            else
                for (uint64_t o = 0; o + 4 <= size; o += 4)
                    ((init_fn)(im->mh + cf_rd32(p + o)))(g_argc, g_argv, g_envp, g_apple, &vars);
        }
    }
}

/* ---- start ---- */
static const char *env_value(char **envp, const char *name) {
    for (char **e = envp; *e; e++) {
        const char *s = *e, *n = name;
        while (*n && *s == *n) s++, n++;
        if (!*n && *s == '=') return s + 1;
    }
    return 0;
}

__attribute__((noreturn, used)) void dyld_main(uint64_t *sp) {
    struct image self;
    memset(&self, 0, sizeof self);
    self.name = "dyld";
    if (rebase_self(&self)) {
        put("dyld: can't rebase itself");
        fail();
    }
    /* From here on dyld's own pointers are good. */
    protect(&self, 0);
    uint8_t *main_mh = (uint8_t *)sp[0];
    g_argc = (int)sp[1];
    g_argv = (char **)&sp[2];
    g_envp = g_argv + g_argc + 1;
    char **a = g_envp;
    while (*a) a++;
    g_apple = a + 1;
    const char *exe = env_value(g_apple, "executable_path");
    prog = exe ? exe : g_argc > 0 ? g_argv[0] : "program";
    g_progname = prog;
    const char *sh = env_value(g_envp, "C2O_DYLD_SHOW");
    show = sh && sh[0] == '1';
    if (show) {
        put("dyld: dyld at ");
        put_hex((uint64_t)self_header);
        put(" (slide ");
        put_hex(self.slide);
        put(")");
        say();
    }

    /* The program, as the kernel mapped it; then its libraries. */
    if (!main_mh || cf_rd32(main_mh) != MH_MAGIC_64 || cf_rd32(main_mh + 12) != MH_EXECUTE) {
        put("dyld: no program to start");
        fail();
    }
    struct image *m = &img[nimg++];
    m->name = prog;
    if (parse(m, main_mh, add_dep)) fail();
    if (!m->has_main) {
        put("dyld: ");
        put(prog);
        put(" has no LC_MAIN");
        fail();
    }
    if (show) {
        put("dyld: ");
        put(prog);
        put(" at ");
        put_hex((uint64_t)main_mh);
        put(" (slide ");
        put_hex(m->slide);
        put(")");
        say();
    }
    for (int i = 0; i < nimg; i++) check_tlv(&img[i]);
    for (int i = 0; i < nimg; i++) bind_image(&img[i]);
    if (nmissing) {
        /* The to-do list for libSystem: every missing function, once. */
        for (int i = 0; i < nmissing; i++) {
            put("dyld: missing function ");
            put(missing[i].name);
            put(" (needed by ");
            put(missing[i].by->name);
            put("; calling it stops the program)");
            say();
        }
        if (dy_mprotect(stub_page, stub_page_size, PROT_R | PROT_X) < 0) {
            put("dyld: can't make the missing-function stubs executable");
            fail();
        }
    }
    /* The program's own segments are as the kernel mapped them (read-only
     * data aside); libraries get their protections now. */
    for (int i = 0; i < nimg; i++) protect(&img[i], i > 0);
    run_inits(0);

    int (*main_fn)(int, char **, char **, char **) = (int (*)(int, char **, char **, char **))(main_mh + m->entryoff);
    int r = main_fn(g_argc, g_argv, g_envp, g_apple);
    /* libSystem's exit runs atexit functions and flushes stdio. */
    int found = 0;
    uint64_t ex = 0;
    for (int i = 1; i < nimg && !found; i++) ex = lookup(&img[i], "_exit", &found);
    if (found) ((void (*)(int))ex)(r);
    dy_exit(r);
    __builtin_unreachable();
}
