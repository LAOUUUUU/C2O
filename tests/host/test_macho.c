/* Host tests for the Mach-O parser (packs/mac/macho.c, Mac track M1):
 * the committed fixtures (tests/fixtures/mac, built by
 * tools/mac/mkfixtures.sh), every refusal made by editing a good file, a
 * small writer for shapes Apple's ld won't make, truncation at every
 * length, and a mutation fuzzer (MACHO_FUZZ inputs, default 300,000) run
 * under ASan/UBSan whose accepted images are re-checked against the rules
 * by code that doesn't share the parser's. `test_macho --show FILE...`
 * prints what the parser makes of each FILE (tools/mac/macho_oracle.py compares that
 * with llvm-objdump). Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "macho.h"

#ifndef FIXDIR
#define FIXDIR "tests/fixtures/mac"
#endif

/* ---- little helpers ---- */
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t rbe32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wbe32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }
static void wbe64(uint8_t *p, uint64_t v) { wbe32(p, (uint32_t)(v >> 32)); wbe32(p + 4, (uint32_t)v); }

struct blob { uint8_t *p; size_t n; };

static struct blob slurp(const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", FIXDIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "can't open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    struct blob b = { malloc((size_t)n), (size_t)n };
    if (fread(b.p, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    return b;
}

static struct blob dup_blob(struct blob b) {
    struct blob c = { malloc(b.n), b.n };
    memcpy(c.p, b.p, b.n);
    return c;
}

/* Load a copy of exactly n bytes (so ASan sees any read past the end). */
static int load_n(const uint8_t *p, size_t n, struct exec_image *img) {
    uint8_t *c = malloc(n ? n : 1);
    memcpy(c, p, n);
    int r = macho_load(c, n, img);
    free(c);
    return r;
}
static int load(struct blob b, struct exec_image *img) { return load_n(b.p, b.n, img); }
static int err(struct blob b) {
    struct exec_image img;
    int r = load(b, &img);
    free(b.p);
    return r;
}

/* Offset of the nth (0-based) load command with this cmd, or 0. */
static size_t find_cmd(const uint8_t *m, uint32_t cmd, int nth) {
    uint32_t ncmds = rd32(m + 16);
    size_t off = 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (rd32(m + off) == cmd && nth-- == 0) return off;
        off += rd32(m + off + 4);
    }
    return 0;
}
#define LC_SEGMENT_64 0x19u
#define LC_UNIXTHREAD 0x5u
#define LC_UUID       0x1bu
#define LC_SOURCE_VERSION 0x2au
#define LC_CODE_SIGNATURE 0x1du
#define LC_LOAD_DYLINKER 0xeu
#define LC_ID_DYLINKER 0xfu
#define LC_LOAD_DYLIB 0xcu
#define LC_MAIN 0x80000028u

static size_t find_seg(const uint8_t *m, const char *name) {
    for (int i = 0; i < 16; i++) {
        size_t o = find_cmd(m, LC_SEGMENT_64, i);
        if (!o) return 0;
        if (strncmp((const char *)m + o + 8, name, 16) == 0) return o;
    }
    return 0;
}
/* segment_command_64 fields */
#define S_VMADDR 24
#define S_VMSIZE 32
#define S_FILEOFF 40
#define S_FILESIZE 48
#define S_MAXPROT 56
#define S_INITPROT 60
#define S_NSECTS 64
#define S_FLAGS 68
/* LC_UNIXTHREAD: pc is register 32 of ARM_THREAD_STATE64 */
#define T_PC (16 + 32 * 8)

/* ---- a writer for shapes Apple's ld doesn't make ---- */
struct wseg { const char *name; uint64_t vmaddr, vmsize, fileoff, filesize; uint32_t prot; };

static struct blob write_macho3(const struct wseg *s, int n, uint64_t pc, int threads, const uint32_t *extra, int nextra);
static struct blob write_macho(const struct wseg *s, int n, uint64_t pc) { return write_macho3(s, n, pc, 1, 0, 0); }
static struct blob write_macho2(const struct wseg *s, int n, uint64_t pc, int threads) {
    return write_macho3(s, n, pc, threads, 0, 0);
}
/* extra: sizes of unknown commands (0x7f) put after the thread(s) */
static struct blob write_macho3(const struct wseg *s, int n, uint64_t pc, int threads, const uint32_t *extra, int nextra) {
    uint32_t sizeofcmds = (uint32_t)(72 * n + 288 * threads);
    for (int i = 0; i < nextra; i++) sizeofcmds += extra[i];
    uint64_t end = 0;
    for (int i = 0; i < n; i++) if (s[i].fileoff + s[i].filesize > end) end = s[i].fileoff + s[i].filesize;
    struct blob b = { calloc(1, end), end };
    wr32(b.p, MH_MAGIC_64); wr32(b.p + 4, CPU_TYPE_ARM64); wr32(b.p + 8, 0); wr32(b.p + 12, MH_EXECUTE);
    wr32(b.p + 16, (uint32_t)(n + threads + nextra)); wr32(b.p + 20, sizeofcmds); wr32(b.p + 24, 1);
    uint8_t *c = b.p + 32;
    for (int i = 0; i < n; i++, c += 72) {
        wr32(c, LC_SEGMENT_64); wr32(c + 4, 72);
        strncpy((char *)c + 8, s[i].name, 16);
        wr64(c + S_VMADDR, s[i].vmaddr); wr64(c + S_VMSIZE, s[i].vmsize);
        wr64(c + S_FILEOFF, s[i].fileoff); wr64(c + S_FILESIZE, s[i].filesize);
        wr32(c + S_MAXPROT, s[i].prot); wr32(c + S_INITPROT, s[i].prot);
    }
    for (int t = 0; t < threads; t++, c += 288) {
        wr32(c, LC_UNIXTHREAD); wr32(c + 4, 288); wr32(c + 8, 6); wr32(c + 12, 68);
        wr64(c + T_PC, pc + 4 * (uint64_t)t);
    }
    for (int i = 0; i < nextra; i++) {
        wr32(c, 0x7f);
        wr32(c + 4, extra[i]);
        c += extra[i];
    }
    return b;
}

/* A fat file of the given thin files, aligned 16 KiB, entries copied from
 * each slice's own header. */
static struct blob write_fat(const struct blob *sl, int n, int fat64) {
    size_t at = 0x4000, total = at;
    for (int i = 0; i < n; i++) total = ((total + 0x3fff) & ~(size_t)0x3fff) + sl[i].n;
    struct blob b = { calloc(1, total), total };
    wbe32(b.p, fat64 ? FAT_MAGIC_64 : FAT_MAGIC);
    wbe32(b.p + 4, (uint32_t)n);
    uint8_t *e = b.p + 8;
    for (int i = 0; i < n; i++) {
        at = (at + 0x3fff) & ~(size_t)0x3fff;
        memcpy(b.p + at, sl[i].p, sl[i].n);
        wbe32(e, rd32(sl[i].p + 4)); wbe32(e + 4, rd32(sl[i].p + 8));
        if (fat64) { wbe64(e + 8, at); wbe64(e + 16, sl[i].n); wbe32(e + 24, 14); e += 32; }
        else { wbe32(e + 8, (uint32_t)at); wbe32(e + 12, (uint32_t)sl[i].n); wbe32(e + 16, 14); e += 20; }
        at += sl[i].n;
    }
    return b;
}

/* ---- the rules, checked again on an accepted image (independent code) ---- */
static int image_ok(const struct exec_image *img, size_t len, const char **why) {
    uint64_t total = 0;
    int has_entry = 0;
    if (img->nseg < 1 || img->nseg > MACHO_SEG_MAX) { *why = "nseg"; return 0; }
    if (strcmp(img->personality, "darwin") != 0) { *why = "personality"; return 0; }
    if (img->flags == 0) {
        /* static (M1): fixed, the personality's stack */
        if (img->align || img->slide || img->stack_size || img->stack_commit) { *why = "extras"; return 0; }
    } else {
        /* dynamic program (slid to MACHO_MAIN_SLIDE, a stack) or dyld (slide 0, no stack) */
        if (img->flags != IMG_RELOC || img->align != MACHO_PAGE || img->stack_commit) { *why = "reloc"; return 0; }
        if (img->slide != 0 && img->slide != MACHO_MAIN_SLIDE) { *why = "slide"; return 0; }
        if ((img->slide == 0) != (img->stack_size == 0)) { *why = "stack for dyld"; return 0; }
        if (img->stack_size % MACHO_PAGE || img->stack_size > EXEC_STACK_MAX) { *why = "stack size"; return 0; }
    }
    /* The kernel's own check (binfmt.c), which exec runs on every image,
     * where it lands and unslid. */
    if (exec_image_check(img, len, 0, 1) != EXEC_IMG_OK) { *why = "exec_image_check"; return 0; }
    if (exec_image_check(img, len, img->slide, 1) != EXEC_IMG_OK) { *why = "exec_image_check slid"; return 0; }
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        if (s->flags == SEG_RESERVE) {
            /* A reservation: no access, no file bytes, 16 KiB aligned, in range. */
            if (s->filesz || s->offset || s->maxflags || !s->memsz || s->vaddr % MACHO_PAGE || s->memsz % MACHO_PAGE ||
                s->vaddr > USER_IMAGE_TOP || s->memsz > USER_IMAGE_TOP - s->vaddr) {
                *why = "reservation"; return 0;
            }
            for (int j = 0; j < i; j++) {
                const struct exec_seg *t = &img->seg[j];
                if (s->vaddr < t->vaddr + t->memsz && t->vaddr < s->vaddr + s->memsz) { *why = "overlap"; return 0; }
            }
            continue;
        }
        if (s->flags & ~(unsigned)(SEG_R | SEG_W | SEG_X)) { *why = "flag bits"; return 0; }
        if (s->maxflags & ~(unsigned)(SEG_R | SEG_W | SEG_X) || s->flags & ~s->maxflags) { *why = "maxflags"; return 0; }
        if ((s->flags & SEG_W) && (s->flags & SEG_X)) { *why = "W+X"; return 0; }
        if (!s->flags) { *why = "no access mapped"; return 0; }
        if (s->filesz > s->memsz || s->offset > len || s->filesz > len - s->offset) { *why = "file range"; return 0; }
        if (s->vaddr % MACHO_PAGE || s->memsz % MACHO_PAGE || s->offset % MACHO_PAGE || !s->memsz) {
            *why = "alignment"; return 0;
        }
        if (s->vaddr < USER_MIN || s->vaddr > USER_IMAGE_TOP || s->memsz > USER_IMAGE_TOP - s->vaddr) {
            *why = "range"; return 0;
        }
        total += s->memsz;
        for (int j = 0; j < i; j++) {
            const struct exec_seg *t = &img->seg[j];
            if (s->vaddr < t->vaddr + t->memsz && t->vaddr < s->vaddr + s->memsz) { *why = "overlap"; return 0; }
        }
        if ((s->flags & SEG_X) && img->entry >= s->vaddr && img->entry < s->vaddr + s->memsz) has_entry = 1;
    }
    if (total > USER_IMAGE_MAX) { *why = "total size"; return 0; }
    if (!has_entry || img->entry % 4) { *why = "entry"; return 0; }
    return 1;
}

/* ---- tests ---- */
static void test_fixtures(void) {
    struct exec_image img;
    struct blob b = slurp("hello.macho");
    CHECK(load(b, &img) == 0);
    CHECK_STR(img.personality, "darwin");
    CHECK(img.nseg == 4);                         /* __PAGEZERO (reserved), __TEXT, __DATA, __LINKEDIT */
    CHECK(img.seg[0].vaddr == 0 && img.seg[0].memsz == 0x100000000ull && img.seg[0].flags == SEG_RESERVE &&
          img.seg[0].filesz == 0 && img.seg[0].maxflags == 0);
    CHECK(img.seg[1].vaddr == 0x100000000ull && img.seg[1].offset == 0 && img.seg[1].flags == (SEG_R | SEG_X) &&
          img.seg[1].maxflags == (SEG_R | SEG_X));
    CHECK(img.seg[2].vaddr == 0x100004000ull && img.seg[2].flags == (SEG_R | SEG_W));
    CHECK(img.seg[3].flags == SEG_R && img.seg[3].filesz < img.seg[3].memsz);
    CHECK(img.flags == 0 && img.align == 0 && img.slide == 0 && img.stack_size == 0 && img.stack_commit == 0);
    CHECK(img.entry > 0x100000000ull && img.entry < 0x100004000ull);
    CHECK(img.entry == rd64(b.p + find_cmd(b.p, LC_UNIXTHREAD, 0) + T_PC));
    const char *why = "";
    CHECK(image_ok(&img, b.n, &why));
    uint64_t entry = img.entry;

    /* Fat files: the arm64 slice, offsets from the start of the file. */
    struct blob f = slurp("hello-fat.macho");
    CHECK(load(f, &img) == 0);
    CHECK(img.entry == entry && img.nseg == 4 && img.seg[1].offset == 0x4000);
    CHECK(memcmp(f.p + img.seg[1].offset, b.p, 32) == 0);
    struct blob f64 = slurp("hello-fat64.macho");
    CHECK(load(f64, &img) == 0);
    CHECK(img.entry == entry && img.seg[1].offset == 0x4000);

    struct blob s = slurp("hello-signed.macho");
    CHECK(load(s, &img) == 0 && img.entry == entry);
    struct blob e = slurp("errors.macho");
    CHECK(load(e, &img) == 0 && img.nseg == 3);   /* no __DATA */
    CHECK(err(slurp("unknown.macho")) == 0);
    CHECK(err(slurp("gate.macho")) == 0);

    CHECK(err(slurp("intel.macho")) == -MACHO_E_INTEL);
    CHECK(err(slurp("hello-arm64e.macho")) == -MACHO_E_ARM64E);
    CHECK(err(slurp("intel-arm64e-fat.macho")) == -MACHO_E_ARM64E);
    free(b.p); free(f.p); free(f64.p); free(s.p); free(e.p);

    /* M2: an ordinary program built by Xcode (LC_MAIN, /usr/lib/dyld, PIE). */
    struct blob m = slurp("lcmain.macho");
    CHECK(load(m, &img) == 0);
    CHECK(img.flags == IMG_RELOC && img.align == MACHO_PAGE && img.slide == MACHO_MAIN_SLIDE);
    CHECK(img.stack_size == MACHO_STACK_DEFAULT && img.stack_commit == 0);
    CHECK(img.seg[0].flags == SEG_RESERVE && img.seg[1].vaddr == 0x100000000ull);
    size_t mc = find_cmd(m.p, LC_MAIN, 0);
    CHECK(mc && img.entry == 0x100000000ull + rd64(m.p + mc + 8));
    CHECK(image_ok(&img, m.n, &why));
    free(m.p);
}

static void test_probe(void) {
    struct blob h = slurp("hello.macho"), f = slurp("hello-fat.macho"), x = slurp("intel.macho");
    CHECK(macho_probe(h.p, 256) == 1);
    CHECK(macho_probe(f.p, 256) == 1);
    CHECK(macho_probe(x.p, 256) == 1);            /* so the loader can say "Intel" */
    CHECK(macho_probe(h.p, 3) == 0);
    CHECK(macho_probe(h.p, 7) == 0);
    CHECK(macho_probe(f.p, 8) == 0);              /* no room for the first entry */
    static const uint8_t java[] = { 0xca, 0xfe, 0xba, 0xbe, 0x00, 0x00, 0x00, 0x34, 0, 0, 0, 0,
                                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(macho_probe(java, sizeof java) == 0);
    static const uint8_t elf[] = { 0x7f, 'E', 'L', 'F', 2, 1, 1, 0, 0, 0, 0, 0 };
    CHECK(macho_probe(elf, sizeof elf) == 0);
    uint8_t ppc[32];
    memcpy(ppc, h.p, 32);
    wr32(ppc + 4, 0x01000012);                    /* PowerPC 64 */
    CHECK(macho_probe(ppc, 32) == 0);
    uint8_t fz[64];
    memcpy(fz, f.p, 64);
    wbe32(fz + 4, 0);                             /* no slices */
    CHECK(macho_probe(fz, 64) == 0);
    wbe32(fz + 4, 2);
    wbe32(fz + 8, 0x12345678);                    /* a CPU nobody uses */
    CHECK(macho_probe(fz, 64) == 0);
    free(h.p); free(f.p); free(x.p);
}

static void test_header(void) {
    struct blob h = slurp("hello.macho");
    struct blob c;
    c = dup_blob(h); wr32(c.p, MH_MAGIC); CHECK(err(c) == -MACHO_E_MAGIC);
    c = dup_blob(h); wr32(c.p + 12, 6); CHECK(err(c) == -MACHO_E_FILETYPE);      /* a dylib */
    c = dup_blob(h); wr32(c.p + 12, 1); CHECK(err(c) == -MACHO_E_FILETYPE);      /* an object */
    c = dup_blob(h); wr32(c.p + 4, CPU_TYPE_X86_64); CHECK(err(c) == -MACHO_E_INTEL);
    c = dup_blob(h); wr32(c.p + 8, 2); CHECK(err(c) == -MACHO_E_ARM64E);
    c = dup_blob(h); wr32(c.p + 8, 0x80000002u); CHECK(err(c) == -MACHO_E_ARM64E);
    c = dup_blob(h); wr32(c.p + 8, 5); CHECK(err(c) == -MACHO_E_SUBTYPE);
    c = dup_blob(h); wr32(c.p + 8, 1); CHECK(err(c) == 0);                       /* V8 */
    c = dup_blob(h); wr32(c.p + 4, 0x01000012); CHECK(err(c) == -MACHO_E_NO_ARM64);
    c = dup_blob(h); wr32(c.p + 24, rd32(c.p + 24) | MH_PIE); CHECK(err(c) == -MACHO_E_PIE);
    for (size_t n = 0; n < 32; n++) {
        struct exec_image img;
        CHECK(load_n(h.p, n, &img) == -MACHO_E_SHORT || n >= 4);
        CHECK(load_n(h.p, n, &img) < 0);
    }
    free(h.p);
}

static void test_commands(void) {
    struct blob h = slurp("hello.macho");
    struct blob c;
    size_t uuid = find_cmd(h.p, LC_UUID, 0), sv = find_cmd(h.p, LC_SOURCE_VERSION, 0);
    size_t th = find_cmd(h.p, LC_UNIXTHREAD, 0);
    CHECK(uuid && sv && th);
    c = dup_blob(h); wr32(c.p + 20, 0x10000); CHECK(err(c) == -MACHO_E_CMDS);
    c = dup_blob(h); wr32(c.p + 20, 0xffffffffu); CHECK(err(c) == -MACHO_E_CMDS);
    c = dup_blob(h); wr32(c.p + 16, rd32(c.p + 16) + 1); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + 16, rd32(c.p + 16) - 1); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + 16, 0); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + 20, rd32(c.p + 20) - 8); CHECK(err(c) == -MACHO_E_CMDSIZE);
    /* A file that ends right after its commands, claiming one command too
     * many: the header of the missing one would be past the end. */
    c = dup_blob(h); wr32(c.p + 16, rd32(c.p + 16) + 1); c.n = 32 + rd32(c.p + 20); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + uuid + 4, 0); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + uuid + 4, 20); CHECK(err(c) == -MACHO_E_CMDSIZE);  /* not a multiple of 8 */
    c = dup_blob(h); wr32(c.p + uuid + 4, 4); CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = dup_blob(h); wr32(c.p + uuid + 4, 0x10000); CHECK(err(c) == -MACHO_E_CMDSIZE);

    /* Unknown commands are skipped unless dyld must understand them. */
    c = dup_blob(h); wr32(c.p + uuid, 0x7f); CHECK(err(c) == 0);
    c = dup_blob(h); wr32(c.p + uuid, 0x8000007fu); CHECK(err(c) == -MACHO_E_REQ_DYLD);
    /* Commands that mean dyld. */
    static const uint32_t dyldish[] = { 0xc, 0x20, 0x22, 0x27, 0x80000022u, 0x80000034u, 0x80000033u,
                                        0x80000018u, 0x8000001fu, 0x80000023u, 0x8000001cu };
    for (size_t i = 0; i < sizeof dyldish / sizeof dyldish[0]; i++) {
        c = dup_blob(h); wr32(c.p + uuid, dyldish[i]); CHECK(err(c) == -MACHO_E_NEEDS_DYLD);
    }
    /* LC_LOAD_DYLINKER in a static program: the name must still be ours,
     * then it's a dynamic program without LC_MAIN. */
    c = dup_blob(h); wr32(c.p + uuid, LC_LOAD_DYLINKER); wr32(c.p + uuid + 8, 24); CHECK(err(c) == -MACHO_E_DYLD_NAME);
    c = dup_blob(h); wr32(c.p + uuid, LC_LOAD_DYLINKER); wr32(c.p + uuid + 8, 12); memcpy(c.p + uuid + 12, "/usr/lib/dyl", 12);
    CHECK(err(c) == -MACHO_E_DYLD_NAME);          /* no NUL inside the command */
    /* Obsolete commands (and a 32-bit LC_SEGMENT, which maps memory) are
     * refused, not skipped; so are the ones that say "I am a library/dyld". */
    static const uint32_t obsolete[] = { 0x1, 0x3, 0x6, 0x7, 0x8, 0x9, 0xa, 0x10 };
    for (size_t i = 0; i < sizeof obsolete / sizeof obsolete[0]; i++) {
        c = dup_blob(h); wr32(c.p + uuid, obsolete[i]); CHECK(err(c) == -MACHO_E_OBSOLETE);
    }
    c = dup_blob(h); wr32(c.p + uuid, 0xd); CHECK(err(c) == -MACHO_E_FILETYPE);           /* LC_ID_DYLIB */
    c = dup_blob(h); wr32(c.p + uuid, 0xf); CHECK(err(c) == -MACHO_E_FILETYPE);           /* LC_ID_DYLINKER */
    c = dup_blob(h); wr32(c.p + uuid, 0x80000028u); CHECK(err(c) == -MACHO_E_ENTRY_BOTH);  /* LC_MAIN */
    c = dup_blob(h); wr32(c.p + uuid, 0x4); CHECK(err(c) == -MACHO_E_THREAD);              /* LC_THREAD */
    c = dup_blob(h); wr32(c.p + th, 0x7e); CHECK(err(c) == -MACHO_E_NO_ENTRY);
    c = dup_blob(h); wr32(c.p + th + 8, 7); CHECK(err(c) == -MACHO_E_THREAD);
    c = dup_blob(h); wr32(c.p + th + 12, 67); CHECK(err(c) == -MACHO_E_THREAD);
    c = dup_blob(h); wr32(c.p + uuid, LC_UNIXTHREAD); CHECK(err(c) == -MACHO_E_THREAD);  /* 24 bytes */

    /* Platforms: macOS only, said at most once. */
    c = dup_blob(h); wr32(c.p + sv, 0x24); CHECK(err(c) == 0);                      /* VERSION_MIN_MACOSX */
    c = dup_blob(h); wr32(c.p + sv, 0x25); CHECK(err(c) == -MACHO_E_PLATFORM);      /* iOS */
    c = dup_blob(h); wr32(c.p + sv, 0x2f); CHECK(err(c) == -MACHO_E_PLATFORM);      /* tvOS */
    c = dup_blob(h); wr32(c.p + sv, 0x30); CHECK(err(c) == -MACHO_E_PLATFORM);      /* watchOS */
    c = dup_blob(h); wr32(c.p + sv, 0x24); wr32(c.p + uuid, 0x24); wr32(c.p + uuid + 4, 16);
    CHECK(err(c) == -MACHO_E_CMDSIZE);            /* 16 in a 24-byte slot: the sum no longer fits */
    c = dup_blob(h); wr32(c.p + sv, 0x24); wr32(c.p + uuid, 0x24); CHECK(err(c) == -MACHO_E_CMD_DUP);
    /* LC_BUILD_VERSION in the UUID's 24 bytes: platform at +8, ntools at +20 */
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 1); wr32(c.p + uuid + 20, 0); CHECK(err(c) == 0);
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 6); wr32(c.p + uuid + 20, 0);
    CHECK(err(c) == -MACHO_E_PLATFORM);           /* Mac Catalyst */
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 2); wr32(c.p + uuid + 20, 0);
    CHECK(err(c) == -MACHO_E_PLATFORM);           /* iOS */
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 1); wr32(c.p + uuid + 20, 1);
    CHECK(err(c) == -MACHO_E_CMDSIZE);            /* one tool needs 32 bytes */
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 1); wr32(c.p + uuid + 20, 0x20000000);
    CHECK(err(c) == -MACHO_E_CMDSIZE);            /* ntools * 8 wraps 32 bits */
    c = dup_blob(h); wr32(c.p + uuid, 0x32); wr32(c.p + uuid + 8, 1); wr32(c.p + uuid + 20, 0); wr32(c.p + sv, 0x24);
    CHECK(err(c) == -MACHO_E_CMD_DUP);

    /* Encryption: LC_ENCRYPTION_INFO_64 in the UUID's 24 bytes, cryptid at +16. */
    c = dup_blob(h); wr32(c.p + uuid, 0x2c); wr32(c.p + uuid + 16, 0); CHECK(err(c) == 0);
    c = dup_blob(h); wr32(c.p + uuid, 0x2c); wr32(c.p + uuid + 16, 1); CHECK(err(c) == -MACHO_E_ENCRYPTED);
    c = dup_blob(h); wr32(c.p + uuid, 0x21); wr32(c.p + uuid + 16, 1); CHECK(err(c) == -MACHO_E_ENCRYPTED);
    c = dup_blob(h); wr32(c.p + sv, 0x21); CHECK(err(c) == -MACHO_E_CMDSIZE);       /* 16 < 20 */

    /* The entry point. */
    size_t text = find_seg(h.p, "__TEXT"), le = find_seg(h.p, "__LINKEDIT");
    c = dup_blob(h); wr64(c.p + th + T_PC, rd64(c.p + le + S_VMADDR)); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(h); wr64(c.p + th + T_PC, rd64(c.p + th + T_PC) + 2); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(h); wr64(c.p + th + T_PC, 0); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(h); wr64(c.p + th + T_PC, rd64(c.p + text + S_VMADDR) + rd64(c.p + text + S_VMSIZE));
    CHECK(err(c) == -MACHO_E_ENTRY);              /* one past __TEXT: __DATA, not executable */
    c = dup_blob(h); wr64(c.p + th + T_PC, rd64(c.p + text + S_VMADDR) + rd64(c.p + text + S_VMSIZE) - 4);
    CHECK(err(c) == 0);                           /* __TEXT's last instruction */
    c = dup_blob(h); wr64(c.p + th + T_PC, ~0ull); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(h); wr32(c.p + text + S_INITPROT, 1); CHECK(err(c) == -MACHO_E_ENTRY);  /* text not executable */
    c = dup_blob(h); wr32(c.p + text + S_INITPROT, 4); wr32(c.p + text + S_MAXPROT, 4); CHECK(err(c) == -MACHO_E_TEXT);
    /* Other registers in the thread state are ignored. */
    c = dup_blob(h); wr64(c.p + th + 16, 0x1234); wr64(c.p + th + 16 + 31 * 8, 0x5678); CHECK(err(c) == 0);
    free(h.p);
}


/* M2: dynamic programs and our dyld, made by editing lcmain.macho (an
 * Xcode-built LC_MAIN program). */
static struct blob dyld_shaped(struct blob m) {
    struct blob d = dup_blob(m);
    wr32(d.p + 12, MH_DYLINKER);
    wr32(d.p + find_cmd(d.p, LC_LOAD_DYLINKER, 0), LC_ID_DYLINKER);
    for (size_t at; (at = find_cmd(d.p, LC_LOAD_DYLIB, 0));) wr32(d.p + at, 0x7f);   /* unknown: skipped */
    return d;
}

static void test_dynamic(void) {
    struct blob m = slurp("lcmain.macho"), c;
    struct exec_image img;
    const char *why = "";
    size_t dl = find_cmd(m.p, LC_LOAD_DYLINKER, 0), mc = find_cmd(m.p, LC_MAIN, 0), lib = find_cmd(m.p, LC_LOAD_DYLIB, 0);
    size_t uuid = find_cmd(m.p, LC_UUID, 0), text = find_seg(m.p, "__TEXT");
    CHECK(dl && mc && lib && uuid && text);
    uint32_t noff = rd32(m.p + dl + 8);
    CHECK(noff == 12 && memcmp(m.p + dl + noff, "/usr/lib/dyld", 14) == 0);

    c = dup_blob(m); wr32(c.p + 24, rd32(c.p + 24) & ~MH_PIE); CHECK(err(c) == -MACHO_E_NOT_PIE);
    c = dup_blob(m); c.p[dl + noff + 12] = 'e'; CHECK(err(c) == -MACHO_E_DYLD_NAME);      /* /usr/lib/dyle */
    c = dup_blob(m); c.p[dl + noff + 13] = 'x'; CHECK(err(c) == -MACHO_E_DYLD_NAME);      /* /usr/lib/dyldx */
    c = dup_blob(m); wr32(c.p + dl + 8, rd32(c.p + dl + 4)); CHECK(err(c) == -MACHO_E_DYLD_NAME);   /* offset at the end */
    c = dup_blob(m); wr32(c.p + dl + 8, 0xfffffff0u); CHECK(err(c) == -MACHO_E_DYLD_NAME);
    c = dup_blob(m); wr32(c.p + dl + 8, 4); CHECK(err(c) == -MACHO_E_DYLD_NAME);              /* inside the header */
    c = dup_blob(m); wr32(c.p + uuid, LC_LOAD_DYLINKER); CHECK(err(c) == -MACHO_E_CMD_DUP);
    c = dup_blob(m); wr32(c.p + mc, 0x7f); CHECK(err(c) == -MACHO_E_NO_ENTRY);              /* no LC_MAIN */
    c = dup_blob(m); wr32(c.p + dl, 0x7f); CHECK(err(c) == -MACHO_E_NEEDS_DYLD);            /* no dyld named */
    {
        /* LC_MAIN alone (no dyld, no libraries, no fixups): still "needs dyld" */
        size_t fx = find_cmd(m.p, 0x80000034u, 0), ex = find_cmd(m.p, 0x80000033u, 0);
        CHECK(fx && ex);
        c = dup_blob(m); wr32(c.p + dl, 0x7f); wr32(c.p + lib, 0x7f); wr32(c.p + fx, 0x7f); wr32(c.p + ex, 0x7f);
        CHECK(err(c) == -MACHO_E_NEEDS_DYLD);
    }
    c = dup_blob(m); wr32(c.p + uuid, LC_MAIN); CHECK(err(c) == -MACHO_E_CMD_DUP);
    c = dup_blob(m); wr32(c.p + uuid, LC_ID_DYLINKER); CHECK(err(c) == -MACHO_E_FILETYPE);  /* a program claiming to be dyld */
    c = dup_blob(m); wr32(c.p + uuid, 0xd); CHECK(err(c) == -MACHO_E_FILETYPE);             /* LC_ID_DYLIB */
    c = dup_blob(m); wr32(c.p + 12, 6); CHECK(err(c) == -MACHO_E_FILETYPE);                 /* MH_DYLIB */
    /* LC_MAIN's entry: an offset inside __TEXT, in its code. */
    uint64_t tsize = rd64(m.p + text + S_VMSIZE);
    c = dup_blob(m); wr64(c.p + mc + 8, tsize); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(m); wr64(c.p + mc + 8, ~0ull); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(m); wr64(c.p + mc + 8, rd64(c.p + mc + 8) + 2); CHECK(err(c) == -MACHO_E_ENTRY);
    c = dup_blob(m); wr64(c.p + mc + 8, tsize - 4); CHECK(err(c) == 0);
    c = dup_blob(m); wr32(c.p + mc + 4, 16); CHECK(err(c) < 0);
    /* The stack LC_MAIN asks for: never less than 8 MiB, rounded to 16 KiB,
     * at most EXEC_STACK_MAX. */
    c = dup_blob(m); wr64(c.p + mc + 16, 1); CHECK(load(c, &img) == 0 && img.stack_size == MACHO_STACK_DEFAULT);
    c = dup_blob(m); wr64(c.p + mc + 16, MACHO_STACK_DEFAULT); CHECK(load(c, &img) == 0 && img.stack_size == MACHO_STACK_DEFAULT);
    c = dup_blob(m); wr64(c.p + mc + 16, MACHO_STACK_DEFAULT + 1);
    CHECK(load(c, &img) == 0 && img.stack_size == MACHO_STACK_DEFAULT + MACHO_PAGE);
    c = dup_blob(m); wr64(c.p + mc + 16, EXEC_STACK_MAX); CHECK(load(c, &img) == 0 && img.stack_size == EXEC_STACK_MAX);
    CHECK(image_ok(&img, c.n, &why));
    c = dup_blob(m); wr64(c.p + mc + 16, EXEC_STACK_MAX + 1); CHECK(err(c) == -MACHO_E_STACK);
    c = dup_blob(m); wr64(c.p + mc + 16, ~0ull); CHECK(err(c) == -MACHO_E_STACK);

    /* Only __TEXT may hold the file's first bytes (the header): a second
     * segment at file offset 0 would make the header ambiguous. */
    {
        size_t dc = find_seg(m.p, "__DATA_CONST");
        CHECK(dc);
        c = dup_blob(m); wr64(c.p + dc + S_FILEOFF, 0); CHECK(err(c) == -MACHO_E_TEXT);
        c = dup_blob(m); wr64(c.p + dc + S_FILEOFF, 0); wr64(c.p + dc + S_FILESIZE, 0); CHECK(err(c) == 0);   /* zero-fill only */
    }

    /* Our dyld: MH_DYLINKER, LC_ID_DYLINKER, PIE, no libraries. */
    struct blob d = dyld_shaped(m);
    CHECK(load(d, &img) == 0);
    CHECK(img.flags == IMG_RELOC && img.align == MACHO_PAGE && img.slide == 0 && img.stack_size == 0);
    CHECK(img.entry == 0x100000000ull + rd64(d.p + mc + 8));
    CHECK(image_ok(&img, d.n, &why));
    c = dup_blob(d); wr32(c.p + 24, rd32(c.p + 24) & ~MH_PIE); CHECK(err(c) == -MACHO_E_NOT_PIE);
    c = dup_blob(d); wr32(c.p + lib, LC_LOAD_DYLIB); CHECK(err(c) == -MACHO_E_DYLD_FILE);     /* loads a library */
    c = dup_blob(d); wr32(c.p + lib, 0x80000018u); CHECK(err(c) == -MACHO_E_DYLD_FILE);       /* a weak one */
    c = dup_blob(d); wr32(c.p + dl, 0x7f); CHECK(err(c) == -MACHO_E_DYLD_FILE);               /* doesn't say it's dyld */
    c = dup_blob(m); wr32(c.p + 12, MH_DYLINKER); wr32(c.p + uuid, LC_ID_DYLINKER); wr32(c.p + lib, 0x7f);
    CHECK(err(c) == -MACHO_E_DYLD_FILE);          /* says it is dyld but asks for one too */
    c = dup_blob(d); wr32(c.p + uuid, LC_ID_DYLINKER); CHECK(err(c) == -MACHO_E_CMD_DUP);
    c = dup_blob(d); wr32(c.p + mc, 0x7f); CHECK(err(c) == -MACHO_E_NO_ENTRY);
    free(d.p);
    free(m.p);
}

static void test_segments(void) {
    struct blob h = slurp("hello.macho");
    struct blob c;
    size_t pz = find_seg(h.p, "__PAGEZERO"), text = find_seg(h.p, "__TEXT"), data = find_seg(h.p, "__DATA");
    size_t le = find_seg(h.p, "__LINKEDIT");
    CHECK(pz && text && data && le);
    uint64_t dva = rd64(h.p + data + S_VMADDR);
    c = dup_blob(h); wr32(c.p + data + S_INITPROT, 7); wr32(c.p + data + S_MAXPROT, 7); CHECK(err(c) == -MACHO_E_SEG_PROT);
    c = dup_blob(h); wr32(c.p + data + S_MAXPROT, 1); CHECK(err(c) == -MACHO_E_SEG_PROT);
    c = dup_blob(h); wr32(c.p + data + S_INITPROT, 0x13); wr32(c.p + data + S_MAXPROT, 0x13); CHECK(err(c) == -MACHO_E_SEG_PROT);
    c = dup_blob(h); wr32(c.p + data + S_MAXPROT, 7); CHECK(err(c) == 0);          /* maxprot may be wider */
    c = dup_blob(h); wr32(c.p + pz + S_FILESIZE, 0x4000); CHECK(err(c) == -MACHO_E_SEG_PROT);
    c = dup_blob(h); wr64(c.p + pz + S_VMSIZE, 0); CHECK(err(c) == 0);              /* no page zero at all */
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, dva + 0x1000); CHECK(err(c) == -MACHO_E_SEG_ALIGN);
    c = dup_blob(h); wr64(c.p + data + S_FILEOFF, rd64(c.p + data + S_FILEOFF) - 0x1000); CHECK(err(c) == -MACHO_E_SEG_ALIGN);
    /* A size ending inside a page owns the whole page: here it then
     * overlaps __LINKEDIT; at the end (__LINKEDIT's, as ld64.lld writes it)
     * it is rounded up. */
    c = dup_blob(h); wr64(c.p + data + S_VMSIZE, 0x4001); CHECK(err(c) == -MACHO_E_SEG_OVERLAP);
    {
        size_t le = find_seg(h.p, "__LINKEDIT");
        struct exec_image li;
        c = dup_blob(h); wr64(c.p + le + S_VMSIZE, rd64(c.p + le + S_FILESIZE));
        CHECK(load(c, &li) == 0 && li.seg[li.nseg - 1].memsz % MACHO_PAGE == 0 && li.seg[li.nseg - 1].memsz >= rd64(c.p + le + S_FILESIZE));
        c = dup_blob(h); wr64(c.p + le + S_VMSIZE, USER_IMAGE_TOP - rd64(c.p + le + S_VMADDR) - 1);
        CHECK(err(c) == -MACHO_E_SEG_BIG || err(c) == -MACHO_E_SEG_RANGE);
    }
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, 0x100000000ull); CHECK(err(c) == -MACHO_E_SEG_OVERLAP);
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, 0x80000000ull); CHECK(err(c) == -MACHO_E_SEG_OVERLAP);  /* in page zero */
    c = dup_blob(h); wr64(c.p + pz + S_VMSIZE, 0x100004000ull); CHECK(err(c) == -MACHO_E_SEG_OVERLAP);
    c = dup_blob(h); wr64(c.p + data + S_FILESIZE, 0x8000); CHECK(err(c) == -MACHO_E_SEG_FILE);   /* > vmsize */
    c = dup_blob(h); wr64(c.p + le + S_FILESIZE, rd64(c.p + le + S_FILESIZE) + 1); CHECK(err(c) == -MACHO_E_SEG_FILE);
    c = dup_blob(h); wr64(c.p + data + S_FILEOFF, 0xffffffffffffc000ull); CHECK(err(c) == -MACHO_E_SEG_FILE);
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, USER_IMAGE_TOP); CHECK(err(c) == -MACHO_E_SEG_RANGE);
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, 0xffffffffffffc000ull); CHECK(err(c) == -MACHO_E_SEG_RANGE);
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, USER_IMAGE_TOP - 0x4000); wr64(c.p + data + S_VMSIZE, 0x8000);
    CHECK(err(c) == -MACHO_E_SEG_RANGE);
    c = dup_blob(h); wr64(c.p + pz + S_VMADDR, 0x4000); wr64(c.p + pz + S_VMSIZE, 0x4000); CHECK(err(c) == 0);
    c = dup_blob(h); wr64(c.p + pz + S_VMADDR, USER_IMAGE_TOP); wr64(c.p + pz + S_VMSIZE, 0x4000);
    CHECK(err(c) == -MACHO_E_SEG_RANGE);          /* a reservation must be in range too */
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, 0x200000000ull); wr64(c.p + data + S_VMSIZE, USER_IMAGE_MAX);
    CHECK(err(c) == -MACHO_E_SEG_BIG);
    c = dup_blob(h); wr64(c.p + data + S_VMADDR, 0x200000000ull); wr64(c.p + data + S_VMSIZE, USER_IMAGE_MAX - 0x8000);
    CHECK(err(c) == 0);                           /* exactly 256 MiB in all */
    c = dup_blob(h); memcpy(c.p + data + 8, "__TEXT\0\0\0\0\0\0\0\0\0\0", 16); CHECK(err(c) == -MACHO_E_SEG_DUP);
    c = dup_blob(h); wr32(c.p + data + S_FLAGS, 0x8); CHECK(err(c) == -MACHO_E_PROTECTED);
    c = dup_blob(h); wr32(c.p + data + S_FLAGS, 0x10); CHECK(err(c) == 0);         /* SG_READ_ONLY is fine */
    c = dup_blob(h); wr32(c.p + data + S_NSECTS, 3); CHECK(err(c) == -MACHO_E_SEGSIZE);
    c = dup_blob(h); wr32(c.p + data + S_NSECTS, 0x40000000); CHECK(err(c) == -MACHO_E_SEGSIZE);  /* 80 * n wraps */
    /* 72 + 80 * n equal to the real cmdsize modulo 2^32: only 64-bit arithmetic sees it */
    c = dup_blob(h); wr32(c.p + data + S_NSECTS, rd32(h.p + data + S_NSECTS) + 0x10000000u); CHECK(err(c) == -MACHO_E_SEGSIZE);
    c = dup_blob(h); wr64(c.p + text + S_FILEOFF, 0x4000); CHECK(err(c) == -MACHO_E_TEXT);
    c = dup_blob(h); wr64(c.p + text + S_FILESIZE, 0x100); CHECK(err(c) == -MACHO_E_TEXT);  /* misses the commands */
    c = dup_blob(h); memcpy(c.p + text + 8, "__TEXX", 6); CHECK(err(c) == -MACHO_E_TEXT);
    c = dup_blob(h); wr64(c.p + data + S_VMSIZE, 0); wr64(c.p + data + S_FILESIZE, 0); CHECK(err(c) == 0);  /* empty: ignored */

    /* Counts: MACHO_SEG_MAX segment commands at most. */
    struct wseg s[MACHO_SEG_MAX + 2];
    char names[MACHO_SEG_MAX + 2][8];
    for (int n = 1; n <= MACHO_SEG_MAX + 1; n++) {
        for (int i = 0; i < n; i++) {
            snprintf(names[i], sizeof names[i], "__S%d", i);
            s[i] = (struct wseg){ names[i], 0x100000000ull + 0x4000ull * (uint64_t)i, 0x4000, 0x4000ull * (uint64_t)i,
                                  0x4000, i ? 1u : 5u };
        }
        s[0].name = "__TEXT";
        c = write_macho(s, n, 0x100000000ull + 0x1000);
        CHECK(err(c) == (n <= MACHO_SEG_MAX ? 0 : -MACHO_E_SEG_COUNT));
    }
    /* Two LC_UNIXTHREADs: which entry? Refused. */
    c = write_macho2(s, 2, 0x100000000ull + 0x1000, 2);
    CHECK(err(c) == -MACHO_E_CMD_DUP);
    /* A mapped segment below USER_MIN (the null guard) is refused; a
     * reservation there is what __PAGEZERO is. */
    struct wseg low[2] = { { "__TEXT", 0x100000000ull, 0x4000, 0, 0x4000, 5 }, { "__LOW", 0x4000, 0x4000, 0x4000, 0, 1 } };
    c = write_macho(low, 2, 0x100001000ull);
    CHECK(err(c) == -MACHO_E_SEG_RANGE);
    low[1].prot = 0;
    c = write_macho(low, 2, 0x100001000ull);
    CHECK(err(c) == 0);
    /* Command sizes must each be a multiple of 8, even when they add up. */
    static const uint32_t odd[] = { 12, 12 }, even[] = { 16, 8 };
    c = write_macho3(low, 1, 0x100001000ull, 1, odd, 2);
    CHECK(err(c) == -MACHO_E_CMDSIZE);
    c = write_macho3(low, 1, 0x100001000ull, 1, even, 2);
    CHECK(err(c) == 0);
    free(h.p);
}

static void test_signature(void) {
    struct blob h = slurp("hello-signed.macho");
    struct blob c;
    size_t sig = find_cmd(h.p, LC_CODE_SIGNATURE, 0), le = find_seg(h.p, "__LINKEDIT");
    CHECK(sig && le);
    uint32_t off = rd32(h.p + sig + 8), size = rd32(h.p + sig + 12);
    c = dup_blob(h); wr32(c.p + sig + 8, (uint32_t)rd64(h.p + le + S_FILEOFF) - 16); CHECK(err(c) == -MACHO_E_SIGNATURE);
    c = dup_blob(h); wr32(c.p + sig + 12, size + 1); CHECK(err(c) == -MACHO_E_SIGNATURE);
    /* __LINKEDIT shorter than the signature, the file not: still refused. */
    c = dup_blob(h); wr64(c.p + le + S_FILESIZE, rd64(h.p + le + S_FILESIZE) - 16); CHECK(err(c) == -MACHO_E_SIGNATURE);
    /* __LINKEDIT and the signature both claiming bytes past the end of the file. */
    c = dup_blob(h); wr64(c.p + le + S_FILESIZE, rd64(h.p + le + S_FILESIZE) + 16);
    wr32(c.p + sig + 12, size + 16); CHECK(err(c) == -MACHO_E_SEG_FILE);
    c = dup_blob(h); wr32(c.p + sig + 8, 0xfffffff0u); CHECK(err(c) == -MACHO_E_SIGNATURE);
    c = dup_blob(h); memcpy(c.p + le + 8, "__LINKEDIX", 10); CHECK(err(c) == -MACHO_E_SIGNATURE);
    c = dup_blob(h); wr32(c.p + sig + 4, 8); CHECK(err(c) == -MACHO_E_CMDSIZE);
    /* Its contents are never read: garbage there is fine. */
    c = dup_blob(h); memset(c.p + off, 0xa5, size); CHECK(err(c) == 0);
    free(h.p);
}

static void test_fat(void) {
    struct blob f = slurp("hello-fat.macho"), h = slurp("hello.macho"), x = slurp("intel.macho");
    struct blob c;
    /* entries: x86-64 first, then arm64 (offset 0x4000, align 14) */
    uint8_t *a = f.p + 8 + 20;
    CHECK(rbe32(a) == CPU_TYPE_ARM64 && rbe32(a + 8) == 0x4000);
    c = dup_blob(f); wbe32(c.p + 4, 0); CHECK(err(c) == -MACHO_E_FAT_COUNT);
    c = dup_blob(f); wbe32(c.p + 4, 17); CHECK(err(c) == -MACHO_E_FAT_COUNT);
    c = dup_blob(f); wbe32(c.p + 28 + 12, (uint32_t)f.n); CHECK(err(c) == -MACHO_E_FAT_BOUNDS);
    c = dup_blob(f); wbe32(c.p + 28 + 8, 0xffffff00u); CHECK(err(c) == -MACHO_E_FAT_BOUNDS);
    c = dup_blob(f); wbe32(c.p + 28 + 8, 0x3ffc); CHECK(err(c) == -MACHO_E_FAT_ALIGN);  /* in bounds, not aligned */
    c = dup_blob(f); wbe32(c.p + 28 + 16, 40); CHECK(err(c) == -MACHO_E_FAT_ALIGN);  /* 2^40: absurd */
    c = dup_blob(f); wbe32(c.p + 28 + 8, 0x2000); wbe32(c.p + 28 + 16, 12); CHECK(err(c) == -MACHO_E_FAT_OVERLAP);
    c = dup_blob(f); wbe32(c.p + 28 + 8, 0); CHECK(err(c) == -MACHO_E_FAT_OVERLAP);  /* on the table */
    c = dup_blob(f); wbe32(c.p + 28 + 4, 1); CHECK(err(c) == -MACHO_E_FAT_HEADER);
    c = dup_blob(f); wbe32(c.p + 28, CPU_TYPE_X86_64); CHECK(err(c) == -MACHO_E_FAT_HEADER);
    c = dup_blob(f); wbe32(c.p + 8 + 8, 0x4000); CHECK(err(c) == -MACHO_E_FAT_OVERLAP);  /* both at 0x4000 */
    c = dup_blob(f); wr32(c.p + 0x4000, 0); CHECK(err(c) == -MACHO_E_FAT_HEADER);       /* slice not Mach-O */
    c = dup_blob(f); wr32(c.p + 0x1000, 0); CHECK(err(c) == -MACHO_E_FAT_HEADER);       /* even the unused slice */
    c = dup_blob(f); c.n = 8 + 20; CHECK(err(c) == -MACHO_E_FAT_TABLE);
    /* The slice is all the arm64 code may read: one byte short is refused. */
    c = dup_blob(f); wbe32(c.p + 28 + 12, rbe32(c.p + 28 + 12) - 1); CHECK(err(c) == -MACHO_E_SEG_FILE);
    /* The arm64 slice must start on 16 KiB even when its entry allows less. */
    c.n = 0x1000 + h.n; c.p = calloc(1, c.n);
    wbe32(c.p, FAT_MAGIC); wbe32(c.p + 4, 1); wbe32(c.p + 8, CPU_TYPE_ARM64); wbe32(c.p + 16, 0x1000);
    wbe32(c.p + 20, (uint32_t)h.n); wbe32(c.p + 24, 12); memcpy(c.p + 0x1000, h.p, h.n);
    CHECK(err(c) == -MACHO_E_FAT_ALIGN);
    /* An error in the arm64 slice is that slice's error. */
    c = dup_blob(f); wr32(c.p + 0x4000 + 12, 6); CHECK(err(c) == -MACHO_E_FILETYPE);

    struct blob two[2] = { h, h };
    CHECK(err(write_fat(two, 2, 0)) == -MACHO_E_FAT_DUP);
    CHECK(err(write_fat(two, 1, 1)) == 0);
    struct blob only_x[1] = { x };
    CHECK(err(write_fat(only_x, 1, 0)) == -MACHO_E_INTEL);
    struct blob xh[2] = { x, h };
    struct exec_image img;
    c = write_fat(xh, 2, 1);
    CHECK(load(c, &img) == 0 && img.seg[1].offset == 0x8000);
    free(c.p);
    /* arm64 first, another slice after it: its size still bounds it. */
    struct blob hx[2] = { h, x };
    c = write_fat(hx, 2, 0);
    CHECK(load(c, &img) == 0 && img.seg[1].offset == 0x4000);
    const char *why = "";
    CHECK(image_ok(&img, 0x4000 + h.n, &why));     /* inside the slice, not just the file */
    wbe32(c.p + 8 + 12, (uint32_t)h.n - 1);       /* arm64 entry one byte short */
    CHECK(err(c) == -MACHO_E_SEG_FILE);
    struct blob sixteen[16];
    for (int i = 0; i < 16; i++) sixteen[i] = x;
    sixteen[15] = h;
    CHECK(err(write_fat(sixteen, 16, 0)) == 0);
    free(f.p); free(h.p); free(x.p);
}

/* Every prefix of a good file is refused (the last segment always reaches
 * the end), and never read past. */
static void test_truncation(void) {
    static const char *const names[] = { "hello.macho", "hello-fat.macho", "hello-fat64.macho", "hello-signed.macho" };
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
        struct blob b = slurp(names[k]);
        int all = 1;
        for (size_t n = 0; n < b.n; n++) {
            struct exec_image img;
            if (load_n(b.p, n, &img) == 0) all = 0;
        }
        CHECK(all);
        free(b.p);
    }
}

static void test_strings(void) {
    for (int i = 1; i < MACHO_E_COUNT; i++) {
        const char *a = macho_strerror(-i);
        CHECK(a && *a && strcmp(a, macho_strerror(i)) == 0);
        for (int j = 1; j < i; j++) CHECK(strcmp(a, macho_strerror(-j)) != 0);
    }
    CHECK(macho_strerror(-MACHO_E_COUNT) != 0);
    CHECK(macho_strerror(12345) != 0);
}

/* ---- the fuzzer ---- */
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void fuzz(long iters) {
    static const char *const names[] = { "hello.macho", "errors.macho", "hello-fat.macho", "hello-fat64.macho",
                                         "hello-signed.macho", "lcmain.macho", "intel-arm64e-fat.macho" };
    enum { NF = sizeof names / sizeof names[0], N = NF + 1 };
    struct blob seed[N];
    for (int i = 0; i < NF; i++) seed[i] = slurp(names[i]);
    seed[NF] = dyld_shaped(seed[5]);              /* M2: our dyld's shape */
    static const uint32_t vals[] = { 0, 1, 2, 4, 5, 6, 7, 8, 14, 16, 24, 68, 72, 80, 152, 288, 0x4000, 0x8000,
                                     0x7fffffff, 0x80000000u, 0xffffffffu, 0xfffffff8u, 0x19, 0x5, 0x80000028u,
                                     0x0100000cu, 0x01000007u, 0xcafebabeu, 0xfeedfacfu, 0x1d, 0x32, 0x2c };
    long accepted = 0, by_err[MACHO_E_COUNT] = { 0 };
    for (long it = 0; it < iters; it++) {
        struct blob s = seed[next() % N];
        size_t n = s.n;
        uint8_t *c = malloc(n);
        memcpy(c, s.p, n);
        int muts = 1 + (int)(next() % 6);
        for (int m = 0; m < muts && n; m++) {
            /* Mostly the headers: the first 1 KiB of the file or of the slice at 0x4000/0x8000. */
            size_t base = (next() & 1) && n > 0x4400 ? (next() & 1 ? 0x4000 : 0) : 0;
            size_t span = n - base < 1024 ? n - base : 1024;
            size_t at = base + (size_t)(next() % span);
            switch (next() % 5) {
            case 0: c[at] = (uint8_t)next(); break;
            case 1: c[at] ^= (uint8_t)(1u << (next() % 8)); break;
            case 2: if (at + 4 <= n) { size_t a4 = at & ~(size_t)3; uint32_t v = vals[next() % (sizeof vals / 4)];
                        if (next() & 1) wbe32(c + a4, v); else wr32(c + a4, v); } break;
            case 3: if (at + 8 <= n) wr64(c + (at & ~(size_t)7), (uint64_t)vals[next() % (sizeof vals / 4)] << (next() % 2 * 32)); break;
            case 4: n = (size_t)(next() % (n + 1)); break;
            }
        }
        uint8_t *exact = malloc(n ? n : 1);
        memcpy(exact, c, n);
        free(c);
        struct exec_image img;
        memset(&img, 0xcc, sizeof img);
        int r = macho_load(exact, n, &img);
        (void)macho_probe(exact, n < BINFMT_PROBE_BYTES ? n : BINFMT_PROBE_BYTES);
        if (r == 0) {
            accepted++;
            const char *why = "";
            if (!image_ok(&img, n, &why)) {
                check_failures++;
                fprintf(stderr, "fuzz %ld: accepted an image that breaks the rules (%s)\n", it, why);
            }
            if (!macho_probe(exact, n < BINFMT_PROBE_BYTES ? n : BINFMT_PROBE_BYTES)) {
                check_failures++;
                fprintf(stderr, "fuzz %ld: load accepts what probe refuses\n", it);
            }
        } else if (r > -MACHO_E_COUNT && r < 0) {
            by_err[-r]++;
        } else {
            check_failures++;
            fprintf(stderr, "fuzz %ld: bad return %d\n", it, r);
        }
        free(exact);
    }
    check_count++;
    printf("test_macho: fuzz %ld inputs, %ld accepted;", iters, accepted);
    int kinds = 0;
    for (int i = 1; i < MACHO_E_COUNT; i++) kinds += by_err[i] != 0;
    printf(" %d of %d refusal kinds seen (not:", kinds, MACHO_E_COUNT - 1);
    for (int i = 1; i < MACHO_E_COUNT; i++)
        if (!by_err[i]) printf(" %s;", macho_strerror(i));
    printf(")\n");
    for (int i = 0; i < N; i++) free(seed[i].p);
}

/* --show FILE...: one line per file for the oracle script. */
static int show(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("unreadable\n"); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc(n ? (size_t)n : 1);
    if (fread(p, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);
    struct exec_image img;
    int r = macho_load(p, (size_t)n, &img);
    if (r) {
        printf("refused %d %s\n", -r, macho_strerror(r));
    } else {
        printf("accepted entry=0x%llx", (unsigned long long)img.entry);
        for (int i = 0; i < img.nseg; i++)
            printf(" seg=0x%llx,0x%llx,0x%llx,0x%llx,%u", (unsigned long long)img.seg[i].vaddr,
                   (unsigned long long)img.seg[i].memsz, (unsigned long long)img.seg[i].offset,
                   (unsigned long long)img.seg[i].filesz, img.seg[i].flags);
        printf("\n");
    }
    free(p);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "--show") == 0) {
        int bad = 0;
        for (int i = 2; i < argc; i++) bad |= show(argv[i]);
        return bad;
    }
    test_fixtures();
    test_probe();
    test_header();
    test_commands();
    test_dynamic();
    test_segments();
    test_signature();
    test_fat();
    test_truncation();
    test_strings();
    const char *e = getenv("MACHO_FUZZ");
    fuzz(e ? atol(e) : 300000);
    CHECK_DONE("test_macho");
}
