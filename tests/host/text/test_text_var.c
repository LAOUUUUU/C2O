/* c2o-text step T2: variable fonts. Every font here is built in memory
 * (font_build.h, font_var_build.h) and every expected number is worked out
 * by hand in the comments. Our own code, from the OpenType specification. */
#include "gfx_test.h"
#include "font_var_build.h"
#include "text.h"

#define WGHT TXT_TAG('w', 'g', 'h', 't')
#define OPSZ TXT_TAG('o', 'p', 's', 'z')
#define N(a) (int)(sizeof(a) / sizeof *(a))

static fontspec S;
static gvar_spec G;
static fb FVAR, AVAR, GVAR, HVAR, MVAR, OUT;
static txt_font F;
static const var_axis *AX;
static int NAX;

static const var_axis TWO[] = { { "wght", 100, 400, 900 }, { "opsz", 14, 14, 32 } };

/* ---- building ---- */

static void spec_axes(const var_axis *a, int n) {
    memset(&S, 0, sizeof S);
    memset(&G, 0, sizeof G);
    S.upem = 1000;
    AX = a;
    NAX = n;
    G.axes = n;
    FVAR.n = AVAR.n = GVAR.n = HVAR.n = MVAR.n = 0;
    /* a format 4 cmap with only its last segment */
    static const int cmap[] = { 0, 1, 3, 1, 0, 12, 4, 24, 0, 2, 0, 0, 0, 0xffff, 0, 0xffff, 1, 0 };
    for (int i = 0; i < N(cmap); i++) p16(&S.cmap, cmap[i]);
    /* shared tuples: 0 is the heavy end of the first axis, 1 the light end */
    G.nshared = 2;
    G.shared[0][0] = 1;
    G.shared[1][0] = -1;
}

static void spec_new(void) { spec_axes(TWO, 2); }

/* The glyph just written to glyf. */
static int metrics(int adv, int lsb) {
    S.adv[S.nglyphs] = adv;
    S.lsb[S.nglyphs] = lsb;
    S.nhm = S.nglyphs + 1;
    end_glyph(&S);
    return S.nglyphs - 1;
}

static int add_empty(void) { return metrics(500, 0); }

static int add_simple(const fpt *p, int np, const int *ends, int nc, int lsb) {
    simple_glyph(&S.glyf, p, np, ends, nc, 0);
    return metrics(600, lsb);
}

static int add_one(const fpt *p, int np, int lsb) {
    int end = np - 1;
    return add_simple(p, np, &end, 1, lsb);
}

enum { WORDS = 1, XY = 2, SCALE = 8, MORE = 0x20, USE_MY = 0x200, SCALED = 0x800 };
typedef struct { int flags, gi, a1, a2, scale; } comp;

static int add_composite(const comp *c, int n, int xmin, int lsb) {
    fb *g = &S.glyf;
    p16(g, -1); p16(g, xmin); p16(g, 0); p16(g, 0); p16(g, 0);
    for (int i = 0; i < n; i++) {
        p16(g, c[i].flags | WORDS | (i + 1 < n ? MORE : 0));
        p16(g, c[i].gi);
        p16(g, c[i].a1);
        p16(g, c[i].a2);
        if (c[i].flags & SCALE) p16(g, c[i].scale);
    }
    return metrics(700, lsb);
}

/* Variation data for the glyphs, in glyph order. */
static void no_var(void) { end_var(&G); }
static void var(const var_tuple *t, int n) { glyph_var(&G.data, NAX, t, n, NULL, -2); end_var(&G); }
static void var_shared(const var_tuple *t, int n, const int *pts, int npts) {
    glyph_var(&G.data, NAX, t, n, pts, npts);
    end_var(&G);
}
static void var_raw(const uint8_t *p, size_t n) { pbytes(&G.data, p, n); if (G.data.n & 1) p8(&G.data, 0); end_var(&G); }

/* Shared tuple s for all points; dx and dy have n entries. */
#define ALL(s, x, y) { .shared = (s), .npts = -1, .dx = (x), .dy = (y), .ndx = N(x) }
/* Shared tuple s for some points of its own. */
#define SOME(s, p, x, y) { .shared = (s), .npts = N(p), .pts = (p), .dx = (x), .dy = (y), .ndx = N(p) }

static int build(void) {
    fvar_table(&FVAR, AX, NAX);
    if (G.nglyphs) gvar_table(&GVAR, &G, S.nglyphs);
    const var_extra x[] = { { "fvar", &FVAR }, { "avar", &AVAR }, { "gvar", &GVAR }, { "HVAR", &HVAR }, { "MVAR", &MVAR } };
    build_var_font(&S, x, N(x), &OUT);
    return txt_font_open(&F, OUT.b, OUT.n, 0);
}

/* Assembles again without rebuilding the variation tables: after patching. */
static int reassemble(void) {
    const var_extra x[] = { { "fvar", &FVAR }, { "avar", &AVAR }, { "gvar", &GVAR }, { "HVAR", &HVAR }, { "MVAR", &MVAR } };
    build_var_font(&S, x, N(x), &OUT);
    return txt_font_open(&F, OUT.b, OUT.n, 0);
}

/* ---- looking ---- */

static txt_instance at(double w, double o) {
    txt_instance in;
    memset(&in, 0, sizeof in);
    in.coord[0] = (int16_t)f2dot14(w);
    in.coord[1] = (int16_t)f2dot14(o);
    return in;
}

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
    return PS;
}

static const char *draw(const txt_instance *in, uint32_t g) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    int e = txt_glyph_outline_at(&F, in, g, 1, 0, 0, &p);
    if (e) snprintf(PS, sizeof PS, "error %d", e);
    else path_str(&p);
    gfx_path_free(&p);
    return PS;
}

static const char *draw2(double w, double o, uint32_t g) {
    txt_instance in = at(w, o);
    return draw(&in, g);
}

static const char *draw_static(uint32_t g) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    int e = txt_glyph_outline(&F, g, 1, 0, 0, &p);
    if (e) snprintf(PS, sizeof PS, "error %d", e);
    else path_str(&p);
    gfx_path_free(&p);
    return PS;
}

/* The error, after checking that the path was left alone. */
static int draw_err(const txt_instance *in, uint32_t g) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_move_to(&p, 7, 7);
    int e = txt_glyph_outline_at(&F, in, g, 1, 0, 0, &p);
    if (e) CHECK(p.npts == 1 && p.nverbs == 1 && p.error == GFX_OK);
    gfx_path_free(&p);
    return e;
}

static int adv2(double w, double o, uint32_t g) {
    txt_instance in = at(w, o);
    return txt_advance_at(&F, &in, g);
}

/* The points of a glyph's path, for values that %g would round. */
static int points(const txt_instance *in, uint32_t g, gfx_point *out, int max) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    CHECK_EQ(txt_glyph_outline_at(&F, in, g, 1, 0, 0, &p), TXT_OK);
    int n = (int)p.npts < max ? (int)p.npts : max;
    if (n) memcpy(out, p.pts, (size_t)n * sizeof *out);
    gfx_path_free(&p);
    return n;
}

/* ---- the standard font ---- */

static const fpt SQUARE[] = { { 100, 0, 1 }, { 100, 700, 1 }, { 500, 700, 1 }, { 500, 0, 1 } };
static const fpt TRI[] = { { 0, 0, 1 }, { 0, 100, 1 }, { 200, 0, 1 } };
#define SQ0 "M100,0 L100,-700 L500,-700 L500,0 Z"

/* The square's deltas at the heavy end: 4 points, then the 4 phantom points
 * (only the first two move anything): the advance grows by 40. */
static const int SQ_DX[] = { -10, -10, 30, 30, 0, 40, 0, 0 };
static const int SQ_DY[] = { 0, 20, 20, 0, 0, 0, 0, 0 };
/* The triangle: its last point moves right by 40; the advance by 8. */
static const int TRI_DX[] = { 0, 0, 40, 0, 8, 0, 0 };
static const int TRI_DY[] = { 0, 0, 0, 0, 0, 0, 0 };

/* 0 empty, 1 square, 2 triangle, 3 composite of 1 and of 2 halved at 300. */
static void standard_spec(void) {
    spec_new();
    add_empty();
    static const int empty_dx[] = { 0, 50, 0, 0 };
    static const var_tuple e[] = { ALL(0, empty_dx, NULL) };
    var(e, 1);
    add_one(SQUARE, 4, 100);
    static const var_tuple sq[] = { ALL(0, SQ_DX, SQ_DY) };
    var(sq, 1);
    add_one(TRI, 3, 0);
    static const var_tuple tri[] = { ALL(0, TRI_DX, TRI_DY) };
    var(tri, 1);
    comp c[] = { { XY, 1, 0, 0, 0 }, { XY | SCALE, 2, 300, 0, 0x2000 } };
    add_composite(c, 2, 100, 100);
    /* only the second component moves (+20, +10); the advance by 60 */
    static const int pts[] = { 1, 3 };
    static const int dx[] = { 20, 60 }, dy[] = { 10, 0 };
    static const var_tuple co[] = { SOME(0, pts, dx, dy) };
    var(co, 1);
}

/* ---- axes and instances ---- */

static void test_axes(void) {
    standard_spec();
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_axis_count(&F), 2);
    txt_axis a;
    CHECK_EQ(txt_axis_info(&F, 0, &a), TXT_OK);
    CHECK(a.tag == WGHT && a.min == 100 && a.def == 400 && a.max == 900);
    CHECK_EQ(txt_axis_info(&F, 1, &a), TXT_OK);
    CHECK(a.tag == OPSZ && a.min == 14 && a.def == 14 && a.max == 32);
    CHECK_EQ(txt_axis_info(&F, 2, &a), TXT_EINVAL);
    CHECK_EQ(txt_axis_info(&F, 0, NULL), TXT_EINVAL);
    CHECK_EQ(txt_axis_info(NULL, 0, &a), TXT_EINVAL);
    CHECK_EQ(txt_axis_count(NULL), TXT_EINVAL);

    txt_instance in;
    memset(&in, 0x55, sizeof in);
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    for (int i = 0; i < TXT_MAX_AXES; i++) CHECK_EQ(in.coord[i], 0);
    CHECK_EQ(txt_instance_init(NULL, &F), TXT_EINVAL);
    CHECK_EQ(txt_instance_init(&in, NULL), TXT_EINVAL);

    /* (650 - 400) / (900 - 400) = 0.5 */
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 650), TXT_OK);
    CHECK_EQ(in.coord[0], 8192);
    CHECK_EQ(in.coord[1], 0);
    /* (23 - 14) / (32 - 14) = 0.5, and the first axis is kept */
    CHECK_EQ(txt_instance_set(&in, &F, OPSZ, 23), TXT_OK);
    CHECK_EQ(in.coord[0], 8192);
    CHECK_EQ(in.coord[1], 8192);
    static const struct { float v; int want; } w[] = {
        { 250, -8192 },  /* -(400 - 250) / (400 - 100) = -0.5 */
        { 100, -16384 }, { 50, -16384 }, { -1e30f, -16384 }, { 900, 16384 }, { 1000, 16384 }, { 3e38f, 16384 },
        { 400, 0 },
        /* 1/500 in 16.16 is 131.07 -> 131; (131 + 2) >> 2 = 33 */
        { 401, 33 },
        /* -1/300 is -218.45 -> -218; (-218 + 2) >> 2 = -54 */
        { 399, -54 },
        /* -2/300 is -436.9 -> -437; (-437 + 2) >> 2 = -108.75, down to -109 */
        { 398, -109 },
        /* 3/500 is 393.2 -> 393; (393 + 2) >> 2 = 98 */
        { 403, 98 },
    };
    for (int i = 0; i < N(w); i++) {
        CHECK_EQ(txt_instance_set(&in, &F, WGHT, w[i].v), TXT_OK);
        CHECK_EQ(in.coord[0], w[i].want);
    }
    txt_instance was = in;
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'd', 't', 'h'), 1), TXT_EINVAL);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, NAN), TXT_EINVAL);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, INFINITY), TXT_EINVAL);
    CHECK_EQ(txt_instance_set(NULL, &F, WGHT, 1), TXT_EINVAL);
    CHECK_EQ(txt_instance_set(&in, NULL, WGHT, 1), TXT_EINVAL);
    CHECK(!memcmp(&was, &in, sizeof in));

    /* a fractional default, and 16.16 rounding of the value given:
     * 0.5 + 1/65536 of an axis 0..0.5..1 is (1 << 16) / 32768 = 2 -> 1 in 2.14 */
    static const var_axis frac[] = { { "wght", 0, 0.5, 1 } };
    spec_axes(frac, 1);
    add_empty();
    CHECK_EQ(build(), TXT_OK);
    txt_instance_init(&in, &F);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 0.5f + 1.0f / 65536), TXT_OK);
    CHECK_EQ(in.coord[0], 1);
    /* half of 1/65536 rounds up to the same */
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 0.5f + 1.0f / 131072), TXT_OK);
    CHECK_EQ(in.coord[0], 1);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 0.5f + 1.0f / 262144), TXT_OK);
    CHECK_EQ(in.coord[0], 0);

    /* an axis whose numbers are out of order is stuck at its default */
    static const var_axis bad[] = { { "wght", 500, 400, 900 }, { "opsz", 14, 40, 32 }, { "wdth", 50, 100, 200 } };
    spec_axes(bad, 3);
    add_empty();
    CHECK_EQ(build(), TXT_OK);
    txt_instance_init(&in, &F);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 900), TXT_OK);
    CHECK_EQ(txt_instance_set(&in, &F, OPSZ, 14), TXT_OK);
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'd', 't', 'h'), 150), TXT_OK);
    CHECK_EQ(in.coord[0], 0);
    CHECK_EQ(in.coord[1], 0);
    CHECK_EQ(in.coord[2], 8192);
    CHECK_EQ(txt_axis_info(&F, 0, &a), TXT_OK);
    CHECK(a.min == 400 && a.def == 400 && a.max == 400);

    /* axisSize larger than the record: a later version's fields are skipped */
    standard_spec();
    build();
    fb wide = { .n = 0 };
    pbytes(&wide, FVAR.b, 16);
    set16(&wide, 10, 22);
    for (int i = 0; i < 2; i++) { pbytes(&wide, FVAR.b + 16 + 20 * i, 20); p16(&wide, 0xffff); }
    FVAR = wide;
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_EQ(txt_axis_info(&F, 1, &a), TXT_OK);
    CHECK(a.tag == OPSZ && a.max == 32);
    CHECK_STR(draw2(1, 0, 1), "M90,0 L90,-720 L530,-720 L530,0 Z");

    /* not variable: no fvar, or no axes */
    standard_spec();
    build();
    FVAR.n = 0;
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_EQ(txt_axis_count(&F), 0);
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 900), TXT_EINVAL);
    CHECK_STR(draw2(1, 0, 1), SQ0);
    CHECK_EQ(adv2(1, 0, 1), 600);
    standard_spec();
    build();
    set16(&FVAR, 8, 0);
    GVAR.n = 1; /* garbage that must not be read */
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_EQ(txt_axis_count(&F), 0);
    CHECK_STR(draw2(1, 0, 1), SQ0);

    /* more axes than an instance holds: the default still draws */
    static var_axis many[TXT_MAX_AXES + 1];
    for (int i = 0; i <= TXT_MAX_AXES; i++) many[i] = (var_axis){ "wght", 0, 0, 1 };
    spec_axes(many, TXT_MAX_AXES + 1);
    add_one(SQUARE, 4, 100);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_axis_count(&F), TXT_ELIMIT);
    CHECK_EQ(txt_axis_info(&F, 0, &a), TXT_ELIMIT);
    CHECK_EQ(txt_instance_init(&in, &F), TXT_ELIMIT);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, 1), TXT_ELIMIT);
    CHECK_STR(draw2(1, 1, 0), SQ0);
    /* TXT_MAX_AXES are fine, and the last one can be set */
    many[TXT_MAX_AXES - 1].tag = "last";
    spec_axes(many, TXT_MAX_AXES);
    add_empty();
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(txt_axis_count(&F), TXT_MAX_AXES);
    txt_instance_init(&in, &F);
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('l', 'a', 's', 't'), 1), TXT_OK);
    CHECK_EQ(in.coord[TXT_MAX_AXES - 1], 16384);
    CHECK_EQ(in.coord[0], 0);
}

/* ---- avar ---- */

static int set_w(float v) {
    txt_instance in;
    txt_instance_init(&in, &F);
    CHECK_EQ(txt_instance_set(&in, &F, WGHT, v), TXT_OK);
    return in.coord[0];
}

static void test_avar(void) {
    /* the specification's own example */
    static const var_map m[2] = {
        { 6, { { -16384, -16384 }, { -12288, -8192 }, { 0, 0 }, { 6554, 6554 }, { 9830, 14746 }, { 16384, 16384 } } },
        { 0, { { 0, 0 } } },
    };
    standard_spec();
    avar_table(&AVAR, m, 2);
    CHECK_EQ(build(), TXT_OK);
    /* -0.5: -32768 + (-32768 + 49152) * 32768 / 49152 = -21845.3 -> -21845;
     * (-21845 + 2) >> 2 = -5461 */
    CHECK_EQ(set_w(250), -5461);
    /* 0.5: 26216 + (32768 - 26216) * (58984 - 26216) / (39320 - 26216) = 42600;
     * (42600 + 2) >> 2 = 10650 */
    CHECK_EQ(set_w(650), 10650);
    CHECK_EQ(set_w(100), -16384);
    CHECK_EQ(set_w(400), 0);
    CHECK_EQ(set_w(900), 16384);
    CHECK_EQ(set_w(175), -8192); /* -0.75 is a point of the map: -0.5 */
    /* an axis with no map is not changed, even after one with a map */
    txt_instance in;
    txt_instance_init(&in, &F);
    txt_instance_set(&in, &F, OPSZ, 23);
    CHECK_EQ(in.coord[1], 8192);

    /* the second axis has its own map */
    static const var_map second[2] = { { 0, { { 0, 0 } } }, { 4, { { -16384, -16384 }, { 0, 0 }, { 8192, 4096 }, { 16384, 16384 } } } };
    standard_spec();
    avar_table(&AVAR, second, 2);
    CHECK_EQ(build(), TXT_OK);
    txt_instance_init(&in, &F);
    txt_instance_set(&in, &F, OPSZ, 23);
    CHECK_EQ(in.coord[1], 4096);
    CHECK_EQ(set_w(650), 8192);

    /* a map without -1, 0 or 1 changes nothing */
    static const var_map none[4][2] = {
        /* 1 is there but maps to a half */
        { { 3, { { -16384, -16384 }, { 0, 0 }, { 16384, 8192 } } }, { 0, { { 0, 0 } } } },
        { { 3, { { 0, 0 }, { 8192, 4096 }, { 16384, 16384 } } }, { 0, { { 0, 0 } } } },
        { { 3, { { -16384, -16384 }, { 8192, 4096 }, { 16384, 16384 } } }, { 0, { { 0, 0 } } } },
        { { 3, { { -16384, -16384 }, { 0, 0 }, { 8192, 4096 } } }, { 0, { { 0, 0 } } } },
    };
    for (int i = 0; i < 4; i++) {
        standard_spec();
        avar_table(&AVAR, none[i], 2);
        build();
        CHECK_EQ(set_w(650), 8192);
    }
    /* records that go backwards are left out: from 4096 again, then to less */
    static const var_map back[2] = {
        { 6, { { -16384, -16384 }, { 0, 0 }, { 4096, 8192 }, { 4096, 16000 }, { 6000, 100 }, { 16384, 16384 } } },
        { 0, { { 0, 0 } } },
    };
    standard_spec();
    avar_table(&AVAR, back, 2);
    build();
    /* 0.5 between (4096, 8192) and (16384, 16384): 8192 + 4096 * 8192 / 12288 = 10922.7;
     * in 16.16: 32768 + 16384 * 32768 / 49152 = 43690.7 -> 43691; (43691 + 2) >> 2 */
    CHECK_EQ(set_w(650), 10923);

    /* a version we don't read, or another number of axes: ignored */
    standard_spec();
    avar_table(&AVAR, m, 2);
    build();
    set16(&AVAR, 0, 2);
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_EQ(set_w(650), 8192);
    standard_spec();
    avar_table(&AVAR, m, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(set_w(650), 8192);

    /* cut anywhere: refused, and nothing read past it */
    standard_spec();
    avar_table(&AVAR, m, 2);
    build();
    size_t whole = AVAR.n;
    for (size_t n = 1; n < whole; n++) {
        AVAR.n = n;
        CHECK_EQ(reassemble(), TXT_EFORMAT);
    }
}

/* ---- outlines ---- */

static void test_square(void) {
    standard_spec();
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw(NULL, 1), SQ0);
    CHECK_STR(draw2(0, 0, 1), SQ0);
    /* wght 0.5: x 100-5, 100-5, 500+15, 500+15; y 700+10 */
    CHECK_STR(draw2(0.5, 0, 1), "M95,0 L95,-710 L515,-710 L515,0 Z");
    CHECK_STR(draw2(1, 0, 1), "M90,0 L90,-720 L530,-720 L530,0 Z");
    /* a peak on the heavy side does nothing on the light side */
    CHECK_STR(draw2(-0.5, 0, 1), SQ0);
    /* the other axis has no tuple here */
    CHECK_STR(draw2(0, 1, 1), SQ0);
    /* advance from the phantom points: 600 + 0.5 * 40 */
    CHECK_EQ(adv2(0.5, 0, 1), 620);
    CHECK_EQ(adv2(1, 0, 1), 640);
    CHECK_EQ(adv2(-1, 0, 1), 600);
    CHECK_EQ(adv2(1, 0, 0), 550);  /* an empty glyph's advance varies too */
    CHECK_STR(draw2(1, 0, 0), "");
    CHECK_EQ(adv2(1, 0, 4), 0);
    CHECK_EQ(txt_advance_at(NULL, NULL, 1), 0);

    /* scaled and placed: 90 * 0.5 + 10, 720 * -0.5 + 20 */
    gfx_path p;
    gfx_path_init(&p, &t_al);
    txt_instance in = at(1, 0);
    CHECK_EQ(txt_glyph_outline_at(&F, &in, 1, 0.5f, 10, 20, &p), TXT_OK);
    CHECK_STR(path_str(&p), "M55,20 L55,-340 L275,-340 L275,20 Z");
    CHECK_EQ(txt_glyph_outline_at(&F, &in, 4, 1, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline_at(&F, &in, 1, NAN, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline_at(NULL, &in, 1, 1, 0, 0, &p), TXT_EINVAL);
    CHECK_EQ(txt_glyph_outline_at(&F, &in, 1, 1, 0, 0, NULL), TXT_EINVAL);
    gfx_path_free(&p);

    /* the left phantom point moves the origin: everything shifts by -20, and
     * the advance is 600 + (60 - 20) */
    spec_new();
    add_one(SQUARE, 4, 100);
    static const int dx[] = { 0, 0, 0, 0, 20, 60, 0, 0 }, dy[] = { 0, 0, 0, 0, 0, 0, 9, 9 };
    static const var_tuple t[] = { ALL(0, dx, dy) };
    var(t, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw2(1, 0, 0), "M80,0 L80,-700 L480,-700 L480,0 Z");
    CHECK_EQ(adv2(1, 0, 0), 640);

    /* the left side bearing still places the outline: lsb 130 is 30 right */
    spec_new();
    add_one(SQUARE, 4, 130);
    var(t, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw2(1, 0, 0), "M110,0 L110,-700 L510,-700 L510,0 Z");
}

/* One point, so that one number is read back: x = 100 + delta. */
static double one_x(const txt_instance *in) {
    gfx_point pt[8];
    CHECK_EQ(points(in, 0, pt, 8), 4);
    return pt[0].x;
}

/* Square glyph 0 with one tuple of embedded peak and region; every point
 * moves by d. */
static void region_font(const double *peak, const double *start, const double *end, int d) {
    spec_new();
    add_one(SQUARE, 4, 100);
    static int dx[8];
    for (int i = 0; i < 8; i++) dx[i] = i < 4 ? d : 0;
    var_tuple t = ALL(-1, dx, NULL);
    for (int a = 0; a < 2; a++) {
        t.peak[a] = peak[a];
        if (start) { t.start[a] = start[a]; t.end[a] = end[a]; t.intermediate = 1; }
    }
    var(&t, 1);
    CHECK_EQ(build(), TXT_OK);
}

static void check_at(double w, double o, double want) {
    txt_instance in = at(w, o);
    CHECK_NEAR(one_x(&in), want, 0);
}

static void test_regions(void) {
    static const double light[] = { -1, 0 }, both[] = { 1, 1 };
    region_font(light, NULL, NULL, 100);
    check_at(-0.5, 0, 150);
    check_at(-1, 0, 200);
    check_at(0.5, 0, 100);
    /* two axes: the scalars multiply, 0.5 * 0.25 */
    region_font(both, NULL, NULL, 100);
    check_at(0.5, 0.25, 112.5);
    check_at(0.5, 0, 100);
    check_at(1, 1, 200);

    /* an intermediate region: 0.25 .. 0.5 .. 1 */
    static const double p[] = { 0.5, 0 }, s[] = { 0.25, 0 }, e[] = { 1, 0 };
    region_font(p, s, e, 100);
    check_at(0.125, 0, 100);
    check_at(0.25, 0, 100);
    check_at(0.375, 0, 150); /* half way up */
    check_at(0.5, 0, 200);
    check_at(0.75, 0, 150);  /* half way down */
    check_at(1, 0, 100);
    /* on the light side */
    static const double pn[] = { -0.5, 0 }, sn[] = { -1, 0 }, en[] = { -0.25, 0 };
    region_font(pn, sn, en, 100);
    check_at(-0.375, 0, 150);
    check_at(-0.75, 0, 150);
    check_at(-0.125, 0, 100);
    check_at(0.5, 0, 100);

    /* the scalar is 16.16, rounded: 4096 / 12288 = 21845.33 -> 21845, so
     * 100 + 30000 * 21845 / 65536 */
    static const double third[] = { 0.75, 0 };
    region_font(third, NULL, NULL, 30000);
    check_at(0.25, 0, (float)(100 + 30000 * 21845 / 65536.0));
    /* 8192 / 12288 = 43690.67 -> 43691 */
    check_at(0.5, 0, (float)(100 + 30000 * 43691 / 65536.0));
    /* two axes, each rounded: 43691 * 21845 / 65536 = 14563.4 -> 14563 */
    static const double third2[] = { 0.75, 0.75 };
    region_font(third2, NULL, NULL, 30000);
    check_at(0.5, 0.25, (float)(100 + 30000 * 14563 / 65536.0));
    /* 43691 * 43691 / 65536 = 29127.6 -> 29128 */
    check_at(0.5, 0.5, (float)(100 + 30000 * 29128 / 65536.0));

    /* a region that isn't in order leaves the axis out: scalar 1 */
    static const double bs[] = { 0.75, 0 }, be[] = { 1, 0 }; /* start > peak */
    region_font(p, bs, be, 100);
    check_at(0.125, 0, 200);
    static const double cs[] = { 0, 0 }, ce[] = { 0.25, 0 };  /* peak > end */
    region_font(p, cs, ce, 100);
    check_at(0.125, 0, 200);
    static const double ds[] = { -1, 0 }, de[] = { 1, 0 };    /* across zero */
    region_font(p, ds, de, 100);
    check_at(0.125, 0, 200);
    check_at(-0.125, 0, 200);
    /* ... unless the peak is zero, which leaves it out as well */
    static const double zp[] = { 0, 1 }, zs[] = { -1, 0 }, ze[] = { 1, 1 };
    region_font(zp, zs, ze, 100);
    check_at(0.125, 0.5, 150);
    /* peak zero with a start above it is in order for no one, and ignored */
    static const double ys[] = { 0.5, 0 }, ye[] = { 1, 1 };
    region_font(zp, ys, ye, 100);
    check_at(0.125, 0.5, 150);

    /* two tuples add up: 100 + 0.5 * 10 + 0.25 * -8 */
    spec_new();
    add_one(SQUARE, 4, 100);
    static const int a[] = { 10, 10, 10, 10, 0, 0, 0, 0 }, b[] = { -8, -8, -8, -8, 0, 0, 0, 0 };
    var_tuple t[] = { ALL(0, a, NULL), ALL(-1, b, NULL) };
    t[1].peak[1] = 1;
    var(t, 2);
    CHECK_EQ(build(), TXT_OK);
    check_at(0.5, 0.25, 103);
}

/* ---- packed numbers ---- */

/* n points at (10 * i, 0), all on the curve, in one contour. */
static int line_glyph(int n) {
    static uint8_t b[512];
    size_t k = 0;
    fb *g = &S.glyf;
    p16(g, 1); p16(g, 0); p16(g, 0); p16(g, 10 * (n - 1)); p16(g, 0);
    p16(g, n - 1); p16(g, 0);
    for (int i = 0; i < n; i++) b[k++] = 0x21; /* on, y the same, x a word */
    pbytes(g, b, k);
    for (int i = 0; i < n; i++) p16(g, i ? 10 : 0);
    return metrics(600, 0);
}

static gfx_point PT[1024];

/* x of point i of glyph g at the heavy end. */
static void line_x(uint32_t g, int n, const int *want) {
    txt_instance in = at(1, 0);
    CHECK_EQ(points(&in, g, PT, 1024), n);
    for (int i = 0; i < n; i++) CHECK_NEAR(PT[i].x, want[i], 0);
}

static void test_packed(void) {
    static int want[600], all_x[604], all_y[604];
    /* 300 points, every delta explicit: zeros, bytes and words, in runs that
     * cross from x into y */
    spec_new();
    line_glyph(300);
    for (int i = 0; i < 304; i++) { all_x[i] = i % 3 == 0 ? 0 : i % 3 == 1 ? 5 : 1000; all_y[i] = 7; }
    for (int i = 0; i < 300; i++) want[i] = 10 * i + all_x[i] - 0;
    var_tuple t = { .shared = 0, .npts = -1, .dx = all_x, .dy = all_y, .ndx = 304 };
    all_x[300] = 0; /* the left phantom stays */
    all_x[303] = 5; /* a run of bytes goes on from the x into the y deltas */
    var(&t, 1);
    CHECK_EQ(build(), TXT_OK);
    line_x(0, 300, want);
    txt_instance in = at(1, 0);
    points(&in, 0, PT, 1024);
    CHECK_NEAR(PT[299].y, -7, 0);

    /* point lists: a two-byte count, several runs, bytes and words. Every
     * point but 1 is listed (299 > 127). */
    static int list[299], dx[299], dy[299];
    for (int run = 1; run <= 128; run += 127)
        for (int words = 0; words < 2; words++) {
            spec_new();
            line_glyph(300);
            int n = 0;
            for (int i = 0; i < 300; i++)
                if (i != 1) { list[n] = i; dx[n] = i; dy[n] = 0; n++; }
            CHECK_EQ(n, 299);
            var_tuple v = { .shared = 0, .npts = n, .pts = list, .dx = dx, .dy = dy, .ndx = n, .words = words, .run = run };
            var(&v, 1);
            CHECK_EQ(build(), TXT_OK);
            /* point 1 is inferred: between 0 (moved 0) and 2 (moved 2) */
            for (int i = 0; i < 300; i++) want[i] = 11 * i;
            line_x(0, 300, want);
        }

    /* shared point numbers for two tuples, a private list for the third */
    spec_new();
    line_glyph(4);
    static const int sp[] = { 0, 3 }, pp[] = { 1, 2 };
    static const int d1[] = { 100, 100 }, d2[] = { 20, 20 }, d3[] = { 1, 2 };
    var_tuple s[] = {
        { .shared = 0, .npts = -2, .dx = d1, .ndx = 2 },
        SOME(0, pp, d3, NULL),
        { .shared = 0, .npts = -2, .dx = d2, .ndx = 2 },
    };
    var_shared(s, 3, sp, 2);
    CHECK_EQ(build(), TXT_OK);
    /* 120 on the ends and, inferred, between them; then the third tuple's 1
     * and 2, with point 0 inferred as 1 and point 3 as 2 (beyond the span) */
    static const int w2[] = { 121, 131, 142, 152 };
    line_x(0, 4, w2);

    /* shared "all points" */
    spec_new();
    line_glyph(2);
    static const int q[] = { 1, 2, 0, 0, 0, 0 };
    var_tuple u = { .shared = 0, .npts = -2, .dx = q, .ndx = 6 };
    var_shared(&u, 1, NULL, -1);
    CHECK_EQ(build(), TXT_OK);
    static const int w3[] = { 1, 12 };
    line_x(0, 2, w3);

    /* a point listed twice gets both deltas, also a phantom point */
    spec_new();
    line_glyph(2);
    static const int r[] = { 1, 1, 3, 3 }, rd[] = { 5, 6, 7, 8 };
    var_tuple v = SOME(0, r, rd, NULL);
    var(&v, 1);
    CHECK_EQ(build(), TXT_OK);
    static const int w4[] = { 11, 21 }; /* point 0 is inferred from point 1 alone */
    line_x(0, 2, w4);
    CHECK_EQ(adv2(1, 0, 0), 615);

    /* an empty list: nothing moves. Its count takes two bytes. */
    spec_new();
    line_glyph(2);
    static const uint8_t none[] = { 0, 1, 0, 8, 0, 2, 0x20, 0, 0x80, 0 };
    var_raw(none, sizeof none);
    CHECK_EQ(build(), TXT_OK);
    static const int w5[] = { 0, 10 };
    line_x(0, 2, w5);
}

/* ---- inferred deltas ---- */

static void test_iup(void) {
    /* contour A: a square of 8 points, 0 and 4 (opposite corners) given;
     * B: none given; C: one given; D and E: two given at the same place */
    static const fpt p[] = {
        { 0, 0, 1 }, { 50, 0, 1 }, { 100, 0, 1 }, { 100, 50, 1 }, { 100, 100, 1 }, { 50, 100, 1 }, { 0, 100, 1 },
        { 0, 50, 1 },
        { 200, 0, 1 }, { 200, 10, 1 }, { 210, 0, 1 },
        { 300, 0, 1 }, { 300, 10, 1 }, { 310, 0, 1 },
        { 400, 0, 1 }, { 400, 0, 1 }, { 400, 30, 1 },
        { 500, 0, 1 }, { 500, 0, 1 }, { 500, 30, 1 },
        /* F: given at x 620 and 680; the others are outside them */
        { 620, 0, 1 }, { 600, 5, 1 }, { 680, 0, 1 }, { 700, 5, 1 },
    };
    static const int ends[] = { 7, 10, 13, 16, 19, 23 };
    static const int list[] = { 0, 4, 12, 14, 15, 17, 18, 20, 22 };
    static const int dx[] = { 10, 30, 5, 6, 6, 6, 7, 2, 9 };
    static const int dy[] = { 4, 8, -5, 3, 3, 3, 4, 1, 1 };
    spec_new();
    add_simple(p, 24, ends, 6, 0);
    var_tuple t = SOME(0, list, dx, dy);
    var(&t, 1);
    CHECK_EQ(build(), TXT_OK);
    static const struct { float x, y; } want[24] = {
        { 10, 4 },   { 70, 4 },    { 130, 4 },  { 130, 56 },  /* A: 0..3 */
        { 130, 108 }, { 70, 108 }, { 10, 108 }, { 10, 56 },   /* A: 4..7 */
        { 200, 0 },  { 200, 10 },  { 210, 0 },                /* B */
        { 305, -5 }, { 305, 5 },   { 315, -5 },               /* C */
        { 406, 3 },  { 406, 3 },   { 406, 33 },               /* D: same delta */
        /* E: same place, x differs (6, 7) and y differs (3, 4): 0 for both */
        { 506, 3 },  { 507, 4 },   { 500, 30 },
        /* F: 620 moves (2, 1), 680 moves (9, 1); 600 is below, 700 above.
         * y: both at 0 with delta 1 */
        { 622, 1 },  { 602, 6 },   { 689, 1 },  { 709, 6 },
    };
    txt_instance in = at(1, 0);
    CHECK_EQ(points(&in, 0, PT, 1024), 24);
    for (int i = 0; i < 24; i++) {
        CHECK_NEAR(PT[i].x, want[i].x, 0);
        CHECK_NEAR(PT[i].y, -want[i].y, 0);
    }
    /* half way: inferred deltas are scaled like given ones */
    in = at(0.5, 0);
    points(&in, 0, PT, 1024);
    CHECK_NEAR(PT[1].x, 60, 0);
    CHECK_NEAR(PT[1].y, -2, 0);

    /* a proportion that isn't exact: x 1 between 0 (moved 0) and 3 (moved 10).
     * (1 << 30) / 3 = 357913941.33 -> 357913941, and 10 * that >> 14 is
     * 218453.33 -> 218453 in 16.16 */
    static const fpt l[] = { { 0, 0, 1 }, { 1, 0, 1 }, { 3, 0, 1 } };
    static const int two[] = { 0, 2 }, mv[] = { 0, 10 }, back[] = { 10, 0 };
    spec_new();
    add_one(l, 3, 0);
    var_tuple u = SOME(0, two, mv, NULL);
    var(&u, 1);
    CHECK_EQ(build(), TXT_OK);
    in = at(1, 0);
    points(&in, 0, PT, 1024);
    CHECK_NEAR(PT[1].x, (float)(1 + 218453 / 65536.0), 0);
    /* the other way round the same delta: 10 - 218453.33/65536 is left */
    spec_new();
    add_one(l, 3, 0);
    var_tuple u2 = SOME(0, two, back, NULL);
    var(&u2, 1);
    CHECK_EQ(build(), TXT_OK);
    points(&in, 0, PT, 1024);
    CHECK_NEAR(PT[1].x, (float)(1 + 10 - 218453 / 65536.0), 0);

    /* each tuple infers from the default places, not from the moved ones.
     * Tuple 1 moves point 0 by 100. Tuple 2 gives points 0 and 2 (deltas 0 and
     * 4): point 1 at x 5 of 0..10 gets 2, whatever tuple 1 did. */
    static const fpt m[] = { { 0, 0, 1 }, { 5, 0, 1 }, { 10, 0, 1 } };
    static const int first[] = { 0, 1, 2 }, a[] = { 100, 0, 0 }, ends2[] = { 0, 2 }, b[] = { 0, 4 };
    spec_new();
    add_one(m, 3, 0);
    var_tuple v[] = { SOME(0, first, a, NULL), SOME(0, ends2, b, NULL) };
    var(v, 2);
    CHECK_EQ(build(), TXT_OK);
    static const int w[] = { 100, 7, 14 };
    line_x(0, 3, w);

    /* a tuple that lists only phantom points moves no point */
    static const int ph[] = { 4 }, phd[] = { 50 };
    spec_new();
    add_one(m, 3, 0);
    var_tuple x = SOME(0, ph, phd, NULL);
    var(&x, 1);
    CHECK_EQ(build(), TXT_OK);
    static const int w0[] = { 0, 5, 10 };
    line_x(0, 3, w0);
    CHECK_EQ(adv2(1, 0, 0), 650);
}

/* ---- composites ---- */

static void test_composite(void) {
    standard_spec();
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw(NULL, 3), "M100,0 L100,-700 L500,-700 L500,0 Z M300,0 L300,-50 L400,0 Z");
    /* at 1: the square varies itself and is not moved; the triangle's last
     * point is at 240, halved to 120, offset (320, 10) */
    CHECK_STR(draw2(1, 0, 3), "M90,0 L90,-720 L530,-720 L530,0 Z M320,-10 L320,-60 L440,-10 Z");
    /* at 0.5: 200 + 20 = 220 -> 110, offset (310, 5) */
    CHECK_STR(draw2(0.5, 0, 3), "M95,0 L95,-710 L515,-710 L515,0 Z M310,-5 L310,-55 L420,-5 Z");
    CHECK_EQ(adv2(1, 0, 3), 760);

    /* a scaled offset is scaled with the delta in it: (320, 10) / 2 */
    spec_new();
    add_one(TRI, 3, 0);
    no_var();
    comp c[] = { { XY | SCALE | SCALED, 0, 300, 0, 0x2000 } };
    add_composite(c, 1, 0, 0);
    static const int dx[] = { 20, 0, 0, 0, 0 }, dy[] = { 10, 0, 0, 0, 0 };
    var_tuple t = ALL(0, dx, dy);
    var(&t, 1);
    /* a composite of that composite: moved again, on each level */
    comp c2[] = { { XY, 1, 100, 0, 0 } };
    add_composite(c2, 1, 0, 0);
    static const int d2[] = { 7, 0, 0, 0, 0 };
    var_tuple t2 = ALL(0, d2, NULL);
    var(&t2, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw2(1, 0, 1), "M160,-5 L160,-55 L260,-5 Z");
    CHECK_STR(draw2(1, 0, 2), "M267,-5 L267,-55 L367,-5 Z");

    /* a composite with no data of its own: its components still vary */
    spec_new();
    add_one(SQUARE, 4, 100);
    static const var_tuple sq[] = { ALL(0, SQ_DX, SQ_DY) };
    var(sq, 1);
    comp one = { XY, 0, 0, 0, 0 };
    add_composite(&one, 1, 100, 100);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw2(1, 0, 1), "M90,0 L90,-720 L530,-720 L530,0 Z");
    CHECK_EQ(adv2(1, 0, 1), 700);

    /* USE_MY_METRICS: the marked component's phantom points, not the
     * composite's own. Own: left +1, right +3. Component 0 (the square):
     * left 0, right +40. Component 1: left +20, right +90. The last marked
     * one wins. */
    static const int p1[] = { 4, 4, 4, 20, 90, 0, 0 };
    static const int own[] = { 0, 0, 1, 3, 0, 0 };
    for (int which = 0; which < 4; which++) {
        spec_new();
        add_one(SQUARE, 4, 100);
        var(sq, 1);
        add_one(TRI, 3, 0);
        var_tuple b = ALL(0, p1, NULL);
        var(&b, 1);
        comp m[] = { { XY | (which & 1 ? USE_MY : 0), 0, 0, 0, 0 }, { XY | (which & 2 ? USE_MY : 0), 1, 0, 0, 0 } };
        add_composite(m, 2, 100, 100);
        var_tuple o = ALL(0, own, NULL);
        var(&o, 1);
        CHECK_EQ(build(), TXT_OK);
        static const int advance[] = { 702, 740, 770, 770 };
        CHECK_EQ(adv2(1, 0, 2), advance[which]);
        gfx_point pt[16];
        txt_instance in = at(1, 0);
        points(&in, 2, pt, 16);
        /* origin: the square's point 0 is at 90 */
        static const int x0[] = { 89, 90, 70, 70 };
        CHECK_NEAR(pt[0].x, x0[which], 0);
    }
    /* the component lent from may be empty: its left phantom point (+20)
     * still moves the origin */
    spec_new();
    add_empty();
    static const int lx[] = { 20, 50, 0, 0 };
    var_tuple lt = ALL(0, lx, NULL);
    var(&lt, 1);
    add_one(SQUARE, 4, 100);
    no_var();
    comp lend[] = { { XY, 1, 0, 0, 0 }, { XY | USE_MY, 0, 0, 0, 0 } };
    add_composite(lend, 2, 100, 100);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw2(1, 0, 2), "M80,0 L80,-700 L480,-700 L480,0 Z");
    CHECK_EQ(adv2(1, 0, 2), 730);

    /* a composite that marks itself: the depth limit stops it */
    spec_new();
    add_empty();
    no_var();
    comp self = { XY | USE_MY, 1, 0, 0, 0 };
    add_composite(&self, 1, 0, 0);
    static const int sx[] = { 0, 0, 5, 0, 0 };
    var_tuple s = ALL(0, sx, NULL);
    var(&s, 1);
    CHECK_EQ(build(), TXT_OK);
    txt_instance in = at(1, 0);
    CHECK_EQ(draw_err(&in, 1), TXT_ELIMIT);
    CHECK_EQ(adv2(1, 0, 1), 700);

    /* eight composites deep is fine for the advance, nine is not */
    spec_new();
    add_empty();
    static const int ex[] = { 0, 30, 0, 0 };
    var_tuple et = ALL(0, ex, NULL);
    var(&et, 1);
    for (int i = 0; i < 9; i++) {
        comp k = { XY | USE_MY, i, 0, 0, 0 };
        add_composite(&k, 1, 0, 0);
        no_var();
    }
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(adv2(1, 0, 8), 730);
    CHECK_EQ(adv2(1, 0, 9), 700);
    CHECK_STR(draw2(1, 0, 8), "");
    CHECK_EQ(draw_err(&in, 9), TXT_ELIMIT);

    /* broken composites, seen by the variation pass */
    static const struct { int nc, gi, cut, err; } bad[] = {
        { 1, 9, 0, TXT_EFORMAT }, { 1, 0, 1, TXT_EFORMAT }, { TXT_MAX_COMPONENTS, 0, 0, TXT_OK },
        { TXT_MAX_COMPONENTS + 1, 0, 0, TXT_ELIMIT },
    };
    static comp many[TXT_MAX_COMPONENTS + 1];
    for (int i = 0; i < N(bad); i++) {
        spec_new();
        add_empty();
        no_var();
        for (int k = 0; k < bad[i].nc; k++) many[k] = (comp){ XY, bad[i].gi, 0, 0, 0 };
        add_composite(many, bad[i].nc, 0, 0);
        if (bad[i].cut) S.loca[S.nglyphs] -= 2;
        var_tuple q = ALL(0, sx, NULL);
        var(&q, 1);
        CHECK_EQ(build(), TXT_OK);
        if (bad[i].err == TXT_OK) {
            static int zx[TXT_MAX_COMPONENTS + 4];
            G.nglyphs = 1;
            G.data.n = 0;
            zx[TXT_MAX_COMPONENTS + 1] = 9;
            var_tuple z = ALL(0, zx, NULL);
            var(&z, 1);
            CHECK_EQ(build(), TXT_OK);
            CHECK_EQ(adv2(1, 0, 1), 709);
        }
        CHECK_EQ(draw_err(&in, 1), bad[i].err);
        if (bad[i].err) CHECK_EQ(adv2(1, 0, 1), 700);
    }
}

/* ---- HVAR ---- */

static const var_region REG[] = {
    { { { 0, 1, 1 } } },     /* 0: the heavy side */
    { { { -1, -1, 0 } } },   /* 1: the light side */
};

static void test_hvar(void) {
    /* without a map, glyph ids are rows. Glyph 1: words 300 (heavy), byte -20
     * (light). Phantom points say 640; HVAR wins. */
    static const int d[] = { 10, 0, 300, -20, -25, 0, -2000, 100 };
    var_data data = { .items = 4, .words = 1, .nregions = 2, .regions = { 0, 1 }, .deltas = d };
    standard_spec();
    hvar_table(&HVAR, 2, REG, 2, &data, 1, NULL);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(adv2(1, 0, 0), 510);
    CHECK_EQ(adv2(1, 0, 1), 900);
    CHECK_EQ(adv2(0.5, 0, 1), 750);
    CHECK_EQ(adv2(-1, 0, 1), 580);
    CHECK_EQ(adv2(0, 1, 1), 600);
    CHECK_STR(draw2(1, 0, 1), "M90,0 L90,-720 L530,-720 L530,0 Z");
    /* halves round up: 600 - 12.5 -> 588, 600 + 12.5 */
    CHECK_EQ(adv2(0.5, 0, 2), 588);
    /* below zero and above 65535 */
    CHECK_EQ(adv2(1, 0, 3), 0);
    S.adv[3] = 65500;
    reassemble();
    CHECK_EQ(adv2(-1, 0, 3), 65535);
    CHECK_EQ(txt_advance_at(&F, NULL, 3), 65500);

    /* maps: each entry size and both formats; past the end, the last entry */
    static const uint32_t pairs[] = { 0, 2, 1, 0 };
    static const int one[] = { 11, 22, 33 }, two[] = { 44 };
    var_data many[] = {
        { .items = 3, .words = 0, .nregions = 1, .regions = { 0 }, .deltas = one },
        { .items = 1, .words = 1, .nregions = 1, .regions = { 0 }, .deltas = two },
    };
    for (int format = 0; format < 2; format++)
        for (int size = 1; size <= 4; size++) {
            var_index_map map = { format, size, 2, 2, pairs };
            standard_spec();
            hvar_table(&HVAR, 2, REG, 2, many, 2, &map);
            CHECK_EQ(build(), TXT_OK);
            CHECK_EQ(adv2(1, 0, 0), 533); /* row 2 of data 0 */
            CHECK_EQ(adv2(1, 0, 1), 644); /* row 0 of data 1 */
            CHECK_EQ(adv2(1, 0, 3), 744); /* past the map */
        }
    /* 16 inner bits */
    static const uint32_t wide[] = { 1, 0 };
    var_index_map map = { 0, 4, 16, 1, wide };
    standard_spec();
    hvar_table(&HVAR, 2, REG, 2, many, 2, &map);
    CHECK_EQ(build(), TXT_OK);
    CHECK_EQ(adv2(1, 0, 1), 644);

    /* no variation: an empty map, 0xFFFF/0xFFFF, a NULL data offset */
    static const uint32_t ffff[] = { 0xffff, 0xffff };
    var_index_map empty = { 0, 4, 16, 0, ffff }, nothing = { 0, 4, 16, 1, ffff };
    var_data hole[] = { { .deltas = NULL }, many[1] };
    for (int i = 0; i < 3; i++) {
        standard_spec();
        hvar_table(&HVAR, 2, REG, 2, i == 2 ? hole : many, 2, i == 0 ? &empty : i == 1 ? &nothing : NULL);
        CHECK_EQ(build(), TXT_OK);
        CHECK_EQ(adv2(1, 0, 1), 600);
    }

    /* broken data keeps the default advance. The same table, one field wrong
     * at a time; offsets are inside HVAR: store at 20, region list at
     * 20 + 12 = 32, data 0 after 2 regions of 2 axes at 32 + 28 = 60. */
    standard_spec();
    hvar_table(&HVAR, 2, REG, 2, &data, 1, NULL);
    build();
    fb good = HVAR;
    /* the layout above, checked against the table */
    CHECK_EQ(good.b[20] << 8 | good.b[21], 1);
    CHECK_EQ(good.b[25], 12);        /* region list at store + 12 */
    CHECK_EQ(good.b[31], 40);        /* data at store + 40 */
    CHECK_EQ(good.b[33], 2);         /* axisCount */
    CHECK_EQ(good.b[61], 4);         /* itemCount */
    static const struct { size_t at; int size; uint32_t v; } patch[] = {
        { 20, 2, 2 }, { 22, 4, 0xfffff0 }, { 26, 2, 0 }, { 26, 2, 0xffff }, { 28, 4, 0xfffff0 },
        { 32, 2, 1 }, { 34, 2, 0xffff }, { 60, 2, 1 }, { 62, 2, 3 }, { 62, 2, 0x8001 }, { 64, 2, 0xffff },
        { 66, 2, 2 },
    };
    for (int i = 0; i < N(patch); i++) {
        HVAR = good;
        if (patch[i].size == 2) set16(&HVAR, patch[i].at, patch[i].v);
        else set32(&HVAR, patch[i].at, patch[i].v);
        CHECK_EQ(reassemble(), TXT_OK);
        CHECK_EQ(adv2(1, 0, 1), 600);
    }
    /* bad maps */
    var_index_map m2 = { 0, 2, 2, 2, pairs };
    standard_spec();
    hvar_table(&HVAR, 2, REG, 2, many, 2, &m2);
    build();
    good = HVAR;
    size_t mat = (size_t)good.b[11] | (size_t)good.b[10] << 8;
    HVAR.b[mat] = 2; /* a format we don't know */
    reassemble();
    CHECK_EQ(adv2(1, 0, 1), 600);
    HVAR = good;
    set16(&HVAR, mat + 2, 0xffff); /* a count beyond the table: glyph 1's entry is
                                    * there, glyph 3's isn't */
    reassemble();
    CHECK_EQ(adv2(1, 0, 1), 644);
    CHECK_EQ(adv2(1, 0, 3), 700);
    for (size_t n = 20; n < good.n; n++) { /* cut anywhere after the header */
        HVAR = good;
        HVAR.n = n;
        if (mat > n) { CHECK_EQ(reassemble(), TXT_EFORMAT); continue; }
        CHECK_EQ(reassemble(), TXT_OK);
        int a = adv2(1, 0, 1);
        CHECK(a == 600 || a == 644);
    }
}

/* ---- MVAR ---- */

static void test_mvar(void) {
    static const int d[] = { 101, -51, 21, 32000, -32000, 0 };
    var_data data = { .items = 6, .words = 1, .nregions = 1, .regions = { 0 }, .deltas = d };
    static const var_value v[] = { { "hasc", 0, 0 }, { "hdsc", 0, 1 }, { "hlgp", 0, 2 }, { "xhgt", 0, 3 } };
    for (int record = 8; record <= 12; record += 4) {
        standard_spec();
        S.typo = 1;
        mvar_table(&MVAR, record, v, 4, 2, REG, 2, &data, 1);
        CHECK_EQ(build(), TXT_OK);
        txt_metrics m;
        txt_instance in = at(1, 0);
        txt_metrics_at(&F, &in, &m);
        CHECK(m.ascent == 801 && m.descent == -251 && m.line_gap == 71);
        in = at(0.5, 0);
        txt_metrics_at(&F, &in, &m);
        /* halves round up: 750.5, -225.5, 60.5 */
        CHECK(m.ascent == 751 && m.descent == -225 && m.line_gap == 61);
        txt_metrics_at(&F, NULL, &m);
        CHECK(m.ascent == 700 && m.descent == -200 && m.line_gap == 50);
        in = at(-1, 0);
        txt_metrics_at(&F, &in, &m);
        CHECK(m.ascent == 700 && m.descent == -200 && m.line_gap == 50);
    }
    /* hasc is OS/2's sTypoAscender: hhea's values stay */
    standard_spec();
    mvar_table(&MVAR, 8, v, 4, 2, REG, 2, &data, 1);
    CHECK_EQ(build(), TXT_OK);
    txt_metrics m;
    txt_instance in = at(1, 0);
    txt_metrics_at(&F, &in, &m);
    CHECK(m.ascent == 900 && m.descent == -250 && m.line_gap == 10);
    /* clamped to 16 bits; a missing tag and a broken record keep the value */
    static const var_value big[] = { { "hasc", 0, 3 }, { "hdsc", 0, 4 }, { "hlgp", 9, 0 } };
    static const int huge[] = { 0, 0, 0, 32500, -32700, 0 };
    var_data h = { .items = 6, .words = 1, .nregions = 1, .regions = { 0 }, .deltas = huge };
    standard_spec();
    S.typo = 1;
    mvar_table(&MVAR, 8, big, 3, 2, REG, 2, &h, 1);
    CHECK_EQ(build(), TXT_OK);
    txt_metrics_at(&F, &in, &m);
    CHECK(m.ascent == 32767 && m.descent == -32768 && m.line_gap == 50);
    /* no records */
    standard_spec();
    S.typo = 1;
    mvar_table(&MVAR, 8, big, 0, 2, REG, 2, &h, 1);
    set16(&MVAR, 10, 0);
    set16(&MVAR, 6, 0);
    CHECK_EQ(build(), TXT_OK);
    txt_metrics_at(&F, &in, &m);
    CHECK(m.ascent == 700);
    txt_metrics_at(NULL, &in, &m);
    CHECK(m.ascent == 0 && m.descent == 0 && m.line_gap == 0);
    txt_metrics_at(&F, &in, NULL);
}

/* ---- the default instance ---- */

static void test_default(void) {
    standard_spec();
    S.typo = 1;
    build();
    /* garbage in the variation data is not read at the default */
    memset(GVAR.b + 40, 0xee, GVAR.n - 40);
    CHECK_EQ(reassemble(), TXT_OK);
    txt_instance in;
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    for (uint32_t g = 0; g < 4; g++) {
        static char want[sizeof PS];
        snprintf(want, sizeof want, "%s", draw_static(g));
        CHECK_STR(draw(NULL, g), want);
        CHECK_STR(draw(&in, g), want);
        CHECK_EQ(txt_advance_at(&F, &in, g), txt_advance(&F, g));
        CHECK_EQ(txt_advance_at(&F, NULL, g), txt_advance(&F, g));
    }
    txt_instance_set(&in, &F, WGHT, 400);
    CHECK_STR(draw(&in, 1), SQ0);
    /* values past the font's axes don't count */
    in.coord[2] = 100;
    in.coord[15] = -100;
    CHECK_STR(draw(&in, 1), SQ0);
}

/* A region whose peaks are all zero applies everywhere, so only the check
 * for the default instance keeps it out of the default. */
static void test_everywhere(void) {
    spec_new();
    add_one(SQUARE, 4, 100);
    static const int dx[] = { 5, 5, 5, 5, 0, 30, 0, 0 };
    var_tuple t = ALL(-1, dx, NULL);
    var(&t, 1);
    CHECK_EQ(build(), TXT_OK);
    txt_instance in = at(0, 0);
    CHECK_STR(draw(&in, 0), SQ0);
    CHECK_EQ(txt_advance_at(&F, &in, 0), 600);
    CHECK_STR(draw2(0, 1, 0), "M105,0 L105,-700 L505,-700 L505,0 Z");
    CHECK_EQ(adv2(0, 1, 0), 630);
}

/* ---- the table headers ---- */

static int open_patched(fb *table, size_t at, int size, uint32_t v) {
    fb keep = *table;
    if (size == 2) set16(table, at, v);
    else set32(table, at, v);
    int e = reassemble();
    *table = keep;
    return e;
}

static int open_cut(fb *table, size_t len) {
    size_t n = table->n;
    table->n = len;
    int e = reassemble();
    table->n = n;
    return e;
}

static void rich_spec(void) {
    static const int d[] = { 10, -5, 30, 8, 1, 2, 3, 4 };
    static const uint32_t pairs[] = { 0, 0, 0, 1, 0, 2 };
    static const var_data data = { .items = 4, .words = 1, .nregions = 2, .regions = { 0, 1 }, .deltas = d };
    static const var_index_map map = { 0, 1, 4, 3, pairs };
    static const var_value v[] = { { "hasc", 0, 0 }, { "hdsc", 0, 1 }, { "hlgp", 0, 2 } };
    static const var_map m[2] = { { 4, { { -16384, -16384 }, { 0, 0 }, { 8192, 4096 }, { 16384, 16384 } } }, { 0, { { 0, 0 } } } };
    standard_spec();
    S.typo = 1;
    avar_table(&AVAR, m, 2);
    hvar_table(&HVAR, 2, REG, 2, &data, 1, &map);
    mvar_table(&MVAR, 8, v, 3, 2, REG, 2, &data, 1);
}

static void test_headers(void) {
    rich_spec();
    CHECK_EQ(build(), TXT_OK);
    /* fvar */
    CHECK_EQ(open_cut(&FVAR, 15), TXT_EFORMAT);
    CHECK_EQ(open_cut(&FVAR, 55), TXT_EFORMAT);      /* 16 + 2 * 20 */
    CHECK_EQ(open_cut(&FVAR, 56), TXT_OK);
    CHECK_EQ(open_patched(&FVAR, 0, 2, 2), TXT_OK);  /* a version we don't know */
    CHECK_EQ(open_patched(&FVAR, 4, 2, 0xfff0), TXT_EFORMAT);
    CHECK_EQ(open_patched(&FVAR, 8, 2, 16), TXT_EFORMAT);
    CHECK_EQ(open_patched(&FVAR, 10, 2, 19), TXT_EFORMAT);
    /* gvar: 20 bytes, 5 offsets of 2, 2 shared tuples of 4 */
    CHECK_EQ(open_cut(&GVAR, 19), TXT_EFORMAT);
    CHECK_EQ(open_cut(&GVAR, 37), TXT_EFORMAT);
    CHECK_EQ(open_patched(&GVAR, 4, 2, 1), TXT_EFORMAT);      /* axis count */
    CHECK_EQ(open_patched(&GVAR, 6, 2, 0xffff), TXT_EFORMAT); /* shared tuples */
    CHECK_EQ(open_patched(&GVAR, 8, 4, 0xfffffff0u), TXT_EFORMAT);
    /* one tuple (4 bytes) more than fits after offset 30 */
    CHECK_EQ(open_patched(&GVAR, 6, 2, (uint32_t)(GVAR.n - 30) / 4 + 1), TXT_EFORMAT);
    CHECK_EQ(open_patched(&GVAR, 6, 2, (uint32_t)(GVAR.n - 30) / 4), TXT_OK);
    CHECK_EQ(open_patched(&GVAR, 12, 2, 3), TXT_EFORMAT);     /* glyph count */
    CHECK_EQ(open_patched(&GVAR, 16, 4, (uint32_t)GVAR.n + 1), TXT_EFORMAT);
    CHECK_EQ(open_patched(&GVAR, 14, 2, 1), TXT_OK); /* long offsets: fit the table, checked per glyph */
    /* HVAR */
    CHECK_EQ(open_cut(&HVAR, 19), TXT_EFORMAT);
    CHECK_EQ(open_patched(&HVAR, 4, 4, (uint32_t)HVAR.n + 1), TXT_EFORMAT);
    CHECK_EQ(open_patched(&HVAR, 8, 4, (uint32_t)HVAR.n + 1), TXT_EFORMAT);
    /* MVAR: 12 bytes, 3 records of 8 */
    CHECK_EQ(open_cut(&MVAR, 11), TXT_EFORMAT);
    CHECK_EQ(open_cut(&MVAR, 35), TXT_EFORMAT);
    CHECK_EQ(open_patched(&MVAR, 6, 2, 7), TXT_EFORMAT);
    CHECK_EQ(open_patched(&MVAR, 8, 2, 0xffff), TXT_EFORMAT);
    CHECK_EQ(open_patched(&MVAR, 10, 2, 0), TXT_EFORMAT);
    CHECK_EQ(open_patched(&MVAR, 10, 2, (uint32_t)MVAR.n + 1), TXT_EFORMAT);

    /* a version we don't know: that table is not used */
    txt_instance in = at(1, 0);
    txt_metrics m;
    rich_spec();
    build();
    CHECK_EQ(adv2(1, 0, 1), 630);
    set16(&HVAR, 0, 2);
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_EQ(adv2(1, 0, 1), 640); /* the phantom points */
    set16(&GVAR, 0, 2);
    CHECK_EQ(reassemble(), TXT_OK);
    CHECK_STR(draw(&in, 1), SQ0);
    CHECK_EQ(adv2(1, 0, 1), 600);
    set16(&MVAR, 0, 2);
    CHECK_EQ(reassemble(), TXT_OK);
    txt_metrics_at(&F, &in, &m);
    CHECK_EQ(m.ascent, 700);
}

/* ---- one glyph's variation data ---- */

/* A copy of OUT in its own block, with table `tag` moved to the very end and
 * cut to len bytes. */
static uint8_t *table_last(const char *tag, size_t len, size_t *size) {
    int n = OUT.b[4] << 8 | OUT.b[5];
    size_t e = 0;
    for (int i = 0; i < n; i++)
        if (!memcmp(OUT.b + 12 + 16 * i, tag, 4)) e = 12 + 16 * (size_t)i;
    CHECK(e);
    const uint8_t *r = OUT.b + e;
    size_t off = (size_t)r[9] << 16 | (size_t)r[10] << 8 | r[11];
    uint8_t *d = malloc(OUT.n + len);
    memcpy(d, OUT.b, OUT.n);
    memcpy(d + OUT.n, OUT.b + off, len);
    for (int i = 0; i < 4; i++) {
        d[e + 8 + i] = (uint8_t)(OUT.n >> (24 - 8 * i));
        d[e + 12 + i] = (uint8_t)(len >> (24 - 8 * i));
    }
    *size = OUT.n + len;
    return d;
}

/* A square whose gvar data is the bytes given; the shared tuple 0 peaks at
 * wght 1. n = 4 points + 4 phantoms, so 16 deltas. */
static int glyph_data(const uint8_t *p, size_t n) {
    spec_new();
    add_one(SQUARE, 4, 100);
    var_raw(p, n);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw(NULL, 0), SQ0);
    /* again with gvar, and so this glyph's data, at the end of its own block:
     * ASan sees a read past it */
    size_t size;
    uint8_t *d = table_last("gvar", GVAR.n, &size);
    CHECK_EQ(txt_font_open(&F, d, size, 0), TXT_OK);
    txt_instance in = at(1, 0);
    int e = draw_err(&in, 0);
    if (e) CHECK_EQ(adv2(1, 0, 0), 600);
    else (void)adv2(1, 0, 0);
    free(d);
    return e;
}
#define DATA(...) glyph_data((const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }))

static void test_glyph_data(void) {
    /* count 1, data at 8; 2 bytes, shared tuple 0, private points; all points,
     * 16 zeros */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 0, 0, 0x8f), TXT_OK);
    CHECK_EQ(DATA(0, 0, 0, 4), TXT_OK);                               /* no tuples */
    CHECK_EQ(DATA(0, 1), TXT_EFORMAT);                                /* cut */
    CHECK_EQ(DATA(0, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 6, 0, 0, 0x80, 0), TXT_EFORMAT);           /* ... for half a peak */
    /* a run flagged as zeros and words is a run of zeros: no data */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 0, 0, 0xcf), TXT_OK);
    /* a run of two numbers where the count says one */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 4, 0x20, 0, 1, 1, 0, 0x81), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 11, 0, 2, 0x20, 0, 0, 0x8f), TXT_EFORMAT); /* data past the end */
    CHECK_EQ(DATA(0, 2, 0, 8, 0, 2, 0x20, 0, 0, 0x8f), TXT_EFORMAT);  /* a second header that isn't one */
    CHECK_EQ(DATA(0, 1, 0, 4), TXT_EFORMAT);                          /* no header */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 2, 0, 0x8f), TXT_EFORMAT);  /* shared tuple 2 of 2 */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 3, 0x20, 0, 0, 0x8f), TXT_EFORMAT);  /* tuple data past the end */
    CHECK_EQ(DATA(0, 1, 0, 6, 0, 0, 0xa0, 0), TXT_EFORMAT);           /* no room for the peak */
    CHECK_EQ(DATA(0, 1, 0, 10, 0, 0, 0x60, 0, 0, 0), TXT_EFORMAT);    /* ... for the region */
    /* no points of its own and none shared */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 1, 0x00, 0, 0x8f, 0), TXT_EFORMAT);
    /* shared points, and a list that runs past the data */
    CHECK_EQ(DATA(0x80, 1, 0, 8, 0, 1, 0x00, 0, 0, 0x8f), TXT_OK);
    CHECK_EQ(DATA(0x80, 1, 0, 8, 0, 0, 0x00, 0, 2, 1), TXT_EFORMAT);
    /* point lists: empty data, a count cut in two, a run longer than the
     * count, point 8 of 0..7, a word cut in two */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 0, 0x20, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 1, 0x20, 0, 0x80, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 6, 0x20, 0, 1, 1, 0, 0, 0x81, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 4, 0x20, 0, 1, 0, 7, 0x81), TXT_OK);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 4, 0x20, 0, 1, 0, 8, 0x81), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 6, 0x20, 0, 2, 1, 7, 1, 0x83, 0), TXT_EFORMAT); /* 7 + 1 */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 3, 0x20, 0, 1, 0x80, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 0, 0x80, 1), TXT_EFORMAT);   /* ends before the first run */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 3, 0x20, 0, 1, 0x00, 0), TXT_EFORMAT); /* ends before the deltas */
    /* deltas: cut off, too many in a run, a byte and a word past the end */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 0, 0, 0x8e), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 2, 0x20, 0, 0, 0x90), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 3, 0x20, 0, 0, 0x8e, 0x00, 0), TXT_EFORMAT);
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 4, 0x20, 0, 0, 0x8e, 0x40, 1), TXT_EFORMAT);
    /* the padding after the deltas is not data */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 3, 0x20, 0, 0, 0x8f, 0xff), TXT_OK);
    /* a tuple that doesn't apply is not read */
    CHECK_EQ(DATA(0, 1, 0, 8, 0, 0, 0x20, 1), TXT_OK);

    /* offsets in gvar: going backwards, past the table */
    spec_new();
    add_one(SQUARE, 4, 100);
    static const var_tuple sq[] = { ALL(0, SQ_DX, SQ_DY) };
    var(sq, 1);
    build();
    txt_instance in = at(1, 0);
    fb keep = GVAR;
    set16(&GVAR, 20, keep.b[23] + 2u); /* offsets[0] > offsets[1] */
    reassemble();
    CHECK_EQ(draw_err(&in, 0), TXT_EFORMAT);
    GVAR = keep;
    set16(&GVAR, 22, 0x7fff);
    reassemble();
    CHECK_EQ(draw_err(&in, 0), TXT_EFORMAT);
    CHECK_EQ(adv2(1, 0, 0), 600);

    /* long offsets */
    spec_new();
    G.long_offsets = 1;
    add_one(SQUARE, 4, 100);
    var(sq, 1);
    CHECK_EQ(build(), TXT_OK);
    CHECK_STR(draw(&in, 0), "M90,0 L90,-720 L530,-720 L530,0 Z");
}

/* ---- the work limit ---- */

#define BIG_N 2000

/* A glyph of 2000 points on one spot. */
static int big_glyph(void) {
    fb *g = &S.glyf;
    p16(g, 1); p16(g, 0); p16(g, 0); p16(g, 0); p16(g, 0);
    p16(g, BIG_N - 1); p16(g, 0);
    for (int i = 0; i < 7; i++) { p8(g, 0x39); p8(g, 255); }
    p8(g, 0x39); p8(g, BIG_N - 1 - 7 * 256);
    return metrics(600, 0);
}

static void zeros(fb *d, int n) {
    for (; n > 64; n -= 64) p8(d, 0xbf);
    p8(d, 0x80 | (unsigned)(n - 1));
}

/* `count` tuples for all 2004 points, each costing (2000 + 4) twice. All are
 * zeros except that the last moves the right phantom point by 7. */
static void big_var(int count) {
    fb *d = &G.data;
    p16(d, count);
    p16(d, 4 + 4 * count);
    size_t sizes = d->n;
    for (int i = 0; i < count; i++) { p16(d, 0); p16(d, 0x2000); }
    for (int i = 0; i < count; i++) {
        size_t from = d->n;
        p8(d, 0);
        if (i + 1 < count) zeros(d, 2 * (BIG_N + 4));
        else {
            zeros(d, BIG_N + 1);
            p8(d, 0); p8(d, 7);
            zeros(d, 2 + BIG_N + 4);
        }
        set16(d, sizes + 4 * (size_t)i, (unsigned)(d->n - from));
    }
    if (d->n & 1) p8(d, 0);
    end_var(&G);
}

static void test_work(void) {
    CHECK_EQ(TXT_MAX_VAR_WORK, 4194304);
    txt_instance in = at(1, 0);
    /* 1046 * 4008 = 4192368 fits, 1047 * 4008 = 4196376 does not */
    for (int count = 1046; count <= 1047; count++) {
        spec_new();
        G.long_offsets = 1;
        big_glyph();
        big_var(count);
        CHECK_EQ(build(), TXT_OK);
        CHECK_EQ(draw_err(&in, 0), count == 1046 ? TXT_OK : TXT_ELIMIT);
        CHECK_EQ(adv2(1, 0, 0), count == 1046 ? 607 : 600);
    }
    /* the limit is for all components together: 523 * 4008 * 2 fits, one
     * tuple more does not */
    for (int extra = 0; extra < 2; extra++) {
        spec_new();
        G.long_offsets = 1;
        big_glyph();
        big_var(523 + extra);
        comp c[] = { { XY, 0, 0, 0, 0 }, { XY, 0, 0, 0, 0 } };
        add_composite(c, 2, 0, 0);
        CHECK_EQ(build(), TXT_OK);
        CHECK_EQ(draw_err(&in, 1), extra ? TXT_ELIMIT : TXT_OK);
        CHECK_EQ(draw_err(&in, 0), TXT_OK);
    }
}

/* A point listed thousands of times adds thousands of deltas: the sum stops
 * at 2^28 units instead of running over. */
static void test_saturation(void) {
    for (int sign = -1; sign <= 1; sign += 2) {
        spec_new();
        G.long_offsets = 1;
        add_one(SQUARE, 4, 100);
        fb *d = &G.data;
        enum { TIMES = 16384 };
        p16(d, 0x8001);                     /* one tuple, shared points */
        p16(d, 8);
        size_t size_at = d->n;
        p16(d, 0); p16(d, 0);               /* shared tuple 0 */
        static int list[TIMES];             /* all point 0 */
        pack_points(d, list, TIMES, 0, 128);
        size_t from = d->n;
        static int deltas[TIMES];
        for (int i = 0; i < TIMES; i++) deltas[i] = 32767 * sign;
        pack_deltas(d, deltas, TIMES);
        zeros(d, TIMES);
        set16(d, size_at, (unsigned)(d->n - from));
        if (d->n & 1) p8(d, 0);
        end_var(&G);
        CHECK_EQ(build(), TXT_OK);
        txt_instance in = at(1, 0);
        gfx_point pt[8];
        CHECK_EQ(points(&in, 0, pt, 8), 4);
        /* 16384 * 32767 is about 2^29; one point alone is given, so all four
         * move with it */
        CHECK_NEAR(pt[0].x, (float)(100 + sign * 268435456.0), 0);
        CHECK_NEAR(pt[2].x, (float)(500 + sign * 268435456.0), 0);
    }
}

/* A listed point costs work too: after 1046 tuples of 2000 points, 1936 steps
 * are left, and a tuple of 8 points that lists one of them 2000 times needs
 * 2008. */
static void test_work_listed(void) {
    for (int times = 1900; times <= 2000; times += 100) {
        spec_new();
        G.long_offsets = 1;
        big_glyph();
        big_var(1046);
        add_one(SQUARE, 4, 100);
        static int list[2000], none[2000];
        var_tuple t = { .shared = 0, .npts = times, .pts = list, .dx = none, .ndx = times };
        var(&t, 1);
        comp c[] = { { XY, 0, 0, 0, 0 }, { XY, 1, 0, 0, 0 } };
        add_composite(c, 2, 0, 0);
        CHECK_EQ(build(), TXT_OK);
        txt_instance in = at(1, 0);
        CHECK_EQ(draw_err(&in, 2), times == 1900 ? TXT_OK : TXT_ELIMIT);
    }
}

/* ---- memory ---- */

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
    CHECK_EQ(build(), TXT_OK);
    txt_instance in = at(1, 0);
    for (uint32_t g = 0; g < 4; g++) {
        int done = 0, refused = 0;
        for (int b = 0; b < 100 && !done; b++) {
            gfx_path path;
            budget = 1000000;
            gfx_path_init(&path, &lb_al);
            gfx_path_move_to(&path, 1, 1);
            budget = b;
            int e = txt_glyph_outline_at(&F, &in, g, 1, 0, 0, &path);
            if (e == TXT_OK) done = 1;
            else {
                refused++;
                CHECK_EQ(e, TXT_ENOMEM);
                CHECK_EQ(path.npts, 1);
                CHECK_EQ(path.nverbs, 1);
            }
            gfx_path_free(&path);
            CHECK_EQ(live, 0);
        }
        CHECK(done);
        if (g == 1) CHECK(refused >= 4);
        if (g == 3) CHECK(refused >= 6);
    }
}

/* ---- hostile files ---- */

/* Everything a caller can do with an instance. */
static void use_font(const txt_font *f, const txt_instance *in) {
    static gfx_path p;
    static int init;
    if (!f) { if (init) gfx_path_free(&p); init = 0; return; }
    if (!init) { gfx_path_init(&p, &t_al); init = 1; }
    uint32_t n = f->num_glyphs;
    if (n > 16) n = 16;
    for (uint32_t g = 0; g < n; g++) {
        (void)txt_advance_at(f, in, g);
        gfx_path_reset(&p);
        int e = txt_glyph_outline_at(f, in, g, 0.05f, 1, 2, &p);
        if (e && p.npts) CHECK(0);
    }
    txt_metrics m;
    txt_metrics_at(f, in, &m);
}

static void use_axes(const txt_font *f, txt_instance *in) {
    int n = txt_axis_count(f);
    txt_instance_init(in, f);
    for (int i = 0; i < n; i++) {
        txt_axis a;
        if (txt_axis_info(f, (uint32_t)i, &a) != TXT_OK) { CHECK(0); continue; }
        int e = txt_instance_set(in, f, a.tag, (float)t_range(-2000, 2000));
        if (e) CHECK(0);
    }
}

/* Every table at every length, moved to the end of its own block, so that
 * ASan sees any read past it. */
static void test_truncations(void) {
    static const char *const tags[] = { "fvar", "avar", "gvar", "HVAR", "MVAR", "glyf" };
    rich_spec();
    CHECK_EQ(build(), TXT_OK);
    txt_instance in = at(0.75, 0.5);
    int n = OUT.b[4] << 8 | OUT.b[5];
    for (int t = 0; t < N(tags); t++) {
        size_t e = 0;
        for (int i = 0; i < n; i++)
            if (!memcmp(OUT.b + 12 + 16 * i, tags[t], 4)) e = 12 + 16 * (size_t)i;
        CHECK(e);
        const uint8_t *r = OUT.b + e;
        size_t off = (size_t)r[10] << 8 | r[11], len = (size_t)r[14] << 8 | r[15];
        for (size_t k = 0; k <= len; k++) {
            uint8_t *d = malloc(OUT.n + k);
            memcpy(d, OUT.b, OUT.n);
            memcpy(d + OUT.n, OUT.b + off, k);
            d[e + 10] = (uint8_t)(OUT.n >> 8); d[e + 11] = (uint8_t)OUT.n;
            d[e + 14] = (uint8_t)(k >> 8); d[e + 15] = (uint8_t)k;
            txt_font f;
            if (txt_font_open(&f, d, OUT.n + k, 0) == TXT_OK) use_font(&f, &in);
            free(d);
        }
    }
    /* the whole file cut */
    for (size_t k = 0; k <= OUT.n; k++) {
        uint8_t *d = malloc(k ? k : 1);
        memcpy(d, OUT.b, k);
        txt_font f;
        if (txt_font_open(&f, d, k, 0) == TXT_OK) use_font(&f, &in);
        free(d);
    }
    use_font(NULL, NULL);
}

#define MUTATIONS 320000

static void test_mutations(void) {
    static uint8_t base[4][4096];
    static size_t len[4], from[4];
    for (int v = 0; v < 4; v++) {
        rich_spec();
        S.long_loca = v >> 1;
        G.long_offsets = v & 1;
        if (v >= 2) HVAR.n = 0;          /* advances from the phantom points */
        if (v == 3) {
            /* more shapes: shared points, inferred deltas, a region */
            G.nglyphs = 2;
            G.data.n = G.off[2];
            static const int sp[] = { 0, 2 }, sd[] = { 40, -90 };
            var_tuple s[] = {
                { .shared = 1, .npts = -2, .dx = sd, .dy = sd, .ndx = 2 },
                { .shared = -1, .peak = { 0.5, 0.5 }, .start = { 0.25, 0 }, .end = { 1, 1 }, .intermediate = 1,
                  .npts = -2, .dx = sd, .dy = sd, .ndx = 2 },
            };
            var_shared(s, 2, sp, 2);
        }
        CHECK_EQ(build(), TXT_OK);
        CHECK(OUT.n <= sizeof base[0]);
        len[v] = OUT.n;
        memcpy(base[v], OUT.b, OUT.n);
        /* where the first variation table starts */
        int n = OUT.b[4] << 8 | OUT.b[5];
        from[v] = OUT.n;
        for (int i = 0; i < n; i++) {
            const uint8_t *r = OUT.b + 12 + 16 * i;
            size_t off = (size_t)r[10] << 8 | r[11];
            if (!memcmp(r, "fvar", 4) && off < from[v]) from[v] = off;
        }
        CHECK(from[v] < OUT.n);
    }
    static const unsigned special[] = { 0, 1, 2, 4, 7, 8, 12, 0x7f, 0x80, 0xff, 0x100, 0x3fff, 0x4000, 0x7fff,
                                        0x8000, 0xbfff, 0xc000, 0xfffe, 0xffff };
    long opened = 0;
    for (int it = 0; it < MUTATIONS; it++) {
        int v = it & 3;
        size_t n = len[v];
        uint8_t *d = malloc(n);
        memcpy(d, base[v], n);
        /* mostly in the variation tables */
        uint64_t where = t_rand64() % 16;
        size_t lo = where < 12 ? from[v] : where < 15 ? 12 + 16 * 13 : 0;
        int edits = 1 + (int)(t_rand64() % 4);
        for (int k = 0; k < edits; k++) {
            size_t p = lo + t_rand64() % (n - lo - 1);
            switch (t_rand64() % 4) {
            case 0: d[p] = (uint8_t)t_rand64(); break;
            case 1: d[p] ^= (uint8_t)(1u << (t_rand64() % 8)); break;
            case 2: d[p] = (uint8_t)(d[p] + (t_rand64() & 1 ? 1 : -1)); break;
            default: {
                unsigned s = special[t_rand64() % (sizeof special / sizeof *special)];
                d[p] = (uint8_t)(s >> 8);
                d[p + 1] = (uint8_t)s;
            }
            }
        }
        txt_font f;
        if (txt_font_open(&f, d, n, 0) == TXT_OK) {
            opened++;
            txt_instance in;
            if (it & 4) use_axes(&f, &in);
            else
                for (int a = 0; a < TXT_MAX_AXES; a++) {
                    uint64_t r = t_rand64();
                    in.coord[a] = r & 1 ? (int16_t)(r >> 8) : (int16_t)((int)((r >> 8) % 32769) - 16384);
                }
            use_font(&f, &in);
        }
        free(d);
    }
    use_font(NULL, NULL);
    printf("test_text_var: %ld of %d mutated fonts opened\n", opened, MUTATIONS);
    CHECK(opened > MUTATIONS / 2);
}

int main(void) {
    test_axes();
    test_avar();
    test_square();
    test_regions();
    test_packed();
    test_iup();
    test_composite();
    test_hvar();
    test_mvar();
    test_default();
    test_everywhere();
    test_headers();
    test_glyph_data();
    test_work();
    test_work_listed();
    test_saturation();
    test_allocator();
    test_truncations();
    test_mutations();
    CHECK_DONE("test_text_var");
}
