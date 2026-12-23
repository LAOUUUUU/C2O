/* c2o-text step T1: opening fonts, the character map, metrics and glyph
 * outlines. Every font here is built in memory (font_build.h). Our own code,
 * from the OpenType specification. */
#include "gfx_test.h"
#include "font_build.h"
#include "text.h"

static fontspec S;
static fb OUT;
static txt_font F;

/* ---- building fonts ---- */

static void spec_init(void) {
    memset(&S, 0, sizeof S);
    S.upem = 1000;
}

static int metrics(int adv, int lsb) {
    S.adv[S.nglyphs] = adv;
    S.lsb[S.nglyphs] = lsb;
    S.nhm = S.nglyphs + 1;
    end_glyph(&S);
    return S.nglyphs - 1;
}

static int add_empty(void) { return metrics(500, 0); }

static int add_simple(const fpt *p, int np, const int *ends, int nc, int packed, int lsb) {
    simple_glyph(&S.glyf, p, np, ends, nc, packed);
    return metrics(600, lsb);
}

static int add_one(const fpt *p, int np, int lsb) {
    int end = np - 1;
    return add_simple(p, np, &end, 1, 0, lsb);
}

enum { WORDS = 1, XY = 2, ROUND = 4, SCALE = 8, MORE = 0x20, XYSCALE = 0x40, TWOBYTWO = 0x80,
       INSTR = 0x100, SCALED = 0x800, UNSCALED = 0x1000 };
#define F1 0x4000
#define HALF 0x2000
#define THREE_HALVES 0x6000
#define MINUS1 (-0x4000)

typedef struct { int flags, gi, a1, a2, m[4]; } comp;

static void composite_bytes(fb *g, const comp *c, int n, int xmin) {
    p16(g, -1); p16(g, xmin); p16(g, 0); p16(g, 0); p16(g, 0);
    for (int i = 0; i < n; i++) {
        int fl = c[i].flags | (i + 1 < n ? MORE : 0);
        p16(g, fl);
        p16(g, c[i].gi);
        if (fl & WORDS) { p16(g, c[i].a1); p16(g, c[i].a2); }
        else { p8(g, (unsigned)c[i].a1 & 0xff); p8(g, (unsigned)c[i].a2 & 0xff); }
        int nm = fl & SCALE ? 1 : fl & XYSCALE ? 2 : fl & TWOBYTWO ? 4 : 0;
        for (int k = 0; k < nm; k++) p16(g, c[i].m[k]);
    }
    if (g->n & 1) p8(g, 0);
}

static int add_composite(const comp *c, int n, int xmin, int lsb) {
    composite_bytes(&S.glyf, c, n, xmin);
    return metrics(700, lsb);
}

typedef struct { int start, end, delta, use_array; int gids[8]; } seg4;

/* A format 4 subtable; the last 0xFFFF segment is added here. */
static void sub4(fb *f, const seg4 *s, int n) {
    size_t at = f->n;
    int cnt = n + 1;
    p16(f, 4); p16(f, 0); p16(f, 0); p16(f, cnt * 2); p16(f, 0); p16(f, 0); p16(f, 0);
    for (int i = 0; i < n; i++) p16(f, s[i].end);
    p16(f, 0xffff); p16(f, 0);
    for (int i = 0; i < n; i++) p16(f, s[i].start);
    p16(f, 0xffff);
    for (int i = 0; i < n; i++) p16(f, s[i].delta);
    p16(f, 1);
    size_t ro = f->n;
    for (int i = 0; i < cnt; i++) p16(f, 0);
    for (int i = 0; i < n; i++) {
        if (!s[i].use_array) continue;
        set16(f, ro + 2 * (size_t)i, (unsigned)(f->n - (ro + 2 * (size_t)i)));
        for (int k = 0; k <= s[i].end - s[i].start; k++) p16(f, s[i].gids[k]);
    }
    set16(f, at + 2, (unsigned)(f->n - at));
}

typedef struct { uint32_t start, end, gid; } grp;

static void sub12(fb *f, const grp *g, int n) {
    p16(f, 12); p16(f, 0); p32(f, 16 + 12 * (uint32_t)n); p32(f, 0); p32(f, (uint32_t)n);
    for (int i = 0; i < n; i++) { p32(f, g[i].start); p32(f, g[i].end); p32(f, g[i].gid); }
}

/* The cmap table: records (platform, encoding), each with its subtable. */
typedef struct { int plat, enc; const fb *sub; } rec;
static void cmap_table(const rec *r, int n) {
    fb *c = &S.cmap;
    c->n = 0;
    p16(c, 0); p16(c, n);
    size_t at = c->n;
    for (int i = 0; i < n; i++) { p16(c, r[i].plat); p16(c, r[i].enc); p32(c, 0); }
    for (int i = 0; i < n; i++) {
        set32(c, at + 8 * (size_t)i + 4, (uint32_t)c->n);
        for (size_t k = 0; k < r[i].sub->n; k++) p8(c, r[i].sub->b[k]);
    }
}

static fb SUB_A, SUB_B;

static void cmap_simple(void) {
    static const seg4 s[] = { { 'A', 'Z', 1 - 'A', 0, { 0 } } };
    SUB_A.n = 0;
    sub4(&SUB_A, s, 1);
    rec r = { 3, 1, &SUB_A };
    cmap_table(&r, 1);
}

static int build(void) {
    OUT.n = 0;
    build_font(&S, &OUT);
    return txt_font_open(&F, OUT.b, OUT.n, 0);
}

/* ---- paths as text ---- */

static char PS[1 << 14];

static const char *path_str(const gfx_path *p) {
    size_t n = 0;
    uint32_t pt = 0;
    PS[0] = 0;
    for (uint32_t v = 0; v < p->nverbs && n + 128 < sizeof PS; v++) {
        int vb = p->verbs[v];
        int np = vb == GFX_MOVE || vb == GFX_LINE ? 1 : vb == GFX_QUAD ? 2 : vb == GFX_CUBIC ? 3 : 0;
        n += (size_t)snprintf(PS + n, sizeof PS - n, "%s%c", v ? " " : "", "MLQCZ"[vb]);
        for (int k = 0; k < np; k++, pt++)
            n += (size_t)snprintf(PS + n, sizeof PS - n, "%s%g,%g", k ? " " : "",
                                  (double)p->pts[pt].x, (double)p->pts[pt].y);
    }
    CHECK(pt == p->npts);
    return PS;
}

/* The outline of glyph g of F as text, or "error N". */
static const char *outline_at(uint32_t g, float scale, float x, float y) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    int e = txt_glyph_outline(&F, g, scale, x, y, &p);
    if (e) snprintf(PS, sizeof PS, "error %d", e);
    else path_str(&p);
    gfx_path_free(&p);
    return PS;
}
static const char *outline(uint32_t g) { return outline_at(g, 1, 0, 0); }

static int outline_err(uint32_t g) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    int e = txt_glyph_outline(&F, g, 1, 0, 0, &p);
    if (e) CHECK(p.npts == 0 && p.nverbs == 0);
    gfx_path_free(&p);
    return e;
}

/* ---- the standard font ---- */

static const fpt SQUARE[] = { { 100, 0, 1 }, { 100, 700, 1 }, { 500, 700, 1 }, { 500, 0, 1 } };
static const fpt TRI[] = { { 0, 0, 1 }, { 0, 100, 1 }, { 200, 0, 1 } };
static const fpt ROUNDISH[] = { { 0, 0, 0 }, { 100, 0, 0 }, { 100, 100, 0 }, { 0, 100, 0 } };

/* 0 empty, 1 square, 2 triangle, 3 all off-curve, 4 composite of 1 and 2,
 * 5 composite of 4. */
static void standard_spec(void) {
    spec_init();
    add_empty();
    add_one(SQUARE, 4, 100);
    add_one(TRI, 3, 0);
    add_one(ROUNDISH, 4, 0);
    comp c4[] = { { XY, 1, 0, 0, { 0 } }, { XY | WORDS | SCALE, 2, 300, 0, { HALF } } };
    add_composite(c4, 2, 100, 100);
    comp c5[] = { { XY | TWOBYTWO, 4, 0, 0, { F1, 0, 0, F1 } }, { XY, 3, 10, 10, { 0 } } };
    add_composite(c5, 2, 0, 0);
    static const seg4 s4[] = { { 'A', 'C', 1 - 'A', 0, { 0 } }, { 'a', 'c', 0, 1, { 3, 4, 5 } } };
    static const grp g12[] = { { 'A', 'C', 1 }, { 'a', 'c', 3 }, { 0x1F600, 0x1F601, 4 } };
    SUB_A.n = SUB_B.n = 0;
    sub4(&SUB_A, s4, 2);
    sub12(&SUB_B, g12, 3);
    rec r[] = { { 3, 1, &SUB_A }, { 3, 10, &SUB_B } };
    cmap_table(r, 2);
}

/* ---- file structure ---- */

static size_t dir_entry(const uint8_t *f, const char *tag) {
    int n = f[4] << 8 | f[5];
    for (int i = 0; i < n; i++)
        if (!memcmp(f + 12 + 16 * i, tag, 4)) return 12 + 16 * (size_t)i;
    return 0;
}
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint8_t *table_at(const char *tag) { return OUT.b + be32(OUT.b + dir_entry(OUT.b, tag) + 8); }

/* A copy of OUT in its own block, with table `tag` moved to the very end and
 * cut to len bytes: ASan sees any read past that table. */
static uint8_t *table_last(const char *tag, size_t len, size_t *size) {
    size_t e = dir_entry(OUT.b, tag);
    uint32_t off = be32(OUT.b + e + 8), old = be32(OUT.b + e + 12);
    CHECK(len <= old);
    uint8_t *d = malloc(OUT.n + len);
    memcpy(d, OUT.b, OUT.n);
    memcpy(d + OUT.n, OUT.b + off, len);
    put32(d + e + 8, (uint32_t)OUT.n);
    put32(d + e + 12, (uint32_t)len);
    *size = OUT.n + len;
    return d;
}

static void test_open(void) {
    standard_spec();
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), 1);
    CHECK_EQ(F.units_per_em, 1000);
    CHECK_EQ(F.num_glyphs, 6);
    CHECK_EQ(F.num_hmetrics, 6);
    CHECK_EQ(F.long_loca, 0);
    CHECK_EQ(F.cmap_format, 12);
    CHECK_EQ(F.ascent, 900);
    CHECK_EQ(F.descent, -250);
    CHECK_EQ(F.line_gap, 10);

    /* bad arguments */
    CHECK_EQ(txt_font_open(&F, NULL, 100, 0), TXT_EINVAL);
    CHECK_EQ(txt_font_open(NULL, OUT.b, OUT.n, 0), TXT_EINVAL);
    CHECK_EQ(txt_font_count(NULL, 100), TXT_EINVAL);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 1), TXT_EINVAL);
    CHECK_EQ(F.num_glyphs, 0); /* a failed open leaves an empty font */
    CHECK_EQ(txt_glyph_index(&F, 'A'), 0);
    CHECK_EQ(txt_advance(&F, 0), 0);
    CHECK_EQ(outline_err(0), TXT_EINVAL);

    /* versions */
    build();
    memcpy(OUT.b, "true", 4);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    memcpy(OUT.b, "OTTO", 4);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_EUNSUPPORTED);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), TXT_EUNSUPPORTED);
    memcpy(OUT.b, "wOFF", 4);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_EFORMAT);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), TXT_EFORMAT);

    /* each required table, and the optional one */
    static const char *const req[] = { "head", "maxp", "hhea", "hmtx", "cmap", "loca", "glyf" };
    for (int i = 0; i < 7; i++) {
        standard_spec();
        S.skip = req[i];
        CHECK_EQ(build(), TXT_EFORMAT);
    }
    standard_spec();
    S.skip = "OS/2";
    S.typo = 1;
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(F.ascent, 900);

    /* every table inside the file, also ones we don't read */
    standard_spec();
    S.typo = 1;
    build();
    size_t e = dir_entry(OUT.b, "OS/2");
    memcpy(OUT.b + e, "name", 4);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    uint32_t off = be32(OUT.b + e + 8);
    put32(OUT.b + e + 12, (uint32_t)OUT.n - off);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    put32(OUT.b + e + 12, (uint32_t)OUT.n - off + 1);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_EFORMAT);
    put32(OUT.b + e + 12, 0xffffffffu);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_EFORMAT);
    put32(OUT.b + e + 12, 0);
    put32(OUT.b + e + 8, (uint32_t)OUT.n + 1);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_EFORMAT);
    /* checksums are not looked at */
    build();
    put32(OUT.b + dir_entry(OUT.b, "head") + 4, 0x12345678);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
}

/* The last table record runs past the end of the file, and the records
 * before it are fine. */
static void test_short_directory(void) {
    for (size_t size = 12; size < 12 + 2 * 16; size++) {
        uint8_t *d = calloc(size, 1);
        d[1] = 1; /* 0x00010000 */
        d[5] = 2; /* two records of zeros */
        txt_font f;
        CHECK_EQ(txt_font_open(&f, d, size, 0), TXT_EFORMAT);
        free(d);
    }
}

/* Opens with a 16-bit field of a table changed. */
static int open_with(const char *tag, size_t at, unsigned v) {
    build();
    uint8_t *t = table_at(tag);
    t[at] = (uint8_t)(v >> 8);
    t[at + 1] = (uint8_t)v;
    return txt_font_open(&F, OUT.b, OUT.n, 0);
}

/* Opens with a table's length changed. */
static int open_len(const char *tag, uint32_t len) {
    build();
    put32(OUT.b + dir_entry(OUT.b, tag) + 12, len);
    return txt_font_open(&F, OUT.b, OUT.n, 0);
}

static void test_table_rules(void) {
    standard_spec();
    CHECK_EQ(open_with("head", 18, 15), TXT_EFORMAT);
    CHECK_EQ(open_with("head", 18, 16), TXT_OK);
    CHECK_EQ(open_with("head", 18, 16384), TXT_OK);
    CHECK_EQ(open_with("head", 18, 16385), TXT_EFORMAT);
    CHECK_EQ(open_with("head", 50, 2), TXT_EFORMAT); /* indexToLocFormat */
    CHECK_EQ(open_len("head", 54), TXT_OK);
    CHECK_EQ(open_len("head", 53), TXT_EFORMAT);
    CHECK_EQ(open_len("maxp", 6), TXT_OK);
    CHECK_EQ(open_len("maxp", 5), TXT_EFORMAT);
    CHECK_EQ(open_len("hhea", 36), TXT_OK);
    CHECK_EQ(open_len("hhea", 35), TXT_EFORMAT);
    CHECK_EQ(open_with("hhea", 34, 0), TXT_EFORMAT);
    CHECK_EQ(open_with("hhea", 34, 7), TXT_EFORMAT); /* more than the glyphs */
    CHECK_EQ(open_with("hhea", 34, 1), TXT_OK);
    CHECK_EQ(open_with("maxp", 4, 0), TXT_EFORMAT);
    CHECK_EQ(open_with("maxp", 4, 5), TXT_EFORMAT); /* fewer than hmetrics */
    CHECK_EQ(open_len("hmtx", 24), TXT_OK);         /* 6 x 4 */
    CHECK_EQ(open_len("hmtx", 23), TXT_EFORMAT);
    CHECK_EQ(open_len("loca", 14), TXT_OK);         /* 7 x 2 */
    CHECK_EQ(open_len("loca", 13), TXT_EFORMAT);
    S.long_loca = 1;
    CHECK_EQ(open_len("loca", 28), TXT_OK);
    CHECK_EQ(open_len("loca", 27), TXT_EFORMAT);
    /* two long metrics, then only side bearings */
    standard_spec();
    S.nhm = 2;
    CHECK_EQ(open_len("hmtx", 16), TXT_OK);
    CHECK_EQ(open_len("hmtx", 15), TXT_EFORMAT);
}

static void test_metrics(void) {
    standard_spec();
    S.nhm = 2;
    S.adv[0] = 500;
    S.adv[1] = 640;
    S.lsb[2] = 25; /* stored without an advance */
    S.lsb[3] = -7;
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_advance(&F, 0), 500);
    CHECK_EQ(txt_advance(&F, 1), 640);
    CHECK_EQ(txt_advance(&F, 2), 640);
    CHECK_EQ(txt_advance(&F, 5), 640);
    CHECK_EQ(txt_advance(&F, 6), 0);
    CHECK_EQ(txt_advance(&F, 0xffffffffu), 0);
    CHECK_STR(outline(2), "M25,0 L25,-100 L225,0 Z");
    CHECK_STR(outline(3), "M-7,-50 Q-7,0 43,0 Q93,0 93,-50 Q93,-100 43,-100 Q-7,-100 -7,-50 Z");

    standard_spec();
    S.typo = 1;
    build();
    CHECK_EQ(F.ascent, 700);
    CHECK_EQ(F.descent, -200);
    CHECK_EQ(F.line_gap, 50);
    CHECK_EQ(open_with("OS/2", 62, 0x007f), TXT_OK); /* every bit but 7 */
    CHECK_EQ(F.ascent, 900);
    CHECK_EQ(open_len("OS/2", 74), TXT_OK);
    CHECK_EQ(F.ascent, 700);
    CHECK_EQ(open_len("OS/2", 73), TXT_OK);
    CHECK_EQ(F.ascent, 900);
    CHECK_EQ(F.descent, -250);
}

static void test_collection(void) {
    standard_spec();
    OUT.n = 0;
    p8(&OUT, 't'); p8(&OUT, 't'); p8(&OUT, 'c'); p8(&OUT, 'f');
    p32(&OUT, 0x00010000);
    p32(&OUT, 2);
    p32(&OUT, 0); p32(&OUT, 0);
    set32(&OUT, 12, (uint32_t)OUT.n);
    build_font(&S, &OUT);
    while (OUT.n & 3) p8(&OUT, 0);
    set32(&OUT, 16, (uint32_t)OUT.n);
    S.upem = 2048;
    build_font(&S, &OUT);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), 2);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    CHECK_EQ(F.units_per_em, 1000);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 1), TXT_OK);
    CHECK_EQ(F.units_per_em, 2048);
    CHECK_STR(outline(2), "M0,0 L0,-100 L200,0 Z");
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 2), TXT_EINVAL);
    set32(&OUT, 4, 0x00020000);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), 2);
    set32(&OUT, 4, 0x00030000);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), TXT_EUNSUPPORTED);
    set32(&OUT, 4, 0x00010000);
    set32(&OUT, 8, 0);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), TXT_EFORMAT);
    set32(&OUT, 8, 0x40000000u);
    CHECK_EQ(txt_font_count(OUT.b, OUT.n), TXT_EFORMAT);
    set32(&OUT, 8, 2);
    set32(&OUT, 16, 0xfffffff8u);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 1), TXT_EFORMAT);
    set32(&OUT, 16, 0); /* points back at the collection header */
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 1), TXT_EFORMAT);
    /* cut inside the header: the count of offsets must fit */
    set32(&OUT, 8, 2);
    for (size_t n = 0; n < 20; n++) {
        uint8_t *d = malloc(n ? n : 1);
        memcpy(d, OUT.b, n);
        CHECK_EQ(txt_font_count(d, n), TXT_EFORMAT);
        free(d);
    }
}

/* ---- the character map ---- */

static void test_cmap4(void) {
    standard_spec();
    static const seg4 s[] = {
        { 'A', 'C', 1 - 'A', 0, { 0 } },           /* 1, 2, 3 */
        { 'a', 'd', 0, 1, { 5, 0, 99, 2 } },       /* through the array */
        { 0x100, 0x102, 1, 1, { 1, 0, 65535 } },   /* delta added, 0 stays 0 */
        { 0x2000, 0x2001, 0xE001, 0, { 0 } },      /* modulo 65536: 1, 2 */
        { 0x3000, 0x3001, 0, 0, { 0 } },           /* glyphs past the end */
    };
    SUB_A.n = 0;
    sub4(&SUB_A, s, 5);
    rec r = { 3, 1, &SUB_A };
    cmap_table(&r, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(F.cmap_format, 4);
    CHECK_EQ(txt_glyph_index(&F, 'A' - 1), 0);
    CHECK_EQ(txt_glyph_index(&F, 'A'), 1);
    CHECK_EQ(txt_glyph_index(&F, 'C'), 3);
    CHECK_EQ(txt_glyph_index(&F, 'D'), 0);
    CHECK_EQ(txt_glyph_index(&F, 'a'), 5);
    CHECK_EQ(txt_glyph_index(&F, 'b'), 0);
    CHECK_EQ(txt_glyph_index(&F, 'c'), 0); /* 99 doesn't exist */
    CHECK_EQ(txt_glyph_index(&F, 'd'), 2);
    CHECK_EQ(txt_glyph_index(&F, 0x100), 2);
    CHECK_EQ(txt_glyph_index(&F, 0x101), 0);
    CHECK_EQ(txt_glyph_index(&F, 0x102), 0); /* 65535 + 1 wraps to 0 */
    CHECK_EQ(txt_glyph_index(&F, 0x2000), 1);
    CHECK_EQ(txt_glyph_index(&F, 0x2001), 2);
    CHECK_EQ(txt_glyph_index(&F, 0x3000), 0);
    CHECK_EQ(txt_glyph_index(&F, 0xffff), 0);
    CHECK_EQ(txt_glyph_index(&F, 0x10041), 0); /* past the BMP, not 'A' */
    CHECK_EQ(txt_glyph_index(&F, 0xffffffffu), 0);

    /* the array entry outside the subtable is not read, even though the
     * table goes on */
    uint8_t *c = table_at("cmap");
    uint8_t *sub = c + be32(c + 8);
    unsigned len = (unsigned)sub[2] << 8 | sub[3];
    sub[2] = (uint8_t)((len - 2) >> 8);
    sub[3] = (uint8_t)(len - 2);
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    CHECK_EQ(txt_glyph_index(&F, 0x101), 0);
    CHECK_EQ(txt_glyph_index(&F, 0x100), 2);
    /* 'b' is in the second array; cutting it off gives 0 for it */
    sub[3] = (uint8_t)(16 + 8 * 6 + 2);
    sub[2] = 0;
    CHECK_EQ(txt_font_open(&F, OUT.b, OUT.n, 0), TXT_OK);
    CHECK_EQ(txt_glyph_index(&F, 'a'), 5);
    CHECK_EQ(txt_glyph_index(&F, 'd'), 0);
}

/* Which subtable is chosen: each candidate maps 'A' to another glyph. */
static void test_cmap_choice(void) {
    static fb four_win, four_uni, twelve_win, twelve_uni, six;
    standard_spec();
    seg4 s = { 'A', 'A', 1 - 'A', 0, { 0 } };
    four_win.n = four_uni.n = twelve_win.n = twelve_uni.n = six.n = 0;
    sub4(&four_win, &s, 1);
    s.delta = 2 - 'A';
    sub4(&four_uni, &s, 1);
    grp g = { 'A', 'A', 3 };
    sub12(&twelve_win, &g, 1);
    g.gid = 4;
    sub12(&twelve_uni, &g, 1);
    p16(&six, 6); p16(&six, 12); p16(&six, 0); p16(&six, 'A'); p16(&six, 1); p16(&six, 5);

    rec all[] = { { 0, 3, &four_uni }, { 0, 4, &twelve_uni }, { 3, 1, &four_win }, { 3, 10, &twelve_win } };
    cmap_table(all, 4);
    build();
    CHECK_EQ(txt_glyph_index(&F, 'A'), 3);
    cmap_table(all, 3);
    build();
    CHECK_EQ(txt_glyph_index(&F, 'A'), 4);
    CHECK_EQ(F.cmap_format, 12);
    rec fours[] = { { 0, 3, &four_uni }, { 3, 1, &four_win } };
    cmap_table(fours, 2);
    build();
    CHECK_EQ(txt_glyph_index(&F, 'A'), 1);
    cmap_table(fours, 1);
    build();
    CHECK_EQ(txt_glyph_index(&F, 'A'), 2);
    /* a later record of the same rank does not replace the first */
    rec twice[] = { { 0, 3, &four_uni }, { 0, 4, &four_win } };
    cmap_table(twice, 2);
    build();
    CHECK_EQ(txt_glyph_index(&F, 'A'), 2);
    /* the right format under the wrong names, or another format */
    rec bad[] = { { 1, 0, &four_win }, { 3, 0, &four_win }, { 3, 1, &twelve_win }, { 3, 10, &four_win }, { 3, 1, &six } };
    cmap_table(bad, 5);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(F.cmap_format, 0);
    CHECK_EQ(txt_glyph_index(&F, 'A'), 0);
    cmap_table(NULL, 0);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(F.cmap_format, 0);
    /* a cmap too short for its own records */
    CHECK_EQ(open_len("cmap", 3), TXT_EFORMAT);
    cmap_table(all, 4);
    CHECK_EQ(open_len("cmap", 35), TXT_EFORMAT);
}

static void test_cmap12(void) {
    standard_spec();
    static const grp g[] = {
        { 'A', 'C', 1 }, { 0x1F600, 0x1F602, 4 }, { 0x100000, 0x10FFFF, 0xfffffff0u },
        { 0x200000, 0xffffffffu, 2 },
    };
    SUB_A.n = 0;
    sub12(&SUB_A, g, 4);
    rec r = { 3, 10, &SUB_A };
    cmap_table(&r, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_glyph_index(&F, 0x40), 0);
    CHECK_EQ(txt_glyph_index(&F, 'A'), 1);
    CHECK_EQ(txt_glyph_index(&F, 'C'), 3);
    CHECK_EQ(txt_glyph_index(&F, 'D'), 0);
    CHECK_EQ(txt_glyph_index(&F, 0x1F600), 4);
    CHECK_EQ(txt_glyph_index(&F, 0x1F601), 5);
    CHECK_EQ(txt_glyph_index(&F, 0x1F602), 0); /* glyph 6 doesn't exist */
    CHECK_EQ(txt_glyph_index(&F, 0x100011), 0); /* no 32-bit wrap to glyph 1 */
    CHECK_EQ(txt_glyph_index(&F, 0x200000), 2);
    CHECK_EQ(txt_glyph_index(&F, 0xffffffffu), 0);

    /* unsorted groups: any answer, but no crash and no glyph past the end */
    static const grp bad[] = { { 500, 400, 1 }, { 10, 20, 2 }, { 0, 0xffffffffu, 0 }, { 5, 6, 3 } };
    SUB_A.n = 0;
    sub12(&SUB_A, bad, 4);
    cmap_table(&r, 1);
    build();
    for (uint32_t c = 0; c < 600; c++) CHECK(txt_glyph_index(&F, c) < 6);
}

/* Every way of cutting a subtable: the table is last, in its own block. */
static void test_cmap_cut(void) {
    standard_spec();
    for (int twelve = 0; twelve < 2; twelve++) {
        build();
        rec r = { 3, twelve ? 10 : 1, twelve ? &SUB_B : &SUB_A };
        cmap_table(&r, 1);
        build();
        size_t full = S.cmap.n;
        for (size_t len = 4; len <= full; len++) {
            size_t size;
            uint8_t *d = table_last("cmap", len, &size);
            txt_font f;
            int e = txt_font_open(&f, d, size, 0);
            if (len < 12) CHECK_EQ(e, TXT_EFORMAT);
            else {
                CHECK_EQ(e, TXT_OK);
                CHECK_EQ(f.cmap_format, len == full ? (twelve ? 12 : 4) : 0);
                CHECK_EQ(txt_glyph_index(&f, 'c'), len == full ? 5 : 0);
            }
            free(d);
        }
        /* a subtable that says it is shorter than it is, table cut to match */
        for (size_t len = 8; len < full - 12; len += 2) {
            size_t size;
            uint8_t *d = table_last("cmap", 12 + len, &size);
            uint8_t *sub = d + size - len;
            if (twelve) put32(sub + 4, (uint32_t)len);
            else { sub[2] = (uint8_t)(len >> 8); sub[3] = (uint8_t)len; }
            txt_font f;
            CHECK_EQ(txt_font_open(&f, d, size, 0), TXT_OK);
            for (uint32_t c = 0; c < 128; c++) CHECK(txt_glyph_index(&f, c) < 6);
            free(d);
        }
    }
}

/* ---- simple glyphs ---- */

static void test_simple(void) {
    standard_spec();
    build();
    CHECK_STR(outline(0), "");
    CHECK_STR(outline(1), "M100,0 L100,-700 L500,-700 L500,0 Z");
    CHECK_STR(outline_at(1, 0.5f, 10, 20), "M60,20 L60,-330 L260,-330 L260,20 Z");
    CHECK_STR(outline_at(1, 0, 3, 4), "M3,4 L3,4 L3,4 L3,4 Z");
    CHECK_STR(outline(3), "M0,-50 Q0,0 50,0 Q100,0 100,-50 Q100,-100 50,-100 Q0,-100 0,-50 Z");

    spec_init();
    static const fpt mid[] = { { 0, 0, 1 }, { 100, 0, 0 }, { 100, 100, 0 }, { 0, 100, 1 } };
    static const fpt off_first[] = { { 100, 0, 0 }, { 100, 100, 1 }, { 0, 0, 1 } };
    static const fpt off_both[] = { { 0, 0, 0 }, { 100, 0, 1 }, { 100, 100, 0 } };
    static const fpt two[] = { { 0, 0, 1 }, { 10, 20, 1 } };
    static const fpt two_off[] = { { 0, 0, 0 }, { 10, 20, 0 } };
    static const fpt many[] = { { 5, 5, 1 }, { 0, 0, 1 }, { 0, 9, 1 }, { 9, 0, 1 }, { 7, 7, 0 }, { 1, 1, 1 }, { 2, 3, 1 }, { 4, 1, 1 } };
    static const int ends[] = { 0, 3, 4, 7 };
    static const fpt last_on_off[] = { { 0, 0, 1 }, { 10, 0, 1 }, { 10, 10, 0 } };
    add_one(mid, 4, 0);
    add_one(off_first, 3, 0);
    add_one(off_both, 3, 0);
    add_one(two, 2, 0);
    add_one(two_off, 2, 0);
    add_simple(many, 8, ends, 4, 0, 0);
    add_one(last_on_off, 3, 0);
    add_one(SQUARE, 4, 30);
    add_one(SQUARE, 4, -20);
    add_one(SQUARE, 1, 100);
    cmap_simple();
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(outline(0), "M0,0 Q100,0 100,-50 Q100,-100 0,-100 Z");
    CHECK_STR(outline(1), "M0,0 Q100,0 100,-100 Z");
    CHECK_STR(outline(2), "M50,-50 Q0,0 100,0 Q100,-100 50,-50 Z");
    CHECK_STR(outline(3), "M0,0 L10,-20 Z");
    CHECK_STR(outline(4), "M5,-10 Q0,0 5,-10 Q10,-20 5,-10 Z");
    /* contours of one point are skipped */
    CHECK_STR(outline(5), "M0,0 L0,-9 L9,0 Z M1,-1 L2,-3 L4,-1 Z");
    CHECK_STR(outline(6), "M0,0 L10,0 Q10,-10 0,0 Z");
    CHECK_STR(outline(7), "M30,0 L30,-700 L430,-700 L430,0 Z");
    CHECK_STR(outline(8), "M-20,0 L-20,-700 L380,-700 L380,0 Z");
    CHECK_STR(outline(9), "");

    /* appends to what is there, replacing only a lone move as c2o-gfx does */
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_move_to(&p, 1, 1);
    gfx_path_line_to(&p, 2, 2);
    CHECK_EQ(txt_glyph_outline(&F, 3, 1, 0, 0, &p), TXT_OK);
    CHECK_STR(path_str(&p), "M1,1 L2,2 M0,0 L10,-20 Z");
    gfx_path_free(&p);
}

/* A glyph written by hand: header, then the bytes given. */
static int raw_glyph(int nc, const uint8_t *b, size_t n) {
    p16(&S.glyf, nc); p16(&S.glyf, 0); p16(&S.glyf, 0); p16(&S.glyf, 0); p16(&S.glyf, 0);
    for (size_t i = 0; i < n; i++) p8(&S.glyf, b[i]);
    if (S.glyf.n & 1) p8(&S.glyf, 0);
    return metrics(600, 0);
}
#define RAW(nc, ...) do { const uint8_t b_[] = { __VA_ARGS__ }; raw_glyph(nc, b_, sizeof b_); } while (0)

static void test_simple_bytes(void) {
    spec_init();
    /* 0: one flag byte repeated: 3 points, each +1,+2 (short, positive) */
    RAW(1, 0, 2, 0, 0, 0x3f, 2, 1, 1, 1, 2, 2, 2);
    /* 1: the reserved and overlap bits are ignored: -1,-2 then 0,0 */
    RAW(1, 0, 1, 0, 0, 0xc7, 0xf1, 1, 2);
    /* 2: a repeat that runs past the last point */
    RAW(1, 0, 2, 0, 0, 0x39, 3);
    /* 3: end points that don't increase */
    RAW(2, 0, 2, 0, 2, 0, 0, 0x39, 2);
    /* 4: end points that go down */
    RAW(2, 0, 3, 0, 1, 0, 0, 0x39, 3);
    /* 5: instructions longer than the glyph */
    RAW(1, 0, 0, 0xff, 0xff);
    /* 6: flags missing */
    RAW(1, 0, 9, 0, 0);
    /* 7: a 16-bit x missing */
    RAW(1, 0, 1, 0, 0, 0x21, 0x21, 0, 5);
    /* 8: no contours, but instructions */
    RAW(0, 0, 0);
    /* 9: -32768 twice, in words */
    RAW(1, 0, 1, 0, 0, 0x21, 0x21, 0x80, 0, 0x80, 0);
    cmap_simple();
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(outline(0), "M1,-2 L2,-4 L3,-6 Z");
    CHECK_STR(outline(1), "M-1,2 L-1,2 Z");
    CHECK_EQ(outline_err(2), TXT_EFORMAT);
    CHECK_EQ(outline_err(3), TXT_EFORMAT);
    CHECK_EQ(outline_err(4), TXT_EFORMAT);
    CHECK_EQ(outline_err(5), TXT_EFORMAT);
    CHECK_EQ(outline_err(6), TXT_EFORMAT);
    CHECK_EQ(outline_err(7), TXT_EFORMAT);
    CHECK_EQ(outline_err(8), TXT_OK);
    CHECK_STR(outline(9), "M-32768,0 L-65536,0 Z");
    CHECK_EQ(outline_err(10), TXT_EINVAL); /* no such glyph */
}

static void test_encodings(void) {
    fpt p[200];
    int n = 0, x = 0, y = 0;
    static const int step[] = { 0, 1, -1, 255, -255, 256, -256, 1000, -1000, 0, 0, 0 };
    for (int i = 0; i < 144; i++) {
        x += step[i % 12];
        y += step[(i / 12) % 12];
        p[n++] = (fpt){ x, y, i % 3 != 1 };
    }
    for (int i = 0; i < 40; i++) p[n++] = (fpt){ x, y, 1 }; /* a long run of one flag */
    int ends[] = { 50, 100, n - 1 };
    spec_init();
    add_simple(p, n, ends, 3, 0, 0);
    add_simple(p, n, ends, 3, 1, 0);
    cmap_simple();
    CHECK_EQ(build(), TXT_OK);
    CHECK(S.loca[2] - S.loca[1] < S.loca[1] - S.loca[0]); /* it did pack */
    static char first[sizeof PS];
    snprintf(first, sizeof first, "%s", outline(0));
    CHECK(strlen(first) > 1000);
    CHECK_STR(outline(1), first);
}

static void test_loca(void) {
    static char want[6][512];
    standard_spec();
    build();
    for (int g = 0; g < 6; g++) snprintf(want[g], sizeof want[g], "%s", outline((uint32_t)g));
    standard_spec();
    S.long_loca = 1;
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(F.long_loca, 1);
    for (int g = 0; g < 6; g++) CHECK_STR(outline((uint32_t)g), want[g]);

    uint8_t *l = table_at("loca");
    uint32_t glen = be32(OUT.b + dir_entry(OUT.b, "glyf") + 12);
    uint32_t a = be32(l + 4), b = be32(l + 8);
    put32(l + 8, a - 1); /* glyph 1 ends before it starts */
    CHECK_EQ(outline_err(1), TXT_EFORMAT);
    put32(l + 8, glen + 1);
    CHECK_EQ(outline_err(1), TXT_EFORMAT);
    put32(l + 8, 0xffffffffu);
    CHECK_EQ(outline_err(1), TXT_EFORMAT);
    for (uint32_t k = 1; k < 10; k++) { /* too short for a header */
        put32(l + 8, a + k);
        CHECK_EQ(outline_err(1), TXT_EFORMAT);
    }
    put32(l + 8, a);
    CHECK_STR(outline(1), "");
    put32(l + 8, b);
    CHECK_STR(outline(1), want[1]);
}

/* Each glyph cut at every length, with the glyf table last in its own
 * block. Only whole glyphs (or ones missing just padding) may give a path. */
static void cut_glyphs(int first, int count) {
    build();
    for (int g = first; g < count; g++) {
        uint32_t start = S.loca[g], full = S.loca[g + 1] - start;
        char want[512];
        snprintf(want, sizeof want, "%s", outline((uint32_t)g));
        for (uint32_t k = 0; k <= full; k++) {
            size_t size;
            uint8_t *d = table_last("glyf", start + k, &size);
            uint8_t *l = d + be32(d + dir_entry(d, "loca") + 8);
            for (int i = g + 1; i <= S.nglyphs; i++) put32(l + 4 * i, start + k);
            txt_font f;
            CHECK_EQ(txt_font_open(&f, d, size, 0), TXT_OK);
            gfx_path p;
            gfx_path_init(&p, &t_al_count);
            int e = txt_glyph_outline(&f, (uint32_t)g, 1, 0, 0, &p);
            if (k == 0) CHECK(e == TXT_OK && p.nverbs == 0);
            else if (k == full) { CHECK_EQ(e, TXT_OK); CHECK_STR(path_str(&p), want); }
            else if (k + 1 < full) CHECK_EQ(e, TXT_EFORMAT);
            else CHECK(e == TXT_EFORMAT || e == TXT_OK);
            gfx_path_free(&p);
            CHECK_EQ(t_live, 0);
            free(d);
        }
    }
}

static void test_glyph_cut(void) {
    standard_spec();
    S.long_loca = 1;
    cut_glyphs(1, 6);
    /* short coordinates, both signs, and a repeated flag */
    static const fpt p[] = { { 1, 1, 1 }, { 2, 2, 1 }, { 3, 3, 1 }, { 4, 4, 1 }, { 300, -3, 0 }, { 250, -9, 1 } };
    spec_init();
    S.long_loca = 1;
    add_empty();
    int end = 5;
    add_simple(p, 6, &end, 1, 1, 1);
    add_one(p, 4, 1);
    cmap_simple();
    cut_glyphs(1, 3);
}

/* ---- composites ---- */

static const char *one_component(comp c) {
    spec_init();
    add_one(TRI, 3, 0);
    add_composite(&c, 1, 0, 0);
    cmap_simple();
    build();
    return outline(1);
}

static void test_composite(void) {
    CHECK_STR(one_component((comp){ XY, 0, 10, -20, { 0 } }), "M10,20 L10,-80 L210,20 Z");
    CHECK_STR(one_component((comp){ XY, 0, -128, 127, { 0 } }), "M-128,-127 L-128,-227 L72,-127 Z");
    CHECK_STR(one_component((comp){ XY | WORDS, 0, 1000, -300, { 0 } }), "M1000,300 L1000,200 L1200,300 Z");
    CHECK_STR(one_component((comp){ XY | ROUND, 0, 1, 1, { 0 } }), "M1,-1 L1,-101 L201,-1 Z");
    CHECK_STR(one_component((comp){ XY | SCALE, 0, 100, 40, { HALF } }), "M100,-40 L100,-90 L200,-40 Z");
    CHECK_STR(one_component((comp){ XY | XYSCALE, 0, 0, 0, { HALF, THREE_HALVES } }), "M0,0 L0,-150 L100,0 Z");
    /* x' = xscale x + scale10 y, y' = scale01 x + yscale y */
    CHECK_STR(one_component((comp){ XY | TWOBYTWO, 0, 0, 0, { 0, F1, MINUS1, 0 } }), "M0,0 L-100,0 L0,-200 Z");
    CHECK_STR(one_component((comp){ XY | TWOBYTWO, 0, 0, 0, { F1, HALF, 0, F1 } }), "M0,0 L0,-100 L200,-100 Z");
    /* the offset: not scaled unless asked */
    CHECK_STR(one_component((comp){ XY | SCALE | SCALED, 0, 100, 40, { HALF } }), "M50,-20 L50,-70 L150,-20 Z");
    CHECK_STR(one_component((comp){ XY | SCALE | UNSCALED, 0, 100, 40, { HALF } }), "M100,-40 L100,-90 L200,-40 Z");
    CHECK_STR(one_component((comp){ XY | SCALE | SCALED | UNSCALED, 0, 100, 40, { HALF } }), "M100,-40 L100,-90 L200,-40 Z");
    CHECK_STR(one_component((comp){ XY | TWOBYTWO | SCALED, 0, 10, 20, { 0, F1, MINUS1, 0 } }), "M-20,-10 L-120,-10 L-20,-210 Z");
    CHECK_STR(one_component((comp){ XY | XYSCALE | SCALED, 0, 10, 20, { HALF, THREE_HALVES } }), "M5,-30 L5,-180 L105,-30 Z");
    /* point matching, and glyphs that don't exist */
    CHECK_STR(one_component((comp){ 0, 0, 0, 0, { 0 } }), "error -4");
    CHECK_STR(one_component((comp){ WORDS, 0, 0, 0, { 0 } }), "error -4");
    CHECK_STR(one_component((comp){ XY, 2, 0, 0, { 0 } }), "error -3");
    CHECK_STR(one_component((comp){ XY, 0xffff, 0, 0, { 0 } }), "error -3");

    /* nested: the inner offset is inside the outer scale */
    spec_init();
    add_one(TRI, 3, 0);
    comp in = { XY, 0, 10, 0, { 0 } };
    add_composite(&in, 1, 10, 10);
    comp out = { XY | SCALE, 1, 0, 100, { HALF } };
    add_composite(&out, 1, 5, 5);
    cmap_simple();
    build();
    CHECK_STR(outline(2), "M5,-100 L5,-150 L105,-100 Z");

    /* a component's own side bearing is not applied, the outer glyph's is */
    spec_init();
    add_one(TRI, 3, 50);
    comp c = { XY, 0, 10, 0, { 0 } };
    add_composite(&c, 1, 10, 10);
    add_composite(&c, 1, 10, 17);
    cmap_simple();
    build();
    CHECK_STR(outline(0), "M50,0 L50,-100 L250,0 Z");
    CHECK_STR(outline(1), "M10,0 L10,-100 L210,0 Z");
    CHECK_STR(outline(2), "M17,0 L17,-100 L217,0 Z");

    /* several components, empty ones, instructions after the last */
    spec_init();
    add_one(TRI, 3, 0);
    add_empty();
    comp three[] = { { XY, 0, 0, 0, { 0 } }, { XY, 1, 9, 9, { 0 } }, { XY | INSTR, 0, 50, 0, { 0 } } };
    composite_bytes(&S.glyf, three, 3, 0);
    p16(&S.glyf, 2); p8(&S.glyf, 1); p8(&S.glyf, 2);
    metrics(600, 0);
    cmap_simple();
    build();
    CHECK_STR(outline(2), "M0,0 L0,-100 L200,0 Z M50,0 L50,-100 L250,0 Z");
    /* more components promised than there are */
    uint8_t *g = table_at("glyf") + S.loca[2];
    g[10 + 6 + 6 + 1] |= MORE;
    g[10 + 6 + 6] &= (uint8_t)~(INSTR >> 8);
    CHECK_EQ(outline_err(2), TXT_EFORMAT);
}

static void test_limits(void) {
    /* depth: a chain of composites over a triangle */
    spec_init();
    add_one(TRI, 3, 0);
    for (int d = 1; d <= TXT_MAX_DEPTH + 1; d++) {
        comp c = { XY, d - 1, 1, 0, { 0 } };
        add_composite(&c, 1, d, d);
    }
    cmap_simple();
    build();
    CHECK_STR(outline(TXT_MAX_DEPTH), "M8,0 L8,-100 L208,0 Z");
    CHECK_EQ(outline_err(TXT_MAX_DEPTH + 1), TXT_ELIMIT);

    /* components: 256 in all, at every level together */
    spec_init();
    add_empty();
    static comp c[300];
    for (int i = 0; i < 300; i++) c[i] = (comp){ XY, 0, 0, 0, { 0 } };
    add_composite(c, TXT_MAX_COMPONENTS, 0, 0);     /* 1 */
    add_composite(c, TXT_MAX_COMPONENTS + 1, 0, 0); /* 2 */
    add_composite(c, 15, 0, 0);                     /* 3: 15 */
    for (int i = 0; i < 16; i++) c[i].gi = 3;
    add_composite(c, 16, 0, 0);                     /* 4: 16 + 16 * 15 = 256 */
    c[16] = (comp){ XY, 0, 0, 0, { 0 } };
    add_composite(c, 17, 0, 0);                     /* 5: 257 */
    cmap_simple();
    build();
    CHECK_EQ(outline_err(1), TXT_OK);
    CHECK_EQ(outline_err(2), TXT_ELIMIT);
    CHECK_EQ(outline_err(4), TXT_OK);
    CHECK_EQ(outline_err(5), TXT_ELIMIT);

    /* points: 65536 in all. Glyph 0 has 256, on the spot (flag 0x31). */
    spec_init();
    RAW(1, 0, 255, 0, 0, 0x39, 255);
    for (int i = 0; i < 300; i++) c[i] = (comp){ XY, 0, 0, 0, { 0 } };
    add_composite(c, 256, 0, 0);                    /* 1: 65536 */
    RAW(1, 0, 1, 0, 0, 0x31, 0x31);                 /* 2: 2 points */
    RAW(1, 0xff, 0xff, 0, 0, 0x39, 255);            /* 3: 65536 points: flags run short */
    static uint8_t big[4 + 512];
    size_t n = 0;
    big[n++] = 0xff; big[n++] = 0xff; big[n++] = 0; big[n++] = 0;
    for (int i = 0; i < 256; i++) { big[n++] = 0x39; big[n++] = 255; }
    raw_glyph(1, big, n);                           /* 4: 65536 points */
    comp over[] = { { XY, 4, 0, 0, { 0 } }, { XY, 2, 0, 0, { 0 } } };
    add_composite(over, 1, 0, 0);                   /* 5: 65536 */
    add_composite(over, 2, 0, 0);                   /* 6: 65538 */
    cmap_simple();
    CHECK_EQ(build(), TXT_OK);
    gfx_path p;
    gfx_path_init(&p, &t_al);
    CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, 0, &p), TXT_OK);
    CHECK_EQ(p.npts, 256 * 256);
    gfx_path_reset(&p);
    CHECK_EQ(txt_glyph_outline(&F, 5, 1, 0, 0, &p), TXT_OK);
    CHECK_EQ(p.npts, 65536);
    gfx_path_free(&p);
    CHECK_EQ(outline_err(3), TXT_EFORMAT);
    CHECK_EQ(outline_err(6), TXT_ELIMIT);

    /* a composite that includes itself, and a wide bomb of them */
    spec_init();
    add_empty();
    comp self = { XY, 1, 0, 0, { 0 } };
    add_composite(&self, 1, 0, 0);
    for (int i = 0; i < 200; i++) c[i] = (comp){ XY, 2, 0, 0, { 0 } };
    add_composite(c, 200, 0, 0);
    cmap_simple();
    build();
    CHECK_EQ(outline_err(1), TXT_ELIMIT);
    for (int i = 0; i < 20000; i++) CHECK(outline_err(2) == TXT_ELIMIT);
}

/* ---- errors leave the path alone ---- */

static int live, budget;
static void *lb_alloc(size_t n, void *u) {
    (void)u;
    if (budget <= 0) return NULL;
    budget--;
    void *p = malloc(n);
    if (p) live++;
    return p;
}
static void lb_free(void *p, void *u) { (void)u; if (p) live--; free(p); }
static const gfx_allocator lb_al = { lb_alloc, lb_free, NULL };

static void test_allocator(void) {
    standard_spec();
    /* many points and contours, so every array grows several times */
    static fpt p[240];
    static int ends[80];
    for (int i = 0; i < 240; i++) p[i] = (fpt){ i, i % 7, i & 1 };
    for (int i = 0; i < 80; i++) ends[i] = 3 * i + 2;
    int big = add_simple(p, 240, ends, 80, 0, 0);
    comp c[] = { { XY, 1, 0, 0, { 0 } }, { XY, 0, 0, 0, { 0 } }, { XY, 1, 9, 9, { 0 } } };
    c[1].gi = big;
    int comp_big = add_composite(c, 3, 0, 0);
    build();
    int glyphs[] = { 1, 5, big, comp_big };
    for (int k = 0; k < 4; k++) {
        static char want[sizeof PS];
        snprintf(want, sizeof want, "%s", outline((uint32_t)glyphs[k]));
        int refused = 0, done = 0;
        for (int b = 0; b < 200 && !done; b++) {
            gfx_path path;
            budget = 1000000;
            gfx_path_init(&path, &lb_al);
            gfx_path_move_to(&path, 1, 1);
            gfx_path_line_to(&path, 2, 2);
            gfx_path_move_to(&path, 3, 3); /* a lone move, which appending replaces */
            budget = b;
            int e = txt_glyph_outline(&F, (uint32_t)glyphs[k], 1, 0, 0, &path);
            if (e == TXT_OK) {
                done = 1;
                CHECK_EQ(path.error, GFX_OK);
            } else {
                refused++;
                CHECK_EQ(e, TXT_ENOMEM);
                CHECK(path.error == GFX_OK || path.error == GFX_ENOMEM);
                int err = path.error;
                path.error = 0;
                CHECK_STR(path_str(&path), "M1,1 L2,2 M3,3");
                path.error = err;
                if (err) { /* poisoned: a later call reports it and changes nothing */
                    budget = 1000000;
                    CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, 0, &path), TXT_ENOMEM);
                    CHECK_EQ(path.npts, 3);
                }
            }
            gfx_path_free(&path);
            CHECK_EQ(live, 0);
        }
        CHECK(done);
        CHECK(refused >= 3);
    }
}

static void test_path_errors(void) {
    standard_spec();
    build();
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_move_to(&p, 1, 1);
    CHECK_EQ(txt_glyph_outline(&F, 6, 1, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 1, NAN, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 1, 1, INFINITY, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, NAN, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 0, NAN, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 1, 1e36f, 0, 0, &p), TXT_EINVAL); /* 500e36 is infinite */
    CHECK_EQ(txt_glyph_outline(&F, 2, 3e36f, 0, 0, &p), TXT_EINVAL); /* only y or x of one point */
    CHECK_EQ(txt_glyph_outline(&F, 1, 6e35f, 0, 0, &p), TXT_EINVAL); /* only y: 700 x 6e35 */
    CHECK_EQ(txt_glyph_outline(&F, 2, 2e36f, 0, 0, &p), TXT_EINVAL); /* only x: 200 x 2e36 */
    CHECK_EQ(txt_glyph_outline(NULL, 1, 1, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, 0, NULL), TXT_EINVAL);
    CHECK_EQ(p.error, GFX_OK);
    CHECK_STR(path_str(&p), "M1,1");
    static const struct { int gfx, txt; } m[] = { { GFX_ENOMEM, TXT_ENOMEM }, { GFX_EINVAL, TXT_EINVAL }, { GFX_ELIMIT, TXT_ELIMIT } };
    for (int i = 0; i < 3; i++) {
        p.error = m[i].gfx;
        CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, 0, &p), m[i].txt);
        CHECK_EQ(p.error, m[i].gfx);
        CHECK_EQ(p.npts, 1);
    }
    gfx_path_free(&p);

    /* a path that reaches its size limit half way through a glyph */
    gfx_path_init(&p, &t_al);
    p.pts = malloc(sizeof *p.pts * GFX_PATH_MAX_POINTS);
    p.verbs = malloc(GFX_PATH_MAX_POINTS);
    p.cap_pts = p.cap_verbs = GFX_PATH_MAX_POINTS;
    p.npts = p.nverbs = GFX_PATH_MAX_POINTS - 2;
    p.verbs[p.nverbs - 1] = GFX_MOVE;
    p.pts[p.npts - 1] = (gfx_point){ 7, 8 };
    CHECK_EQ(txt_glyph_outline(&F, 1, 1, 0, 0, &p), TXT_ELIMIT);
    CHECK_EQ(p.error, GFX_OK);
    CHECK_EQ(p.npts, GFX_PATH_MAX_POINTS - 2);
    CHECK_EQ(p.nverbs, GFX_PATH_MAX_POINTS - 2);
    CHECK(p.pts[p.npts - 1].x == 7 && p.pts[p.npts - 1].y == 8);
    gfx_path_free(&p);
}

/* ---- filled with c2o-gfx ---- */

static void test_fill(void) {
    spec_init();
    static const fpt ring[] = {
        { 100, 0, 1 }, { 100, 700, 1 }, { 500, 700, 1 }, { 500, 0, 1 },     /* clockwise */
        { 200, 100, 1 }, { 400, 100, 1 }, { 400, 600, 1 }, { 200, 600, 1 }, /* the counter */
    };
    static const int ends[] = { 3, 7 };
    add_simple(ring, 8, ends, 2, 1, 100);
    cmap_simple();
    build();
    gfx_image im = t_image(64, 96, GFX_A8);
    gfx_canvas cv;
    CHECK_EQ(gfx_canvas_init(&cv, &im, &t_al), GFX_OK);
    gfx_path p;
    gfx_path_init(&p, &t_al);
    CHECK_EQ(txt_glyph_outline(&F, 0, 0.1f, 0.5f, 80, &p), TXT_OK);
    gfx_paint paint = gfx_paint_solid(gfx_color_from_argb(0xFFFFFFFF));
    gfx_fill_path(&cv, &p, GFX_NONZERO, &paint, GFX_BLEND_SRC_OVER);
    CHECK_EQ(cv.error, GFX_OK);
    /* outer 10.5..50.5 x 10..80, inner 20.5..40.5 x 20..70 */
    long sum = 0;
    for (int y = 0; y < 96; y++)
        for (int x = 0; x < 64; x++) {
            int v = im.data[y * im.stride + x], in_y = y >= 10 && y < 80, hole_y = y >= 20 && y < 70;
            int want = 0;
            if (in_y && x > 10 && x < 50) want = 255;
            if (in_y && (x == 10 || x == 50)) want = 128;
            if (hole_y && x > 20 && x < 40) want = 0;
            if (hole_y && (x == 20 || x == 40)) want = 128;
            CHECK(v >= want - 1 && v <= want + 1);
            sum += v;
        }
    CHECK_NEAR(sum / 255.0, 40 * 70 - 20 * 50, 1);
    gfx_path_free(&p);
    gfx_canvas_free(&cv);
    free(im.data);
}

/* ---- hostile files ---- */

/* Everything a caller can do with an opened font. */
static void use_font(const txt_font *f, int all) {
    static gfx_path p;
    static int init;
    if (!init) { gfx_path_init(&p, &t_al); init = 1; }
    static const uint32_t cps[] = { 0, 'A', 'B', 'a', 'b', 'c', 0xfffe, 0xffff, 0x1F600, 0x10FFFF, 0xffffffffu };
    for (unsigned i = 0; i < sizeof cps / sizeof *cps; i++)
        if (txt_glyph_index(f, cps[i]) && txt_glyph_index(f, cps[i]) >= f->num_glyphs) CHECK(0);
    uint32_t n = f->num_glyphs;
    if (!all && n > 16) n = 16;
    for (uint32_t g = 0; g < n; g++) {
        (void)txt_advance(f, g);
        gfx_path_reset(&p);
        int e = txt_glyph_outline(f, g, 0.05f, 1, 2, &p);
        if (e && p.npts) CHECK(0);
    }
    if (all) { gfx_path_free(&p); init = 0; }
}

static void test_truncations(void) {
    for (int long_loca = 0; long_loca < 2; long_loca++) {
        standard_spec();
        S.typo = 1;
        S.long_loca = long_loca;
        build();
        int good = 0;
        for (size_t n = 0; n <= OUT.n; n++) {
            uint8_t *d = malloc(n ? n : 1);
            memcpy(d, OUT.b, n);
            txt_font f;
            (void)txt_font_count(d, n);
            int e = txt_font_open(&f, d, n, 0);
            if (e == TXT_OK) { good++; use_font(&f, 1); }
            else CHECK(e == TXT_EFORMAT);
            free(d);
        }
        CHECK(good >= 1 && good <= 4); /* only the padding can go */
    }
}

static void test_mutations(void) {
    static uint8_t base[4][4096];
    static size_t len[4];
    for (int v = 0; v < 4; v++) {
        standard_spec();
        S.typo = v & 1;
        S.long_loca = v >> 1;
        if (v == 3) S.nhm = 2;
        build();
        CHECK(OUT.n <= sizeof base[0]);
        len[v] = OUT.n;
        memcpy(base[v], OUT.b, OUT.n);
    }
    static const unsigned special[] = { 0, 1, 2, 4, 7, 8, 12, 0x7f, 0xff, 0x100, 0x7fff, 0x8000, 0xfffe, 0xffff };
    long opened = 0;
    for (int it = 0; it < 320000; it++) {
        int v = it & 3;
        size_t n = len[v];
        if (t_rand64() % 8 == 0) n -= t_rand64() % (n / 4);
        uint8_t *d = malloc(n);
        memcpy(d, base[v], n);
        /* mostly past the directory, so that most fonts still open */
        size_t lo = t_rand64() % 4 ? 12 + 16 * 8 : 0;
        int edits = 1 + (int)(t_rand64() % 6);
        for (int k = 0; k < edits; k++) {
            size_t at = lo + t_rand64() % (n - lo - 1);
            switch (t_rand64() % 4) {
            case 0: d[at] = (uint8_t)t_rand64(); break;
            case 1: d[at] ^= (uint8_t)(1u << (t_rand64() % 8)); break;
            case 2: d[at] = (uint8_t)(d[at] + (t_rand64() & 1 ? 1 : -1)); break;
            default: {
                unsigned s = special[t_rand64() % (sizeof special / sizeof *special)];
                d[at] = (uint8_t)(s >> 8);
                d[at + 1] = (uint8_t)s;
            }
            }
        }
        txt_font f;
        if (txt_font_open(&f, d, n, 0) == TXT_OK) { opened++; use_font(&f, 0); }
        free(d);
    }
    standard_spec(); /* free use_font's path */
    build();
    use_font(&F, 1);
    printf("test_text_font: %ld of 320000 mutated fonts opened\n", opened);
    CHECK(opened > 100000);
}

int main(void) {
    test_open();
    test_short_directory();
    test_table_rules();
    test_metrics();
    test_collection();
    test_cmap4();
    test_cmap_choice();
    test_cmap12();
    test_cmap_cut();
    test_simple();
    test_simple_bytes();
    test_encodings();
    test_loca();
    test_glyph_cut();
    test_composite();
    test_limits();
    test_allocator();
    test_path_errors();
    test_fill();
    test_truncations();
    test_mutations();
    CHECK_DONE("test_text_font");
}
