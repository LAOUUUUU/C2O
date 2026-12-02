/* Host tests for c2o-dyld's chained-fixup walker and export-trie reader
 * (packs/mac/dyld/fixups.c, Mac track M2):
 *   - hand-made chains for every edge: both pointer formats, high8, bind
 *     addends, chains across a page, every refusal;
 *   - real files (Xcode-built fixtures, our dyld, our libSystem, the
 *     SDK-free program) fixed up at several slides and compared with
 *     llvm-objdump's reading of the same files (ORACLE dir, made by
 *     mk/mac.mk): every fixup where llvm-objdump says, with the value it
 *     implies, and no other byte changed;
 *   - export tries against llvm-objdump --exports-trie, hand-made tries;
 *   - a mutation fuzz of blobs, chains and tries under ASan/UBSan (every
 *     buffer exactly its size).
 * Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "fixups.h"

#ifndef ORACLE
#define ORACLE "build/mac/oracle"
#endif

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint64_t rd64(const uint8_t *p) { return cf_rd64(p); }

static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* ---- a small image to chain through: two segments, the second 2 pages ---- */
#define BASE 0x100000000ull
struct fake {
    uint8_t *text, *data;          /* exact-size buffers */
    struct cf_seg seg[3];
    uint8_t blob[4096];
    size_t blob_len;
    struct cf_image im;
};

/* Blob: header, starts_in_image (3 segments: none, text none, data), the
 * data segment's starts (2 pages of 16 KiB), imports, symbols. */
static void fake_init(struct fake *f, uint16_t fmt, uint16_t page0, uint16_t page1, int ifmt) {
    memset(f, 0, sizeof *f);
    f->text = calloc(1, 0x4000);
    f->data = calloc(1, 0x8000);
    f->seg[0] = (struct cf_seg){ 0, 0, 0, 0 };                          /* __PAGEZERO, empty */
    f->seg[1] = (struct cf_seg){ BASE, 0x4000, f->text, 0 };
    f->seg[2] = (struct cf_seg){ BASE + 0x4000, 0x8000, f->data, 1 };
    uint8_t *b = f->blob;
    uint32_t starts = 28, ss = 28 + 4 + 12, imports = ss + 26, esz = ifmt == 1 ? 4 : ifmt == 2 ? 8 : 16;
    uint32_t symbols = imports + 3 * esz;
    wr32(b + 0, 0);
    wr32(b + 4, starts);
    wr32(b + 8, imports);
    wr32(b + 12, symbols);
    wr32(b + 16, 3);
    wr32(b + 20, (uint32_t)ifmt);
    wr32(b + 24, 0);
    wr32(b + starts, 3);
    wr32(b + starts + 4, 0);
    wr32(b + starts + 8, 0);
    wr32(b + starts + 12, ss - starts);
    wr32(b + ss, 26);
    wr16(b + ss + 4, 0x4000);
    wr16(b + ss + 6, fmt);
    wr64(b + ss + 8, 0x4000);
    wr32(b + ss + 16, 0);
    wr16(b + ss + 20, 2);
    wr16(b + ss + 22, page0);
    wr16(b + ss + 24, page1);
    static const char names[] = "\0_one\0_two\0_three";
    uint32_t noff[3] = { 1, 6, 11 };
    for (int i = 0; i < 3; i++) {
        uint8_t *e = b + imports + i * esz;
        if (ifmt == 3) {
            wr64(e, (uint64_t)1 | (uint64_t)noff[i] << 32);
            wr64(e + 8, (uint64_t)(i * 100));
        } else {
            wr32(e, 1u | noff[i] << 9);
            if (ifmt == 2) wr32(e + 4, (uint32_t)(-i));
        }
    }
    memcpy(b + symbols, names, sizeof names);
    f->blob_len = symbols + sizeof names;
    f->im = (struct cf_image){ f->blob, f->blob_len, f->seg, 3, BASE, 0, 0, 0 };
}
static void fake_free(struct fake *f) { free(f->text); free(f->data); }
static int *seen_count;
static uint8_t *seen_at_g[4];
static uint32_t seen_ord_g[4];
void seen(void *ctx, uint8_t *at, uint32_t ord);
void seen(void *ctx, uint8_t *at, uint32_t ord) {
    seen_count = ctx;
    if (*seen_count < 4) {
        seen_at_g[*seen_count] = at;
        seen_ord_g[*seen_count] = ord;
    }
    (*seen_count)++;
}
static uint64_t rebase(uint64_t target, uint64_t high8, uint64_t next) {
    return target | high8 << 36 | next << 51;
}
static uint64_t bind(uint32_t ord, uint64_t addend, uint64_t next) { return ord | addend << 24 | next << 51 | 1ull << 63; }
static int walk(struct fake *f, uint64_t *done) {
    static const uint64_t vals[3] = { 0x7000000000ull, 0x7000001000ull, 0x7000002000ull };
    return cf_walk(&f->im, vals, 3, done);
}

static void test_hand(void) {
    struct fake f;
    uint64_t done;
    /* format 2: three rebases chained 8 bytes apart, high8 after the slide */
    fake_init(&f, CF_PTR_64, 0x10, 0xffff, 1);
    wr64(f.data + 0x10, rebase(BASE + 0x100, 0, 2));
    wr64(f.data + 0x18, rebase(BASE + 0x4000, 0xab, 2));
    wr64(f.data + 0x20, rebase(BASE + 0xc000, 0, 0));      /* one past the end */
    f.im.slide = 0x5000000;
    CHECK(walk(&f, &done) == 0 && done == 3);
    CHECK(rd64(f.data + 0x10) == BASE + 0x100 + 0x5000000);
    CHECK(rd64(f.data + 0x18) == ((BASE + 0x4000 + 0x5000000) | 0xabull << 56));
    CHECK(rd64(f.data + 0x20) == BASE + 0xc000 + 0x5000000);
    fake_free(&f);

    /* format 6: offsets from the header; a chain on each page; binds */
    fake_init(&f, CF_PTR_64_OFFSET, 0, 0x3ff8, 1);
    wr64(f.data + 0, rebase(0x40, 0x12, 2));
    wr64(f.data + 8, bind(2, 255, 3));
    wr64(f.data + 20, bind(0, 0, 0));                        /* 4-byte stride: not 8-aligned is fine */
    wr64(f.data + 0x7ff8, rebase(0x4000, 0, 0));
    f.im.slide = 0x10000;
    CHECK(walk(&f, &done) == 0 && done == 4);
    CHECK(rd64(f.data + 0) == ((0x12ull << 56) | 0x40) + BASE + 0x10000);   /* high8 before the slide */
    CHECK(rd64(f.data + 8) == 0x7000002000ull + 255);
    CHECK(rd64(f.data + 20) == 0x7000000000ull);
    CHECK(rd64(f.data + 0x7ff8) == BASE + 0x4000 + 0x10000);
    CHECK(rd64(f.data + 0x7ff0) == 0);                        /* nothing else written */
    fake_free(&f);

    /* every bind is reported with its location and ordinal (dyld's
     * missing-symbol check), rebases aren't */
    {
        static int nseen;
        fake_init(&f, CF_PTR_64, 0, 0xffff, 1);
        wr64(f.data + 0, bind(1, 0, 2));
        wr64(f.data + 8, rebase(BASE, 0, 2));
        wr64(f.data + 16, bind(2, 7, 0));
        nseen = 0;
        f.im.bind_seen = 0;
        f.im.ctx = &nseen;
        f.im.bind_seen = seen;
        CHECK(walk(&f, &done) == 0 && done == 3 && nseen == 2);
        CHECK(seen_at_g[0] == f.data && seen_ord_g[0] == 1 && seen_at_g[1] == f.data + 16 && seen_ord_g[1] == 2);
        fake_free(&f);
    }
    /* 4 KiB pages (page_size 0x1000): page 1 starts at 0x1000 */
    fake_init(&f, CF_PTR_64, 0xffff, 0x10, 1);
    wr16(f.blob + 48, 0x1000);
    wr64(f.data + 0x1010, rebase(BASE + 8, 0, 0));
    f.im.slide = 0x4000;
    CHECK(walk(&f, &done) == 0 && done == 1 && rd64(f.data + 0x1010) == BASE + 8 + 0x4000);
    fake_free(&f);

    /* format 6 rebase alone with high8 */
    fake_init(&f, CF_PTR_64_OFFSET, 8, 0xffff, 1);
    wr64(f.data + 8, rebase(0x3ff0, 0x80, 0));
    f.im.slide = 0x4000;
    CHECK(walk(&f, &done) == 0 && done == 1 && rd64(f.data + 8) == ((0x80ull << 56) | 0x3ff0) + BASE + 0x4000);
    fake_free(&f);

    /* refusals */
    struct { uint16_t fmt, p0; uint64_t at, v; int err; int writable; } bad[] = {
        { 2, 0x10, 0x10, rebase(0x200000000ull, 0, 0), CF_E_TARGET, 1 },     /* outside every segment */
        { 2, 0x10, 0x10, rebase(BASE + 0xc001, 0, 0), CF_E_TARGET, 1 },      /* past the end */
        { 6, 0x10, 0x10, rebase(0xc001, 0, 0), CF_E_TARGET, 1 },
        { 6, 0x10, 0x10, rebase(0xfffffffffull, 0, 0), CF_E_TARGET, 1 },
        { 2, 0x10, 0x10, rebase(BASE, 0, 0) | 1ull << 44, CF_E_RESERVED, 1 },
        { 2, 0x10, 0x10, bind(0, 0, 0) | 1ull << 40, CF_E_RESERVED, 1 },
        { 2, 0x10, 0x10, bind(0, 0, 0) | 1ull << 32, CF_E_RESERVED, 1 },     /* the lowest reserved bit */
        { 2, 0x10, 0x10, bind(0, 0, 0) | 1ull << 50, CF_E_RESERVED, 1 },     /* the highest */
        { 2, 0x10, 0x10, bind(3, 0, 0), CF_E_ORDINAL, 1 },
        { 2, 0x10, 0x10, bind(0xffffff, 0, 0), CF_E_ORDINAL, 1 },
        { 2, 0x3ffc, 0x3ffc, rebase(BASE, 0, 0), CF_E_LOCATION, 1 },        /* straddles the page */
        { 2, 0x3ff0, 0x3ff0, rebase(BASE, 0, 4), CF_E_LOCATION, 1 },        /* next leaves the page */
        { 2, 0x3ff0, 0x3ff0, rebase(BASE, 0, 0xfff), CF_E_LOCATION, 1 },
        { 2, 0x10, 0x10, rebase(BASE, 0, 0), CF_E_LOCATION, 0 },            /* read-only segment */
        { 1, 0x10, 0x10, rebase(BASE, 0, 0), CF_E_FORMAT, 1 },              /* arm64e */
        { 9, 0x10, 0x10, rebase(BASE, 0, 0), CF_E_FORMAT, 1 },
        { 3, 0x10, 0x10, rebase(BASE, 0, 0), CF_E_FORMAT, 1 },
        { 2, 0x8010, 0x10, rebase(BASE, 0, 0), CF_E_PAGE, 1 },              /* MULTI: 32-bit formats only */
        { 2, 0x4000, 0x10, rebase(BASE, 0, 0), CF_E_PAGE, 1 },
        { 2, 0x12, 0x10, rebase(BASE, 0, 0), CF_E_PAGE, 1 },                /* not 4-aligned */
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fake_init(&f, bad[i].fmt, bad[i].p0, 0xffff, 1);
        f.seg[2].writable = bad[i].writable;
        if (bad[i].at + 8 <= 0x8000) wr64(f.data + bad[i].at, bad[i].v);
        int r = walk(&f, &done);
        if (r != -bad[i].err) fprintf(stderr, "hand refusal %zu: got %d, want %d\n", i, r, -bad[i].err);
        CHECK(r == -bad[i].err);
        fake_free(&f);
    }
    /* no binds allowed (dyld's own fixups) */
    fake_init(&f, 2, 0x10, 0xffff, 1);
    wr64(f.data + 0x10, bind(0, 0, 0));
    CHECK(cf_walk(&f.im, 0, 0, &done) == -CF_E_NO_BINDS);
    fake_free(&f);
    /* header and table refusals */
    struct { size_t at; int width; uint64_t v; int err; } hb[] = {
        { 0, 4, 1, CF_E_HEADER },                  /* version */
        { 4, 4, 3, CF_E_HEADER },                  /* starts inside the header */
        { 4, 4, 0xffffff, CF_E_HEADER },
        { 24, 4, 1, CF_E_SYMBOLS_FORMAT },
        { 20, 4, 4, CF_E_IMPORTS },
        { 20, 4, 0, CF_E_IMPORTS },
        { 16, 4, 0x40000000, CF_E_IMPORTS },       /* count * size past the blob */
        { 8, 4, 0xfffffff0, CF_E_IMPORTS },
        { 12, 4, 0xfffffff0, CF_E_IMPORTS },
        { 28, 4, 2, CF_E_SEG_COUNT },
        { 28, 4, 0xffffffff, CF_E_SEG_COUNT },
        { 40, 4, 0xfff0, CF_E_STARTS },            /* data's starts outside */
        { 44, 4, 4, CF_E_STARTS },                 /* size too small for its pages */
        { 52, 8, 0x8000, CF_E_STARTS },            /* segment_offset disagrees */
        { 48, 2, 0x2000, CF_E_PAGE },              /* page size */
        { 64, 2, 9, CF_E_STARTS },                 /* more pages than its size holds */
    };
    for (size_t i = 0; i < sizeof hb / sizeof hb[0]; i++) {
        fake_init(&f, 2, 0x10, 0xffff, 1);
        wr64(f.data + 0x10, rebase(BASE, 0, 0));
        if (hb[i].width == 4) wr32(f.blob + hb[i].at, (uint32_t)hb[i].v);
        else if (hb[i].width == 2) wr16(f.blob + hb[i].at, (uint16_t)hb[i].v);
        else wr64(f.blob + hb[i].at, hb[i].v);
        int r = walk(&f, &done);
        if (r != -hb[i].err) fprintf(stderr, "header refusal %zu: got %d, want %d\n", i, r, -hb[i].err);
        CHECK(r == -hb[i].err);
        fake_free(&f);
    }
    /* pages past the segment's end (size grown to hold them) */
    fake_init(&f, 2, 0x10, 0xffff, 1);
    wr32(f.blob + 44, 40);
    wr16(f.blob + 64, 3);
    CHECK(walk(&f, &done) == -CF_E_PAGE);
    fake_free(&f);
    fake_init(&f, 2, 0x10, 0xffff, 1);
    f.im.blob_size = 27;
    uint32_t n;
    CHECK(cf_check(&f.im, &n) == -CF_E_HEADER);
    fake_free(&f);

    /* imports: the three formats, ordinals, names */
    for (int ifmt = 1; ifmt <= 3; ifmt++) {
        fake_init(&f, 2, 0x10, 0xffff, ifmt);
        struct cf_import imp;
        CHECK(cf_check(&f.im, &n) == 0 && n == 3);
        CHECK(cf_import(&f.im, 1, &imp) == 0 && imp.ordinal == 1 && !imp.weak && !strcmp(imp.name, "_two"));
        CHECK(imp.addend == (ifmt == 3 ? 100 : ifmt == 2 ? -1 : 0));
        CHECK(cf_import(&f.im, 3, &imp) == -CF_E_ORDINAL);
        uint32_t imports = cf_rd32(f.blob + 8), esz = ifmt == 1 ? 4 : ifmt == 2 ? 8 : 16;
        uint8_t *e = f.blob + imports;
        if (ifmt == 3) {
            wr64(e, 0xffffull | 1ull << 16 | (uint64_t)6 << 32); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -1 && imp.weak);
            wr64(e, 0xfff1ull | (uint64_t)6 << 32); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -15);
            wr64(e, 0xfff0ull | (uint64_t)6 << 32); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == 0xfff0);
            wr64(e, (uint64_t)0x7fffffff << 32); CHECK(cf_import(&f.im, 0, &imp) == -CF_E_NAME);
        } else {
            wr32(e, 0xffu | 1u << 8 | 6u << 9); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -1 && imp.weak);
            wr32(e, 0xfeu | 6u << 9); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -2);
            wr32(e, 0xfdu | 6u << 9); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -3);
            wr32(e, 0xf1u | 6u << 9); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == -15);
            wr32(e, 0xf0u | 6u << 9); CHECK(cf_import(&f.im, 0, &imp) == 0 && imp.ordinal == 240);
            wr32(e, 1u | 0x7fffffu << 9); CHECK(cf_import(&f.im, 0, &imp) == -CF_E_NAME);
        }
        /* a name whose NUL is past the end of the blob */
        f.im.blob_size = f.blob_len - 1;
        CHECK(cf_import(&f.im, 2, &imp) == -CF_E_NAME);
        (void)esz;
        fake_free(&f);
    }
}

/* ---- export tries ---- */
static size_t uleb_put(uint8_t *p, uint64_t v) {
    size_t n = 0;
    do {
        uint8_t c = v & 0x7f;
        v >>= 7;
        p[n++] = c | (v ? 0x80 : 0);
    } while (v);
    return n;
}

static void test_trie_hand(void) {
    /* root: no export, children "_a" -> A, "_b" -> B
     * A: export _a (regular 0x100), child "b" -> AB (export _ab: re-export ordinal 2 "_x")
     * B: export _b (stub 0x200, resolver 0x300), child "s" -> BS (absolute 0x1234) */
    uint8_t t[256];
    size_t A, AB, B, BS, p = 0;
    t[p++] = 0;                         /* root terminal size */
    t[p++] = 2;
    memcpy(t + p, "_a", 3); p += 3; size_t fixA = p; t[p++] = 0;
    memcpy(t + p, "_b", 3); p += 3; size_t fixB = p; t[p++] = 0;
    A = p;
    { uint8_t term[8]; size_t k = 0; k += uleb_put(term + k, 0); k += uleb_put(term + k, 0x100);
      t[p++] = (uint8_t)k; memcpy(t + p, term, k); p += k; }
    t[p++] = 1; memcpy(t + p, "b", 2); p += 2; size_t fixAB = p; t[p++] = 0;
    AB = p;
    { uint8_t term[16]; size_t k = 0; k += uleb_put(term + k, TRIE_REEXPORT); k += uleb_put(term + k, 2);
      memcpy(term + k, "_x", 3); k += 3; t[p++] = (uint8_t)k; memcpy(t + p, term, k); p += k; }
    t[p++] = 0;
    B = p;
    { uint8_t term[16]; size_t k = 0; k += uleb_put(term + k, TRIE_STUB_AND_RESOLVER); k += uleb_put(term + k, 0x200);
      k += uleb_put(term + k, 0x300); t[p++] = (uint8_t)k; memcpy(t + p, term, k); p += k; }
    t[p++] = 1; memcpy(t + p, "s", 2); p += 2; size_t fixBS = p; t[p++] = 0;
    BS = p;
    { uint8_t term[16]; size_t k = 0; k += uleb_put(term + k, TRIE_KIND_ABSOLUTE); k += uleb_put(term + k, 0x1234);
      t[p++] = (uint8_t)k; memcpy(t + p, term, k); p += k; }
    t[p++] = 0;
    t[fixA] = (uint8_t)A; t[fixB] = (uint8_t)B; t[fixAB] = (uint8_t)AB; t[fixBS] = (uint8_t)BS;
    size_t n = p;
    uint8_t *tt = malloc(n);
    memcpy(tt, t, n);
    struct trie_export e;
    CHECK(trie_find(tt, n, "_a", &e) == 1 && e.flags == 0 && e.value == 0x100);
    CHECK(trie_find(tt, n, "_ab", &e) == 1 && e.flags == TRIE_REEXPORT && e.value == 2 && !strcmp(e.reexport_name, "_x"));
    CHECK(trie_find(tt, n, "_b", &e) == 1 && e.flags == TRIE_STUB_AND_RESOLVER && e.value == 0x200 && e.other == 0x300);
    CHECK(trie_find(tt, n, "_bs", &e) == 1 && (e.flags & TRIE_KIND_MASK) == TRIE_KIND_ABSOLUTE && e.value == 0x1234);
    CHECK(trie_find(tt, n, "", &e) == 0);
    CHECK(trie_find(tt, n, "_", &e) == 0);
    CHECK(trie_find(tt, n, "_c", &e) == 0);
    CHECK(trie_find(tt, n, "_abc", &e) == 0);
    CHECK(trie_find(tt, n, "_bsx", &e) == 0);
    CHECK(trie_find(tt, 0, "_a", &e) == 0);
    /* malformed: a loop back to the root, a child at 0, a label without NUL, a huge uleb */
    t[fixBS] = 0;
    memcpy(tt, t, n);
    CHECK(trie_find(tt, n, "_bs", &e) == -1);
    t[fixBS] = (uint8_t)B;                       /* B -> "s" -> B -> ...: a loop the step limit stops */
    memcpy(tt, t, n);
    char longname[600] = "_b";
    for (int i = 2; i < 598; i++) longname[i] = 's';
    longname[598] = 0;
    CHECK(trie_find(tt, n, longname, &e) == -1);
    t[fixBS] = (uint8_t)BS;
    free(tt);
    tt = malloc(5);
    memcpy(tt, "\x00\x01_a\x01", 5);             /* label NUL missing inside the trie */
    CHECK(trie_find(tt, 4, "_a", &e) == -1);
    free(tt);
    /* flags as a uleb whose 10th byte carries a bit past 64 (the low 63
     * bits 0, so it would read as a plain export if accepted) */
    uint8_t huge[12] = { 0x0b, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x02, 0 };
    tt = malloc(12);
    memcpy(tt, huge, 12);
    CHECK(trie_find(tt, 12, "", &e) == -1);
    huge[10] = 0x01;                              /* bit 63 itself is fine */
    memcpy(tt, huge, 12);
    CHECK(trie_find(tt, 12, "", &e) == 1 && e.flags == 1ull << 63);
    free(tt);
    /* an empty label is never followed (it would make no progress): the
     * root's only edge is empty and leads to a node with "_q" under it */
    uint8_t el[] = { 0x00, 0x01, 0x00, 0x04,                  /* root: one child, label "" -> 4 */
                     0x00, 0x01, '_', 'q', 0x00, 0x0a,        /* 4: one child, "_q" -> 10 */
                     0x02, 0x00, 0x10, 0x00 };                /* 10: export, value 0x10 */
    tt = malloc(sizeof el);
    memcpy(tt, el, sizeof el);
    CHECK(trie_find(tt, sizeof el, "_q", &e) == 0);
    CHECK(trie_find(tt, sizeof el, "", &e) == 0);
    free(tt);
    /* a re-export whose name has no NUL inside its terminal */
    /* root: no export, one child "_r" at 6; node 6: a 4-byte terminal
     * (flags, ordinal 1, "ab"), the NUL just after it */
    uint8_t rx[] = { 0x00, 0x01, '_', 'r', 0x00, 0x06, 0x04, TRIE_REEXPORT, 0x01, 'a', 'b', 0x00 };
    tt = malloc(sizeof rx);
    memcpy(tt, rx, sizeof rx);
    CHECK(trie_find(tt, sizeof rx, "_r", &e) == -1);
    rx[6] = 0x05;                                 /* terminal now covers the NUL */
    memcpy(tt, rx, sizeof rx);
    CHECK(trie_find(tt, sizeof rx, "_r", &e) == 1 && !strcmp(e.reexport_name, "ab"));
    free(tt);
}

/* ---- real files against llvm-objdump ---- */
struct file {
    uint8_t *p;
    size_t n;
    struct cf_seg seg[CF_SEG_MAX];
    uint64_t fo[CF_SEG_MAX], fs[CF_SEG_MAX];
    char name[CF_SEG_MAX][17];
    uint32_t nseg;
    uint64_t base;
    uint32_t fix_off, fix_size, trie_off, trie_size;
};

static int load_file(const char *path, struct file *f) {
    memset(f, 0, sizeof *f);
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    f->n = (size_t)ftell(fp);
    fseek(fp, 0, SEEK_SET);
    f->p = malloc(f->n);
    if (fread(f->p, 1, f->n, fp) != f->n) return -1;
    fclose(fp);
    uint32_t ncmds = cf_rd32(f->p + 16);
    const uint8_t *c = f->p + 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        uint32_t cmd = cf_rd32(c), size = cf_rd32(c + 4);
        if (cmd == 0x19) {
            uint32_t k = f->nseg++;
            memcpy(f->name[k], c + 8, 16);
            f->seg[k].vmaddr = cf_rd64(c + 24);
            f->seg[k].vmsize = cf_rd64(c + 32);
            f->fo[k] = cf_rd64(c + 40);
            f->fs[k] = cf_rd64(c + 48);
            f->seg[k].writable = 1;
            if (!f->fo[k] && f->fs[k]) f->base = f->seg[k].vmaddr;
        } else if (cmd == 0x80000034u) {
            f->fix_off = cf_rd32(c + 8);
            f->fix_size = cf_rd32(c + 12);
        } else if (cmd == 0x80000033u) {
            f->trie_off = cf_rd32(c + 8);
            f->trie_size = cf_rd32(c + 12);
        }
        c += size;
    }
    return 0;
}

/* Fresh segment memory from the file's bytes. */
static void fill(struct file *f) {
    for (uint32_t i = 0; i < f->nseg; i++) {
        free(f->seg[i].mem);
        f->seg[i].mem = f->seg[i].vmsize ? calloc(1, f->seg[i].vmsize) : 0;
        if (f->fs[i]) memcpy(f->seg[i].mem, f->p + f->fo[i], f->fs[i]);
    }
}

static uint8_t *at(struct file *f, uint64_t va) {
    for (uint32_t i = 0; i < f->nseg; i++)
        if (va >= f->seg[i].vmaddr && va + 8 <= f->seg[i].vmaddr + f->seg[i].vmsize) return f->seg[i].mem + (va - f->seg[i].vmaddr);
    return 0;
}

struct oline { uint64_t addr, target, addend; int bind; char sym[128]; };

static int read_oracle(const char *name, struct oline *o, int max) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s.fixups", ORACLE, name);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, fp) && n < max) {
        char seg[64], sect[64], type[32], a5[160], a6[160], a7[160];
        unsigned long long addr, ptr;
        int k = sscanf(line, "%63s %63s %llx %llx %31s %159s %159s %159s", seg, sect, &addr, &ptr, type, a5, a6, a7);
        if (k < 6) continue;
        o[n].addr = addr;
        if (!strcmp(type, "rebase")) {
            o[n].bind = 0;
            o[n].target = strtoull(a5, 0, 16);
        } else if (!strcmp(type, "bind") && k == 8) {
            o[n].bind = 1;
            o[n].addend = strtoull(a5, 0, 16);
            snprintf(o[n].sym, sizeof o[n].sym, "%s", a7);
        } else {
            continue;
        }
        n++;
    }
    fclose(fp);
    return n;
}

static void test_real(const char *name, const char *path) {
    struct file f;
    if (load_file(path, &f)) {
        fprintf(stderr, "test_dyld: can't read %s\n", path);
        check_failures++;
        return;
    }
    static struct oline o[20000];
    int no = read_oracle(name, o, 20000);
    CHECK(no >= 0);
    if (no < 0) return;
    CHECK(f.fix_size && f.fix_off + f.fix_size <= f.n);
    uint8_t *blob = malloc(f.fix_size);
    memcpy(blob, f.p + f.fix_off, f.fix_size);
    struct cf_image im = { blob, f.fix_size, f.seg, f.nseg, f.base, 0, 0, 0 };
    uint32_t count;
    CHECK(cf_check(&im, &count) == 0);
    uint64_t *value = calloc(count + 1, 8);
    char **names = calloc(count + 1, sizeof *names);
    for (uint32_t i = 0; i < count; i++) {
        struct cf_import imp;
        CHECK(cf_import(&im, i, &imp) == 0);
        names[i] = (char *)imp.name;
        value[i] = 0x7700000000ull + (uint64_t)i * 0x1000 + (uint64_t)imp.addend;
    }
    static const uint64_t slides[] = { 0, 0x4000, 0x4000000, 0x5fff00000000ull, 0x123450000ull };
    for (size_t s = 0; s < sizeof slides / sizeof slides[0]; s++) {
        fill(&f);
        im.slide = slides[s];
        uint64_t done;
        int r = cf_walk(&im, value, count, &done);
        CHECK(r == 0);
        CHECK(done == (uint64_t)no);
        if (done != (uint64_t)no) fprintf(stderr, "%s: %llu fixups, llvm-objdump lists %d\n", name, (unsigned long long)done, no);
        /* every fixup has the value llvm-objdump's reading implies */
        static uint8_t touched[1 << 20];
        int bad = 0;
        for (int i = 0; i < no; i++) {
            uint8_t *p = at(&f, o[i].addr);
            if (!p) { bad++; continue; }
            uint64_t want = 0;
            if (o[i].bind) {
                uint32_t k = 0;
                while (k < count && strcmp(names[k], o[i].sym)) k++;
                if (k == count) { bad++; continue; }
                want = value[k] + o[i].addend;
            } else {
                want = o[i].target + slides[s];
            }
            if (rd64(p) != want) {
                if (bad++ < 3) fprintf(stderr, "%s slide %llx: %llx holds %llx, want %llx\n", name,
                                       (unsigned long long)slides[s], (unsigned long long)o[i].addr,
                                       (unsigned long long)rd64(p), (unsigned long long)want);
            }
        }
        CHECK(bad == 0);
        /* and nothing else changed */
        int other = 0;
        for (uint32_t i = 0; i < f.nseg; i++) {
            if (!f.seg[i].vmsize) continue;
            memset(touched, 0, sizeof touched);
            for (int k = 0; k < no; k++)
                if (o[k].addr >= f.seg[i].vmaddr && o[k].addr < f.seg[i].vmaddr + f.seg[i].vmsize && o[k].addr - f.seg[i].vmaddr + 8 <= sizeof touched)
                    memset(touched + (o[k].addr - f.seg[i].vmaddr), 1, 8);
            for (uint64_t b = 0; b < f.fs[i] && b < sizeof touched; b++)
                if (!touched[b] && f.seg[i].mem[b] != f.p[f.fo[i] + b]) other++;
        }
        CHECK(other == 0);
    }
    /* exports against llvm-objdump --exports-trie: every name found, at its address */
    char path2[512], line[512];
    snprintf(path2, sizeof path2, "%s/%s.exports", ORACLE, name);
    FILE *fp = fopen(path2, "r");
    CHECK(fp != 0);
    int nexp = 0, bad = 0;
    uint8_t *trie = f.trie_size ? malloc(f.trie_size) : 0;
    if (trie) memcpy(trie, f.p + f.trie_off, f.trie_size);
    while (fp && fgets(line, sizeof line, fp)) {
        unsigned long long addr;
        char sym[256];
        if (strncmp(line, "0x", 2) || sscanf(line, "%llx %255s", &addr, sym) != 2) continue;
        struct trie_export e;
        int r = trie_find(trie, f.trie_size, sym, &e);
        if (r != 1 || f.base + e.value != addr) {
            if (bad < 3) fprintf(stderr, "%s: export %s: found %d, at 0x%llx, llvm-objdump says 0x%llx\n", name, sym, r,
                                 (unsigned long long)(f.base + e.value), addr);
            bad++;
        }
        char miss[300];
        snprintf(miss, sizeof miss, "%s_", sym);
        if (trie_find(trie, f.trie_size, miss, &e) != 0) {
            if (bad < 3) fprintf(stderr, "%s: %s found\n", name, miss);
            bad++;
        }
        nexp++;
    }
    if (fp) fclose(fp);
    CHECK(bad == 0 && nexp > 0);
    printf("test_dyld: %s: %d fixups at %zu slides, %d exports match llvm-objdump\n", name, no,
           sizeof slides / sizeof slides[0], nexp);
    free(trie);
    free(blob);
    free(value);
    free(names);
    for (uint32_t i = 0; i < f.nseg; i++) free(f.seg[i].mem);
    free(f.p);
}

/* ---- fuzz ---- */
static void fuzz(const char *path, long iters) {
    struct file f;
    if (load_file(path, &f)) return;
    long ok = 0, by[CF_E_COUNT] = { 0 };
    for (long it = 0; it < iters; it++) {
        fill(&f);
        size_t bn = f.fix_size;
        if (next() % 8 == 0) bn = (size_t)(next() % (bn + 1));
        uint8_t *blob = malloc(bn ? bn : 1);
        memcpy(blob, f.p + f.fix_off, bn);
        int muts = 1 + (int)(next() % 4);
        for (int m = 0; m < muts; m++) {
            if (next() & 1 && bn) {
                size_t k = (size_t)(next() % bn);
                blob[k] = next() & 1 ? (uint8_t)next() : blob[k] ^ (uint8_t)(1u << (next() % 8));
            } else {
                uint32_t s = (uint32_t)(next() % f.nseg);
                if (f.seg[s].vmsize) {
                    size_t k = (size_t)(next() % f.seg[s].vmsize);
                    f.seg[s].mem[k] ^= (uint8_t)(1u << (next() % 8));
                }
            }
        }
        struct cf_image im = { blob, bn, f.seg, f.nseg, f.base, (next() % 16) << 14, 0, 0 };
        uint32_t count = 0;
        uint64_t done, value[64] = { 0 };
        if (cf_check(&im, &count) == 0) {
            for (uint32_t i = 0; i < count && i < 4096; i++) {
                struct cf_import imp;
                if (cf_import(&im, i, &imp) == 0) CHECK(strlen(imp.name) < bn);
            }
        }
        int r = cf_walk(&im, value, count < 64 ? count : 64, &done);
        if (r == 0) ok++;
        else if (r < 0 && -r < CF_E_COUNT) by[-r]++;
        else { check_failures++; fprintf(stderr, "fuzz: bad return %d\n", r); }
        free(blob);
    }
    /* tries */
    if (f.trie_size) {
        for (long it = 0; it < iters / 2; it++) {
            size_t tn = f.trie_size;
            if (next() % 8 == 0) tn = (size_t)(next() % (tn + 1));
            uint8_t *t = malloc(tn ? tn : 1);
            memcpy(t, f.p + f.trie_off, tn);
            for (int m = 0; m < 3 && tn; m++) t[next() % tn] ^= (uint8_t)(1u << (next() % 8));
            struct trie_export e;
            static const char *const names[] = { "_main", "_printf", "_malloc", "_exit", "", "_", "__mh_execute_header", "_x" };
            int r = trie_find(t, tn, names[next() % 8], &e);
            CHECK(r >= -1 && r <= 1);
            free(t);
        }
    }
    int kinds = 0;
    for (int i = 1; i < CF_E_COUNT; i++) kinds += by[i] != 0;
    check_count++;
    printf("test_dyld: fuzz %s: %ld inputs, %ld walked clean, %d refusal kinds\n", path, iters, ok, kinds);
    for (uint32_t i = 0; i < f.nseg; i++) free(f.seg[i].mem);
    free(f.p);
}

#ifndef DYLD_FILES
#define DYLD_FILES ""
#endif

int main(int argc, char **argv) {
    /* Without arguments: the name=path list mk/mac.mk built in. */
    static char list[4096], *av[64];
    if (argc == 1) {
        snprintf(list, sizeof list, "%s", DYLD_FILES);
        av[argc++] = argv[0];
        argc = 1;
        for (char *t = strtok(list, " "); t && argc < 63; t = strtok(0, " ")) av[argc++] = t;
        av[0] = argv[0];
        argv = av;
    }
    test_hand();
    test_trie_hand();
    /* name=path pairs on the command line (mk/mac.mk) */
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) continue;
        *eq = 0;
        test_real(argv[i], eq + 1);
    }
    const char *e = getenv("C2O_FUZZ_DYLD");
    long iters = e ? atol(e) : 100000;
    for (int i = 1; i < argc; i++) fuzz(argv[i] + strlen(argv[i]) + 1, iters / (argc - 1 > 0 ? argc - 1 : 1));
    CHECK_DONE("test_dyld");
}
