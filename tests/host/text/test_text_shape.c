/* c2o-text shaping (T3): GSUB, GPOS and GDEF built in memory, with the
 * glyphs and positions worked out by hand. Our own code.
 *
 * The test font: glyph g is empty and advances 500 + g (the marks 30..32
 * advance 0, mark 33 advances 400). a..z are 1..26, the digits 50..59, the
 * brackets 40 and 41, the soft hyphen 42, space 43, U+0301 30, U+0308 31,
 * U+0323 32, U+0331 33. 35..38 are what ligatures make.
 *
 * A shaped glyph is written "glyph@cluster:advance", with "<x,y>" after it
 * when it has an offset; all in font units. */
#include <time.h>
#include "gfx_test.h"
#include "internal.h"
#include "font_layout_build.h"

#define NG 62
static fontspec S;
static fb OUT, GSUB, GPOS, GDEF, FVAR;
static uint8_t *FONT_COPY;
static txt_font F;

static int adv_of(int g) { return g >= 30 && g <= 32 ? 0 : g == 33 ? 400 : 500 + g; }

static void spec_init(void) {
    static const struct { int first, last, glyph; } seg[] = {
        { 0x20, 0x20, 43 }, { 0x28, 0x29, 40 }, { '0', '9', 50 }, { 'a', 'z', 1 }, { 0xAD, 0xAD, 42 },
        { 0x301, 0x301, 30 }, { 0x308, 0x308, 31 }, { 0x323, 0x323, 32 }, { 0x331, 0x331, 33 },
        { 0xffff, 0xffff, 0 },
    };
    int n = (int)(sizeof seg / sizeof *seg);
    memset(&S, 0, sizeof S);
    S.upem = 1000;
    S.long_loca = 1;
    for (int g = 0; g < NG; g++) {
        S.adv[g] = adv_of(g);
        end_glyph(&S);
    }
    S.nhm = NG;
    fb *c = &S.cmap;
    p16(c, 0); p16(c, 1); p16(c, 3); p16(c, 1); p32(c, 12);
    p16(c, 4); p16(c, 16 + 8 * n); p16(c, 0); p16(c, 2 * n); p16(c, 0); p16(c, 0); p16(c, 0);
    for (int i = 0; i < n; i++) p16(c, seg[i].last);
    p16(c, 0);
    for (int i = 0; i < n; i++) p16(c, seg[i].first);
    for (int i = 0; i < n; i++) p16(c, (seg[i].glyph - seg[i].first) & 0xffff);
    for (int i = 0; i < n; i++) p16(c, 0);
}

/* The GDEF most tests use: a..z base, 30..33 marks, 35..38 ligatures; mark
 * attachment class 1 for 30 and 31, 2 for 32 and 33; mark sets {31}, {32}. */
static void gdef_standard(void) {
    lnode *sets[2] = { cov(31, 0), cov(32, 0) };
    gdef_table(&GDEF, classes(3, 1, 26, 1, 30, 33, 3, 35, 38, 2), classes(2, 30, 31, 1, 32, 33, 2), 2, sets,
               NULL, 0);
}

static void reset(void) {
    lb_reset();
    GSUB.n = GPOS.n = GDEF.n = FVAR.n = 0;
}

/* Puts the tables into a font and opens an exact-size copy of it. */
static void build(void) {
    var_extra x[] = { { "fvar", &FVAR }, { "GDEF", &GDEF }, { "GSUB", &GSUB }, { "GPOS", &GPOS } };
    build_var_font(&S, x, 4, &OUT);
    free(FONT_COPY);
    FONT_COPY = malloc(OUT.n);
    memcpy(FONT_COPY, OUT.b, OUT.n);
    CHECK_EQ(txt_font_open(&F, FONT_COPY, OUT.n, 0), TXT_OK);
}

/* ---- shaping and writing the result ---- */

static uint32_t SCRIPT, LANG;
static txt_direction DIR = TXT_LTR;
static txt_instance *INSTANCE;
static txt_feature FEAT[8];
static size_t NFEAT;
static txt_plan PLAN;
static txt_glyph GL[4096];
static size_t NGL;

static int shape_cap(const char *text, size_t len, size_t cap) {
    CHECK_EQ(txt_plan_init(&PLAN, &F, INSTANCE, SCRIPT, LANG, DIR, FEAT, NFEAT), TXT_OK);
    txt_glyph *out = malloc(cap * sizeof *out + 1); /* exact, for ASan */
    int e = txt_shape(&PLAN, text, len, out, cap, &NGL);
    if (!e && NGL <= 4096) memcpy(GL, out, NGL * sizeof *out);
    free(out);
    return e;
}

static const char *shape_str(const char *text) {
    static char s[8][2048];
    static int k;
    char *o = s[k = (k + 1) % 8];
    size_t len = strlen(text), at = 0;
    o[0] = 0;
    int e = shape_cap(text, len, txt_shape_bound(len));
    if (e) { snprintf(o, 2048, "error %d", e); return o; }
    for (size_t i = 0; i < NGL && at < 2000; i++) {
        const txt_glyph *g = &GL[i];
        at += (size_t)snprintf(o + at, 2048 - at, "%s%u@%u:%g", i ? " " : "", g->glyph, g->cluster,
                               g->x_advance / 64.0);
        if (g->x_offset || g->y_offset)
            at += (size_t)snprintf(o + at, 2048 - at, "<%g,%g>", g->x_offset / 64.0, g->y_offset / 64.0);
        CHECK_EQ(g->y_advance, 0);
    }
    return o;
}

#define SHAPES(text, want) do { check_count++; const char *g_ = shape_str(text); \
    if (strcmp(g_, want)) { check_failures++; \
    fprintf(stderr, "%s:%d: got  \"%s\"\n    want \"%s\"\n", __FILE__, __LINE__, g_, want); } } while (0)

/* Only the glyph numbers. */
static const char *ids(const char *text) {
    static char o[2048];
    size_t at = 0;
    o[0] = 0;
    shape_str(text);
    for (size_t i = 0; i < NGL && at < 2000; i++)
        at += (size_t)snprintf(o + at, sizeof o - at, "%s%u", i ? " " : "", GL[i].glyph);
    return o;
}
#define IDS(text, want) do { check_count++; const char *g_ = ids(text); if (strcmp(g_, want)) { check_failures++; \
    fprintf(stderr, "%s:%d: got  \"%s\"\n    want \"%s\"\n", __FILE__, __LINE__, g_, want); } } while (0)

static void feature(const char *tag, uint32_t value) {
    FEAT[NFEAT].tag = TXT_TAG(tag[0], tag[1], tag[2], tag[3]);
    FEAT[NFEAT++].value = value;
}

/* A table with one script, DFLT, and all the features in it. */
static void simple_layout(fb *out, const lb_feature *f, int nf, lnode *const *lk, int nl) {
    lb_script s = { .tag = "DFLT", .n = nf, .required = 0xffff };
    for (int i = 0; i < nf; i++) s.features[i] = i;
    layout_table(out, &s, 1, f, nf, lk, nl);
}

/* One feature (liga for GSUB, kern for GPOS) with the first n lookups. */
static void one_feature(fb *out, const char *tag, int n, lnode *const *lk, int nl) {
    lb_feature f = { .tag = tag, .n = n };
    for (int i = 0; i < n; i++) f.lookups[i] = i;
    simple_layout(out, &f, 1, lk, nl);
}
#define GSUB_LOOKUPS(n, ...) do { lnode *lk_[] = { __VA_ARGS__ }; \
    one_feature(&GSUB, "liga", n, lk_, (int)(sizeof lk_ / sizeof *lk_)); } while (0)
#define GPOS_LOOKUPS(n, ...) do { lnode *lk_[] = { __VA_ARGS__ }; \
    one_feature(&GPOS, "kern", n, lk_, (int)(sizeof lk_ / sizeof *lk_)); } while (0)
#define N(...) (lnode *[]){ __VA_ARGS__ }
#define I(...) (const int[]){ __VA_ARGS__ }

/* ---- characters and clusters ---- */

static void test_plain(void) {
    reset();
    build();
    SHAPES("", "");
    SHAPES("ab", "1@0:501 2@1:502");
    SHAPES("a?b", "1@0:501 0@1:500 2@2:502");        /* no glyph: glyph 0 */
    SHAPES("\xff" "a", "0@0:500 1@1:501");           /* bad UTF-8 */
    SHAPES("a\xc2\xad" "b", "1@0:501 2@3:502");      /* a soft hyphen shows nothing */
    SHAPES("a\xe2\x80\x8d" "b", "1@0:501 2@4:502");  /* nor a joiner without a glyph */
    SHAPES("\xc2\xad", "");
    /* the ends of the default-ignorable ranges */
    SHAPES("\xcd\x8f\xe2\x80\x8b\xe2\x80\x8f\xe2\x80\xaa\xe2\x80\xae\xe2\x81\xa0\xe2\x81\xaf", "");
    SHAPES("\xef\xb8\x80\xef\xb8\x8f\xef\xbb\xbf\xf3\xa0\x80\x81\xf3\xa0\x84\x80\xf3\xa0\xbf\xbf", "");
    IDS("\xe2\x80\x8a\xe2\x80\x90\xe2\x80\xa9\xe2\x80\xaf\xef\xb8\x90", "0 0 0 0 0"); /* just outside */
    /* one cluster for a letter and its accent; no layout, so nothing moves */
    SHAPES("e\xcc\x81x", "5@0:505 30@0:0 24@3:524");
    CHECK_EQ(NGL, 3);
    CHECK_EQ(txt_shape(NULL, "a", 1, GL, 8, &NGL), TXT_EINVAL);
    CHECK_EQ(txt_shape(&PLAN, NULL, 1, GL, 8, &NGL), TXT_EINVAL);
    CHECK_EQ(txt_shape(&PLAN, "a", 1, NULL, 8, &NGL), TXT_EINVAL);
    CHECK_EQ(txt_shape(&PLAN, "a", 1, GL, 8, NULL), TXT_EINVAL);
    CHECK_EQ(txt_shape(&PLAN, "a", (size_t)TXT_MAX_RUN + 1, GL, 8, &NGL), TXT_EINVAL);
    CHECK_EQ(txt_shape(&PLAN, NULL, 0, NULL, 0, &NGL), TXT_OK);
    CHECK_EQ(txt_plan_init(NULL, &F, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_EINVAL);
    CHECK_EQ(txt_plan_init(&PLAN, NULL, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_EINVAL);
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, TXT_LTR, NULL, 1), TXT_EINVAL);
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, (txt_direction)2, NULL, 0), TXT_EINVAL);
}

static void test_capacity(void) {
    reset();
    build();
    CHECK_EQ(txt_shape_bound(3), 3 * 4 + 64);
    CHECK_EQ(shape_cap("abc", 3, 3), TXT_OK);
    CHECK_EQ(NGL, 3);
    CHECK_EQ(shape_cap("abc", 3, 2), TXT_ENOSPACE);
    CHECK_EQ(NGL, 76);
    CHECK_EQ(shape_cap("abc", 3, 0), TXT_ENOSPACE);
    /* the room is for characters, also for those that show nothing */
    CHECK_EQ(shape_cap("a\xc2\xad", 3, 1), TXT_ENOSPACE);
    /* one that grows: a becomes b c d */
    reset();
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 3, I(2, 3, 4))));
    build();
    CHECK_EQ(shape_cap("aa", 2, 6), TXT_OK);
    CHECK_EQ(NGL, 6);
    CHECK_EQ(shape_cap("aa", 2, 5), TXT_ENOSPACE);
    CHECK_EQ(NGL, 72);
    /* the growth limit: 20 characters may give 4 * 20 + 64 = 144 glyphs; each
     * a adds 9, so 13 of them are replaced (137) and the rest are left */
    reset();
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 10, I(2, 2, 2, 2, 2, 2, 2, 2, 2, 3))));
    build();
    CHECK_EQ(shape_cap("aaaaaaaaaaaaaaaaaaaa", 20, 144), TXT_OK);
    CHECK_EQ(NGL, 137);
    CHECK_EQ(GL[129].glyph, 3);
    CHECK_EQ(GL[130].glyph, 1);
    CHECK_EQ(GL[136].glyph, 1);
    CHECK_EQ(shape_cap("aaaaaaaaaaaaaaaaaaaa", 20, 136), TXT_ENOSPACE);
    CHECK_EQ(NGL, 144);
    /* and exactly to the limit: four sequences of 32 */
    reset();
    int seq[32];
    for (int i = 0; i < 32; i++) seq[i] = 2;
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 32, seq)));
    build();
    CHECK_EQ(shape_cap("aaaaaaaaaaaaaaaaaaaa", 20, 144), TXT_OK);
    CHECK_EQ(NGL, 144);
}

/* ---- GSUB ---- */

static void test_single(void) {
    reset();
    /* format 1 adds 9 to a; format 2 lists b and c */
    GSUB_LOOKUPS(2, lookup(1, 0, single1(cov(1, 0), 9)), lookup(1, 0, single2(cov(2, 3, 0), 2, I(12, 13))));
    build();
    SHAPES("abcd", "10@0:510 12@1:512 13@2:513 4@3:504");
    reset();
    /* modulo 65536: c + 65534 is a; a range coverage */
    GSUB_LOOKUPS(2, lookup(1, 0, single1(cov(3, 0), 65534)), lookup(1, 0, single1(cov_range(4, 6), 20)));
    build();
    IDS("cdefg", "1 24 25 26 7");
    reset();
    /* the coverage index of a range */
    GSUB_LOOKUPS(1, lookup(1, 0, single2(cov_range(2, 4), 3, I(12, 13, 14))));
    build();
    IDS("abcde", "1 12 13 14 5");
    reset();
    /* what a substitution gives shows, also in place of a soft hyphen */
    GSUB_LOOKUPS(1, lookup(1, 0, one(42, 26)));
    build();
    SHAPES("\xc2\xad", "26@0:526");
    reset();
    /* broken: a substitute that isn't a glyph, an unknown format, a list
     * shorter than the coverage; the second subtable is tried instead */
    GSUB_LOOKUPS(3, lookup2(1, 0, 0, one(1, NG), one(1, 2)), lookup2(1, 0, 0, words(2, 9, 0), one(3, 4)),
                 lookup(1, 0, single2(cov(5, 6, 0), 1, I(7))));
    build();
    IDS("acef", "2 4 7 6");
}

static void test_multiple_alternate(void) {
    reset();
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 3, I(2, 3, 4))));
    build();
    SHAPES("aa", "2@0:502 3@0:503 4@0:504 2@1:502 3@1:503 4@1:504");
    reset();
    /* a sequence of nothing is not allowed */
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 0, I(0))));
    build();
    IDS("aa", "1 1");
    reset();
    /* what was put in is not looked at again by the same lookup */
    GSUB_LOOKUPS(1, lookup(2, 0, sequence(1, 2, I(1, 1))));
    build();
    IDS("aa", "1 1 1 1");
    reset();
    lnode *lk[] = { lookup(3, 0, sequence(1, 3, I(2, 3, 4))) };
    one_feature(&GSUB, "salt", 1, lk, 1);
    build();
    IDS("a", "1");            /* salt is off unless asked for */
    feature("salt", 1);
    IDS("a", "2");
    NFEAT = 0;
    feature("salt", 3);
    IDS("a", "4");
    NFEAT = 0;
    feature("salt", 4);       /* more than there are: unchanged */
    IDS("a", "1");
    NFEAT = 0;
}

static lnode *standard_ligatures(void) {
    /* f is 6, i is 9: ffi 35, ff 37, fi 36, in that order of preference */
    return ligatures(6, 3, N(ligature(35, 3, 6, 9), ligature(37, 2, 6), ligature(36, 2, 9)));
}

static void test_ligatures(void) {
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0, standard_ligatures()));
    build();
    SHAPES("ffi", "35@0:535");
    SHAPES("fi", "36@0:536");
    SHAPES("ffa", "37@0:537 1@2:501");
    SHAPES("fa", "6@0:506 1@1:501");
    SHAPES("f", "6@0:506");
    SHAPES("ffffi", "37@0:537 35@2:535");
    IDS("f\xcc\x81i", "6 30 9");             /* a mark is in the way */
    IDS("f\xe2\x80\x8c" "i", "6 9");         /* so is a non-joiner */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0x0008, standard_ligatures()));
    build();
    /* marks skipped stay, after the ligature, in its cluster */
    SHAPES("f\xcc\x81i", "36@0:536 30@0:0");
    SHAPES("f\xcc\x81" "f\xcc\x88ix", "35@0:535 30@0:0 31@0:0 24@7:524");
    SHAPES("fi\xcc\x81x", "36@0:536 30@0:0 24@4:524");
    /* a ligature of 64 glyphs is the longest made */
    reset();
    lnode *lg = node(), *lg2 = node();
    w16(lg, 35); w16(lg, TXT_MAX_CONTEXT);
    for (int i = 1; i < TXT_MAX_CONTEXT; i++) w16(lg, 1);
    w16(lg2, 36); w16(lg2, TXT_MAX_CONTEXT + 1);
    for (int i = 1; i <= TXT_MAX_CONTEXT; i++) w16(lg2, 2);
    GSUB_LOOKUPS(2, lookup(4, 0, ligatures(1, 1, N(lg))), lookup(4, 0, ligatures(2, 1, N(lg2))));
    build();
    char t[80];
    memset(t, 'a', 64);
    t[64] = 0;
    IDS(t, "35");
    memset(t, 'b', 65);
    t[65] = 0;
    shape_str(t);
    CHECK_EQ(NGL, 65);
}

/* ---- contexts ---- */

static lnode *to_z(int from) { return lookup(1, 0, one(from, 26)); }

#define DIAERESIS "\xcc\x88"  /* 31: class 1, set 0 */

static void test_context(void) {
    reset();
    /* format 3: in "a b", b becomes z; a record past the input is left out */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(2, N(cov(1, 0), cov(2, 0)), 2, I(2, 1, 1, 1))), to_z(2));
    build();
    IDS("abab", "1 26 1 26");
    IDS("acb", "1 3 2");
    IDS("a", "1");
    reset();
    /* format 1: "a b c" changes c, else "a b" changes a to y */
    lnode *set = offsets(2, N(rule(3, I(2, 3), 1, I(2, 1)), rule(2, I(2), 1, I(0, 2))));
    lnode *c1 = node();
    w16(c1, 1); o16(c1, cov(1, 0)); w16(c1, 1); o16(c1, set);
    GSUB_LOOKUPS(1, lookup(5, 0, c1), to_z(3), lookup(1, 0, one(1, 25)));
    build();
    IDS("abc", "1 2 26");
    IDS("abd", "25 2 4");
    IDS("abcabd", "1 2 26 25 2 4");
    IDS("ab", "25 2");
    reset();
    /* format 2: a and b are class 1, c class 2; "1 2" adds 10 to the first */
    lnode *crules = offsets(1, N(rule(2, I(2), 1, I(0, 1))));
    lnode *c2 = node();
    w16(c2, 2); o16(c2, cov(1, 2, 0)); o16(c2, classes(2, 1, 2, 1, 3, 3, 2)); w16(c2, 2); o16(c2, NULL);
    o16(c2, crules);
    GSUB_LOOKUPS(1, lookup(5, 0, c2), lookup(1, 0, single1(cov(1, 2, 0), 10)));
    build();
    IDS("acbc", "11 3 12 3");
    IDS("abcc", "1 12 3 3");
}

static void test_chain(void) {
    reset();
    /* format 3: a between "c b" before it (b nearest) and d after */
    GSUB_LOOKUPS(1, lookup(6, 0, chain3(2, N(cov(2, 0), cov(3, 0)), 1, N(cov(1, 0)), 1, N(cov(4, 0)), 1, I(0, 1))),
                 to_z(1));
    build();
    IDS("cbad", "3 2 26 4");
    IDS("bcad", "2 3 1 4");
    IDS("cbae", "3 2 1 5");
    IDS("cba", "3 2 1");
    IDS("bad", "2 1 4");
    reset();
    /* format 1: before "a b": b then c (nearest first); after: d, then e */
    lnode *set = offsets(1, N(chain_rule(2, I(2, 3), 2, I(2), 2, I(4, 5), 1, I(0, 1))));
    lnode *c1 = node();
    w16(c1, 1); o16(c1, cov(1, 0)); w16(c1, 1); o16(c1, set);
    GSUB_LOOKUPS(1, lookup(6, 0, c1), to_z(1));
    build();
    IDS("cbabde", "3 2 26 2 4 5");
    IDS("bcabde", "2 3 1 2 4 5");
    IDS("cbabed", "3 2 1 2 5 4");
    IDS("cbacde", "3 2 1 3 4 5");
    reset();
    /* format 2: three class definitions, each naming its own glyph 1 */
    lnode *crule = offsets(1, N(chain_rule(1, I(1), 2, I(2), 1, I(1), 1, I(1, 1))));
    lnode *c2 = node();
    w16(c2, 2); o16(c2, cov(1, 0));
    o16(c2, classes(1, 3, 3, 1)); o16(c2, classes(2, 1, 1, 1, 2, 2, 2)); o16(c2, classes(1, 4, 4, 1));
    w16(c2, 2); o16(c2, NULL); o16(c2, crule);
    GSUB_LOOKUPS(1, lookup(6, 0, c2), to_z(2));
    build();
    IDS("cabd", "3 1 26 4");
    IDS("dabd", "4 1 2 4");
    IDS("cabc", "3 1 2 3");
    IDS("cadd", "3 1 4 4");
    reset();
    /* the next glyph tried is the one after the input, not after the
     * lookahead */
    GSUB_LOOKUPS(1, lookup(6, 0, chain3(0, NULL, 1, N(cov(1, 0)), 1, N(cov(1, 0)), 1, I(0, 1))),
                 lookup(1, 0, one(1, 2)));
    build();
    IDS("aaa", "2 2 1");
    reset();
    GSUB_LOOKUPS(1, lookup(5, 0, context3(2, N(cov(1, 0), cov(1, 0)), 1, I(0, 1))), lookup(1, 0, one(1, 2)));
    build();
    IDS("aaa", "2 1 1");
    IDS("aaaa", "2 1 2 1");
}

static void test_nested(void) {
    reset();
    gdef_standard();
    /* the positions count in the sequence as changed: a becomes d e, then
     * position 1 is e, and position 3 is c */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(3, N(cov(1, 0), cov(2, 0), cov(3, 0)), 3, I(0, 1, 1, 2, 3, 3))),
                 lookup(2, 0, sequence(1, 2, I(4, 5))), lookup(1, 0, one(5, 25)), lookup(1, 0, one(3, 26)));
    build();
    SHAPES("abcx", "4@0:504 25@0:525 2@1:502 26@2:526 24@3:524");
    reset();
    /* a ligature of positions 1 and 2, then position 2 is d */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(4, N(cov(1, 0), cov(2, 0), cov(3, 0), cov(4, 0)), 2, I(1, 1, 2, 2))),
                 lookup(4, 0, ligatures(2, 1, N(ligature(35, 2, 3)))), lookup(1, 0, one(4, 26)));
    build();
    SHAPES("abcdx", "1@0:501 35@1:535 26@3:526 24@4:524");
    /* the input shrank, so what follows it is still tried next */
    SHAPES("abcdabcd", "1@0:501 35@1:535 26@3:526 1@4:501 35@5:535 26@7:526");
    reset();
    /* the ligature takes a glyph past the input */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(2, N(cov(1, 0), cov(2, 0)), 1, I(1, 1))),
                 lookup(4, 0, ligatures(2, 1, N(ligature(35, 2, 3)))));
    build();
    IDS("abcab", "1 35 1 2");
    reset();
    /* the inner context skips marks by its own flag */
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(5, 0, context3(1, N(cov(1, 0)), 1, I(0, 1))),
                 lookup(5, 0x0008, context3(2, N(cov(1, 0), cov(2, 0)), 1, I(1, 2))), to_z(2));
    build();
    IDS("a\xcc\x81" "b", "1 30 26");
    /* six contexts inside one another still reach the substitution; seven don't */
    for (int deep = TXT_MAX_NEST; deep <= TXT_MAX_NEST + 1; deep++) {
        reset();
        lnode *lk[12];
        for (int i = 0; i < deep; i++) lk[i] = lookup(5, 0, context3(1, N(cov(1, 0)), 1, I(0, i + 1)));
        lk[deep] = lookup(1, 0, one(1, 2));
        one_feature(&GSUB, "liga", 1, lk, deep + 1);
        build();
        IDS("a", deep <= TXT_MAX_NEST ? "2" : "1");
    }
    reset();
    /* a context that calls itself ends */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(1, N(cov(1, 0)), 2, I(0, 0, 0, 0))));
    build();
    IDS("aaaaaaaa", "1 1 1 1 1 1 1 1");
    reset();
    /* a lookup index past the list */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(1, N(cov(1, 0)), 2, I(0, 9, 0, 1))), lookup(1, 0, one(1, 2)));
    build();
    IDS("a", "2");
}

/* A ClassDef offset of 0: every glyph is class 0. */
static void test_null_classes(void) {
    reset();
    /* chained: a, followed by a glyph of class 0 by the lookahead's */
    lnode *cr = offsets(1, N(chain_rule(0, NULL, 1, NULL, 1, I(0), 1, I(0, 1))));
    lnode *c2 = node();
    w16(c2, 2); o16(c2, cov(1, 0)); o16(c2, NULL); o16(c2, classes(1, 1, 1, 1)); o16(c2, NULL);
    w16(c2, 2); o16(c2, NULL); o16(c2, cr);
    GSUB_LOOKUPS(1, lookup(6, 0, c2), to_z(1));
    build();
    for (int g = 1; g <= 26; g++) {
        char t[3] = { 'a', (char)('a' + g - 1), 0 };
        shape_str(t);
        CHECK_EQ(GL[0].glyph, 26);
    }
    reset();
    /* chained: the same before it */
    cr = offsets(1, N(chain_rule(1, I(0), 1, NULL, 0, NULL, 1, I(0, 1))));
    c2 = node();
    w16(c2, 2); o16(c2, cov(1, 0)); o16(c2, NULL); o16(c2, classes(1, 1, 1, 1)); o16(c2, NULL);
    w16(c2, 2); o16(c2, NULL); o16(c2, cr);
    GSUB_LOOKUPS(1, lookup(6, 0, c2), to_z(1));
    build();
    IDS("ba", "2 26");
    reset();
    /* the input's: every glyph picks the set of class 0 */
    c2 = node();
    w16(c2, 2); o16(c2, cov(1, 0)); o16(c2, NULL); w16(c2, 1); o16(c2, offsets(1, N(rule(2, I(0), 1, I(0, 1)))));
    GSUB_LOOKUPS(1, lookup(5, 0, c2), to_z(1));
    build();
    IDS("ac", "26 3");
    reset();
    /* pairs: both glyphs are class 0 */
    lnode *t = node();
    w16(t, 2); o16(t, cov(1, 0)); w16(t, 4); w16(t, 0); o16(t, NULL); o16(t, NULL); w16(t, 1); w16(t, 1);
    w16(t, -7);
    GPOS_LOOKUPS(1, lookup(2, 0, t));
    build();
    SHAPES("ac", "1@0:494 3@1:503");
}

/* Where the glyphs of a context are after one inserts or removes. */
static void test_edits(void) {
    reset();
    /* at the last input glyph: what follows the input has moved */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(1, N(cov(1, 0)), 1, I(0, 1))), lookup(2, 0, sequence(1, 2, I(24, 1))));
    build();
    IDS("a", "24 1");
    reset();
    /* just before the next input glyph, which a later record changes */
    GSUB_LOOKUPS(1, lookup(5, 0, context3(2, N(cov(1, 0), cov(2, 0)), 2, I(0, 1, 2, 2))),
                 lookup(2, 0, sequence(1, 2, I(1, 3))), to_z(2));
    build();
    IDS("ab", "1 3 26");
    reset();
    /* removing the last input glyph: the next one is still looked at */
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(5, 0, context3(2, N(cov(1, 0), cov(2, 0)), 1, I(0, 1))),
                 lookup(4, 0, ligatures(1, 1, N(ligature(35, 2, 2)))));
    build();
    IDS("ababab", "35 35 35");
    /* a rule that reads past the table doesn't end its set */
    reset();
    lnode *set = offsets(2, N(words(1, 0xffff), chain_rule(0, NULL, 1, NULL, 0, NULL, 1, I(0, 1))));
    lnode *c1 = node();
    w16(c1, 1); o16(c1, cov(1, 0)); w16(c1, 1); o16(c1, set);
    GSUB_LOOKUPS(1, lookup(6, 0, c1), to_z(1));
    build();
    IDS("a", "26");
    /* a context of 64 glyphs is the longest */
    for (int n = TXT_MAX_CONTEXT; n <= TXT_MAX_CONTEXT + 1; n++) {
        reset();
        lnode *covs[65], *a = cov(1, 0);
        for (int i = 0; i < n; i++) covs[i] = a;
        GSUB_LOOKUPS(1, lookup(5, 0, context3(n, covs, 1, I(0, 1))), to_z(1));
        build();
        char t[80];
        memset(t, 'a', (size_t)n);
        t[n] = 0;
        shape_str(t);
        CHECK_EQ(GL[0].glyph, n <= TXT_MAX_CONTEXT ? 26 : 1);
    }
    /* what a lookup passes over, backwards, is limited */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(6, 0x0008, chain3(1, N(cov(1, 0)), 1, N(cov(2, 0)), 0, NULL, 1, I(0, 1))), to_z(2));
    build();
    for (int marks = TXT_MAX_LOOKBACK; marks <= TXT_MAX_LOOKBACK + 1; marks++) {
        char t[1200] = "a";
        for (int i = 0; i < marks; i++) strcat(t, DIAERESIS);
        strcat(t, "b");
        shape_str(t);
        CHECK_EQ(GL[NGL - 1].glyph, marks <= TXT_MAX_LOOKBACK ? 26 : 2);
    }
}

static void test_extension_reverse(void) {
    reset();
    GSUB_LOOKUPS(2, lookup(7, 0, extension(1, one(1, 2))), lookup(7, 0, extension(7, extension(1, one(3, 4)))));
    build();
    IDS("ac", "2 3");
    reset();
    /* from the end: each a before a b becomes b, which makes the next match */
    GSUB_LOOKUPS(1, lookup(8, 0, reverse1(1, 2, 0, NULL, 1, N(cov(2, 0)))));
    build();
    IDS("aaab", "2 2 2 2");
    IDS("aaac", "1 1 1 3");
    reset();
    /* backtrack nearest first: c then d before the a */
    GSUB_LOOKUPS(1, lookup(8, 0, reverse1(1, 26, 2, N(cov(3, 0), cov(4, 0)), 0, NULL)));
    build();
    IDS("dca", "4 3 26");
    IDS("cda", "3 4 1");
    IDS("ca", "3 1");
}

/* ---- lookup flags ---- */

static void flag_case(int flag, int mfs, const char *mark, int want_ligature) {
    reset();
    gdef_standard();
    lnode *lk[] = { lookup2(4, flag, mfs, ligatures(1, 1, N(ligature(35, 2, 2))), NULL) };
    one_feature(&GSUB, "liga", 1, lk, 1);
    build();
    char t[16];
    snprintf(t, sizeof t, "a%sb", mark);
    shape_str(t);
    CHECK_EQ(NGL, want_ligature ? 2 : 3);
    CHECK_EQ(GL[0].glyph, want_ligature ? 35 : 1);
}

#define ACUTE "\xcc\x81"      /* 30: class 1 */
#define DOT "\xcc\xa3"        /* 32: class 2, set 1 */

static void test_mark_sets(void) {
    /* GDEF 1.2 has the sets too */
    flag_case(0x0010, 0, ACUTE, 1);
    for (int version = 2; version <= 3; version++) {
        reset();
        lnode *sets[3] = { cov(31, 0), cov(32, 0), cov(30, 0) };
        gdef_table(&GDEF, classes(2, 1, 26, 1, 30, 33, 3), NULL, 3, sets, NULL, 0);
        set16(&GDEF, 2, (unsigned)version);
        /* the set count is 2: a third offset is there but is no set */
        for (size_t i = 0; i + 4 <= GDEF.n; i += 2)
            if (GDEF.b[i] == 0 && GDEF.b[i + 1] == 1 && GDEF.b[i + 2] == 0 && GDEF.b[i + 3] == 3 && i >= 18)
                set16(&GDEF, i + 2, 2);
        lnode *lk[] = { lookup2(4, 0x0010, 2, ligatures(1, 1, N(ligature(35, 2, 2))), NULL),
                        lookup2(4, 0x0010, 0, ligatures(3, 1, N(ligature(36, 2, 4))), NULL) };
        one_feature(&GSUB, "liga", 2, lk, 2);
        build();
        IDS("a" ACUTE "b", "35 30");     /* no set 2: the acute is in none */
        IDS("c" ACUTE "d", "36 30");     /* and set 0 doesn't hold it */
        IDS("c" DIAERESIS "d", "3 31 4");
    }
}

static void test_flags(void) {
    flag_case(0, 0, ACUTE, 0);
    flag_case(0x0008, 0, ACUTE, 1);          /* ignore marks */
    flag_case(0x0002, 0, ACUTE, 0);          /* bases, not marks */
    flag_case(0x0004, 0, ACUTE, 0);
    flag_case(0x0100, 0, ACUTE, 0);          /* only class 1 is looked at */
    flag_case(0x0100, 0, DOT, 1);
    flag_case(0x0200, 0, ACUTE, 1);
    flag_case(0x0200, 0, DOT, 0);
    flag_case(0x0010, 0, ACUTE, 1);          /* only set 0 is looked at */
    flag_case(0x0010, 0, DIAERESIS, 0);
    flag_case(0x0010, 1, DIAERESIS, 1);
    flag_case(0x0010, 1, DOT, 0);
    flag_case(0x0010, 5, DIAERESIS, 1);      /* no such set: no mark is in it */
    flag_case(0x0110, 1, ACUTE, 1);          /* a set wins over a class */
    flag_case(0x0018, 0, DIAERESIS, 1);      /* ignoring marks wins over both */
    flag_case(0x0108, 0, ACUTE, 1);
    reset();
    gdef_standard();
    /* ignore base glyphs: two marks meet over the x between them */
    GSUB_LOOKUPS(1, lookup(4, 0x0002, ligatures(30, 1, N(ligature(38, 2, 31)))));
    build();
    IDS(ACUTE "x" DIAERESIS, "38 24");
    reset();
    gdef_standard();
    /* ignore ligatures: c becomes glyph 35, which a b then passes over */
    GSUB_LOOKUPS(2, lookup(1, 0, one(3, 35)), lookup(4, 0x0004, ligatures(1, 1, N(ligature(36, 2, 2)))));
    build();
    IDS("acb", "36 35");
    reset();
    gdef_standard();
    /* the first glyph is not tested against the flag, only the others */
    GSUB_LOOKUPS(1, lookup(1, 0x0008, one(30, 31)));
    build();
    IDS(ACUTE, "31");
    reset();
    /* without GDEF a ligature made is a ligature */
    GSUB_LOOKUPS(2, lookup(4, 0, ligatures(3, 1, N(ligature(35, 2, 4)))),
                 lookup(4, 0x0004, ligatures(1, 1, N(ligature(36, 2, 2)))));
    build();
    IDS("acdb", "36 35");
    reset();
    /* without GDEF, Unicode says what a mark is */
    GSUB_LOOKUPS(1, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))));
    build();
    IDS("a" ACUTE "b", "35 30");
    IDS("a" "c" "b", "1 3 2");
}

/* ---- which lookups ---- */

static void test_selection(void) {
    reset();
    lnode *lk[] = { lookup(1, 0, one(1, 2)), lookup(1, 0, one(2, 3)) };
    lb_feature f[] = { { .tag = "calt", .n = 1, .lookups = { 1 } }, { .tag = "liga", .n = 1, .lookups = { 0 } } };
    simple_layout(&GSUB, f, 2, lk, 2);
    build();
    IDS("a", "3");                 /* in the lookup list's order, not the features' */
    feature("calt", 0);
    IDS("a", "2");
    feature("calt", 1);            /* the later entry wins */
    IDS("a", "3");
    NFEAT = 0;
    /* what is on without asking */
    static const char *const on[] = { "ccmp", "locl", "rlig", "liga", "calt", "clig" };
    static const char *const off[] = { "dlig", "hlig", "salt", "ss01", "tnum", "zero", "case", "frac" };
    for (int i = 0; i < 14; i++) {
        reset();
        lnode *l1[] = { lookup(1, 0, one(1, 2)) };
        one_feature(&GSUB, i < 6 ? on[i] : off[i - 6], 1, l1, 1);
        build();
        IDS("a", i < 6 ? "2" : "1");
        feature(i < 6 ? on[i] : off[i - 6], i < 6 ? 0 : 1);
        IDS("a", i < 6 ? "1" : "2");
        NFEAT = 0;
    }
    static const char *const pos_on[] = { "kern", "mark", "mkmk" };
    for (int i = 0; i < 4; i++) {
        reset();
        lnode *l1[] = { lookup(1, 0, words(4, 1, 8, 4, -1)) };
        lnode *t = node();
        w16(t, 1); o16(t, cov(1, 0)); w16(t, 4); w16(t, -1);
        l1[0] = lookup(1, 0, t);
        one_feature(&GPOS, i < 3 ? pos_on[i] : "palt", 1, l1, 1);
        build();
        SHAPES("a", i < 3 ? "1@0:500" : "1@0:501");
    }
    /* scripts and languages: a becomes b, c, d or e */
    reset();
#define L4 { lookup(1, 0, one(1, 2)), lookup(1, 0, one(1, 3)), lookup(1, 0, one(1, 4)), lookup(1, 0, one(1, 5)) }
    lnode *l4[] = L4;
    lb_feature ff[] = { { .tag = "liga", .n = 1, .lookups = { 0 } }, { .tag = "liga", .n = 1, .lookups = { 1 } },
                        { .tag = "liga", .n = 1, .lookups = { 2 } }, { .tag = "zzzz", .n = 1, .lookups = { 3 } } };
    lb_script s[] = {
        { .tag = "DFLT", .n = 1, .features = { 0 }, .required = 0xffff },
        { .tag = "grek", .n = 0, .required = 3 },
        { .tag = "latn", .n = 1, .features = { 1 }, .required = 0xffff, .lang = "TRK ", .ln = 1, .lfeatures = { 2 } },
    };
    layout_table(&GSUB, s, 3, ff, 4, l4, 4);
    build();
    IDS("a", "2");
    SCRIPT = TXT_TAG('c', 'y', 'r', 'l');
    IDS("a", "2");
    SCRIPT = TXT_TAG('g', 'r', 'e', 'k');
    IDS("a", "5");                 /* a required feature, whatever its tag */
    feature("zzzz", 0);
    IDS("a", "5");
    NFEAT = 0;
    SCRIPT = TXT_TAG('l', 'a', 't', 'n');
    IDS("a", "3");
    LANG = TXT_TAG('T', 'R', 'K', ' ');
    IDS("a", "4");
    LANG = TXT_TAG('D', 'E', 'U', ' ');
    IDS("a", "3");
    SCRIPT = LANG = 0;
    /* no DFLT and no such script: nothing */
    reset();
    lnode *l5[] = L4;
    lb_script only = { .tag = "latn", .n = 1, .features = { 0 }, .required = 0xffff };
    layout_table(&GSUB, &only, 1, ff, 4, l5, 4);
    build();
    IDS("a", "1");
    /* feature and lookup indices past their lists are passed over */
    reset();
    lnode *l6[] = L4;
    lb_script wild = { .tag = "DFLT", .n = 2, .features = { 200, 0 }, .required = 77 };
    lb_feature wf = { .tag = "liga", .n = 3, .lookups = { 90, 4, 0 } };
    layout_table(&GSUB, &wild, 1, &wf, 1, l6, 4);
    build();
    IDS("a", "2");
    CHECK_EQ(PLAN.n_gsub, 1);       /* lookup 4 of 4 isn't one */
    /* a lookup two features name gets the larger value, whichever comes
     * first */
    for (int k = 0; k < 2; k++) {
        reset();
        lnode *alt[] = { lookup(3, 0, sequence(1, 3, I(2, 3, 4))) };
        lb_feature two[] = { { .tag = k ? "bbbb" : "aaaa", .n = 1, .lookups = { 0 } },
                             { .tag = k ? "aaaa" : "bbbb", .n = 1, .lookups = { 0 } } };
        simple_layout(&GSUB, two, 2, alt, 1);
        build();
        feature("aaaa", 3);
        feature("bbbb", 1);
        IDS("a", "4");
        NFEAT = 0;
    }
    /* at most 512 lookups are kept, the lowest ones, however they are listed */
    reset();
    static int many[600];
    for (int i = 0; i < 600; i++) many[i] = 599 - i;
    lb_feature mf = { .tag = "liga", .n = 600, .many = many };
    static lnode *all[600];
    all[0] = lookup(1, 0, one(1, 2));
    for (int i = 1; i < 600; i++) all[i] = all[0];
    lb_script ms = { .tag = "DFLT", .n = 1, .features = { 0 }, .required = 0xffff };
    layout_table(&GSUB, &ms, 1, &mf, 1, all, 600);
    build();
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_OK);
    CHECK_EQ(PLAN.n_gsub, TXT_MAX_PLAN_LOOKUPS);
    CHECK_EQ(PLAN.gsub[0].lookup, 0);
    CHECK_EQ(PLAN.gsub[511].lookup, 511);
    reset();
    for (int i = 0; i < 600; i++) many[i] = i;
    all[0] = lookup(1, 0, one(1, 2));
    for (int i = 1; i < 600; i++) all[i] = all[0];
    layout_table(&GSUB, &ms, 1, &mf, 1, all, 600);
    build();
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_OK);
    CHECK_EQ(PLAN.n_gsub, TXT_MAX_PLAN_LOOKUPS);
    CHECK_EQ(PLAN.gsub[511].lookup, 511);
}

/* ---- GPOS ---- */

/* xPlacement, yPlacement, xAdvance, yAdvance */
static lnode *single_pos(int glyph, int format, const int *v) {
    lnode *t = node();
    int n = 0;
    for (int b = 0; b < 8; b++) n += format >> b & 1;
    w16(t, 1); o16(t, cov(glyph, 0)); w16(t, format);
    for (int i = 0; i < n; i++) w16(t, v[i]);
    return t;
}

static void test_single_pos(void) {
    reset();
    GPOS_LOOKUPS(1, lookup(1, 0, single_pos(1, 0x000f, I(10, 20, 30, 40))));
    build();
    SHAPES("ab", "1@0:531<10,20> 2@1:502");    /* yAdvance is for vertical text */
    reset();
    /* format 2: a row per covered glyph; only the fields named are there */
    lnode *t = node();
    w16(t, 2); o16(t, cov(1, 2, 0)); w16(t, 0x0006); w16(t, 2);
    w16(t, 7); w16(t, -100); w16(t, -8); w16(t, 100);
    GPOS_LOOKUPS(2, lookup(1, 0, t), lookup(1, 0, single_pos(1, 0x0001, I(3))));
    build();
    SHAPES("abc", "1@0:401<3,7> 2@1:602<0,-8> 3@2:503");  /* two lookups add up */
    reset();
    /* format 2 with fewer rows than glyphs covered */
    lnode *u = node();
    w16(u, 2); o16(u, cov(1, 2, 0)); w16(u, 0x0004); w16(u, 1); w16(u, -100); w16(u, -200);
    GPOS_LOOKUPS(1, lookup(1, 0, u));
    build();
    SHAPES("ab", "1@0:401 2@1:502");
    reset();
    /* a device table in a font that doesn't vary is left out, and reserved
     * value bits make the subtable unreadable */
    lnode *d = node();
    w16(d, 1); o16(d, cov(1, 0)); w16(d, 0x0044); w16(d, -1); o16(d, words(4, 11, 11, 1, 0x4000));
    GPOS_LOOKUPS(2, lookup(1, 0, d), lookup(1, 0, single_pos(2, 0x0104, I(5, 5))));
    build();
    SHAPES("ab", "1@0:500 2@1:502");
}

/* PairPos format 1 for one first glyph: n (second, values...) records. */
static lnode *pair1(int first, int f1, int f2, int n, int size, const int *rec) {
    lnode *set = node(), *t = node();
    w16(set, n);
    for (int i = 0; i < n * size; i++) w16(set, rec[i]);
    w16(t, 1); o16(t, cov(first, 0)); w16(t, f1); w16(t, f2); w16(t, 1); o16(t, set);
    return t;
}

static void test_pair(void) {
    reset();
    GPOS_LOOKUPS(1, lookup(2, 0, pair1(1, 4, 0, 4, 2, I(1, -10, 3, -20, 5, -30, 7, -40))));
    build();
    SHAPES("ab", "1@0:501 2@1:502");
    SHAPES("aaacaeagah", "1@0:491 1@1:491 1@2:481 3@3:503 1@4:471 5@5:505 1@6:461 7@7:507 1@8:501 8@9:508");
    reset();
    /* with values for the second glyph, it isn't a first glyph again */
    GPOS_LOOKUPS(1, lookup(2, 0, pair1(1, 4, 4, 1, 3, I(1, -10, -20))));
    build();
    SHAPES("aaa", "1@0:491 1@1:481 1@2:501");
    reset();
    /* format 2: first classes a=0 (covered), b=1; second classes c=1 */
    lnode *t = node();
    w16(t, 2); o16(t, cov(1, 2, 0)); w16(t, 4); w16(t, 1); o16(t, classes(1, 2, 2, 1));
    o16(t, classes(2, 3, 3, 1, 4, 4, 2)); w16(t, 2); w16(t, 2);
    w16(t, -1); w16(t, 11); w16(t, -2); w16(t, 12);       /* (0,0) (0,1) */
    w16(t, -3); w16(t, 13); w16(t, -4); w16(t, 14);       /* (1,0) (1,1) */
    GPOS_LOOKUPS(1, lookup(2, 0, t));
    build();
    /* each record: the first glyph's advance, the second's placement */
    SHAPES("aa", "1@0:500 1@1:501<11,0>");
    SHAPES("ac", "1@0:499 3@1:503<12,0>");
    SHAPES("ba", "2@0:499 1@1:501<13,0>");
    SHAPES("bc", "2@0:498 3@1:503<14,0>");
    SHAPES("ad", "1@0:501 4@1:504");             /* class 2: past the class counts */
    SHAPES("ca", "3@0:503 1@1:501");             /* c isn't covered */
    reset();
    /* a class array: c is class 1, d and on are past it */
    lnode *f1 = node();
    w16(f1, 2); o16(f1, cov(1, 0)); w16(f1, 4); w16(f1, 0); o16(f1, classes(0)); o16(f1, words(5, 1, 3, 1, 1, 1));
    w16(f1, 1); w16(f1, 2); w16(f1, -1); w16(f1, -2);
    words(2, 1, 1);
    GPOS_LOOKUPS(1, lookup(2, 0, f1));
    build();
    SHAPES("ac", "1@0:499 3@1:503");
    SHAPES("ad", "1@0:500 4@1:504");
    SHAPES("ab", "1@0:500 2@1:502");
    reset();
    gdef_standard();
    /* the pair is formed over a mark */
    GPOS_LOOKUPS(1, lookup(2, 0x0008, pair1(1, 4, 0, 1, 2, I(2, -50))));
    build();
    SHAPES("a" ACUTE "b", "1@0:451 30@0:0 2@3:502");
    /* and across a soft hyphen, which shows nothing */
    SHAPES("a\xc2\xad" "b", "1@0:451 2@3:502");
}

static void test_variations(void) {
    var_axis ax = { "wght", 100, 400, 900 };
    reset();
    fvar_table(&FVAR, &ax, 1);
    var_region r = { { { 0, 1, 1 } } };
    static const int deltas[] = { -100, 10, 100 };
    var_data d = { .items = 3, .words = 1, .nregions = 1, .regions = { 0 }, .deltas = deltas };
    static fb store;
    store.n = 0;
    var_store(&store, 1, &r, 1, &d, 1);
    gdef_table(&GDEF, NULL, NULL, 0, NULL, store.b, store.n);
    lnode *t = node();
    w16(t, 1); o16(t, cov(1, 0)); w16(t, 0x0044); w16(t, -50); o16(t, variation_index(0, 0));
    lnode *mk = mark_pos(cov(30, 0), cov(2, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                         anchor_rows(1, 1, N(anchor3(100, 200, variation_index(0, 1), variation_index(0, 0)))));
    /* xAdvance, a yAdvance that is passed over, and then xAdvance's table */
    lnode *u = node();
    w16(u, 1); o16(u, cov(3, 0)); w16(u, 0x004c); w16(u, 0); w16(u, 77); o16(u, variation_index(0, 2));
    GPOS_LOOKUPS(3, lookup(1, 0, t), lookup(4, 0, mk), lookup(1, 0, u));
    build();
    txt_instance in;
    INSTANCE = &in;
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    SHAPES("a", "1@0:451");
    SHAPES("b" ACUTE, "2@0:502 30@0:0<-402,200>");
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'g', 'h', 't'), 900), TXT_OK);
    SHAPES("a", "1@0:351");
    SHAPES("b" ACUTE, "2@0:502 30@0:0<-392,100>");
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'g', 'h', 't'), 650), TXT_OK);
    SHAPES("a", "1@0:401");
    /* 1/4096 of the way: -100 * 4 / 16384 is kept to 1/64 of a unit */
    in.coord[0] = 4;
    shape_str("a");
    CHECK_EQ(GL[0].x_advance, (501 - 50) * 64 - 2);
    shape_str("c");
    CHECK_EQ(GL[0].x_advance, 503 * 64 + 2);
    INSTANCE = NULL;
}

/* a and b take marks of class 0 (30, 31) and 1 (32); b has no class 1. */
static lnode *base_marks(void) {
    lnode *m = mark_array(4, I(0, 0, 1, 0),
                          N(anchor(10, 500), anchor2(15, 510, 3), anchor3(20, 0, NULL, NULL), anchor(0, 0)));
    lnode *b = anchor_rows(2, 2, N(anchor(250, 700), anchor(260, -20), anchor(300, 710), NULL));
    return mark_pos(cov(30, 31, 32, 33, 0), cov(1, 2, 0), 2, m, b);
}

static void test_mark_base(void) {
    reset();
    gdef_standard();
    GPOS_LOOKUPS(1, lookup(4, 0, base_marks()));
    build();
    /* the base's anchor less the mark's, from the pen after the base */
    SHAPES("a" ACUTE, "1@0:501 30@0:0<-261,200>");
    SHAPES("a" ACUTE DIAERESIS, "1@0:501 30@0:0<-261,200> 31@0:0<-266,190>");
    SHAPES("a" DOT, "1@0:501 32@0:0<-261,-20>");
    SHAPES("a" DOT ACUTE, "1@0:501 32@0:0<-261,-20> 30@0:0<-261,200>");
    SHAPES("b" ACUTE "a", "2@0:502 30@0:0<-212,210> 1@3:501");
    SHAPES("b" DOT, "2@0:502 32@0:0");            /* no anchor for this class */
    SHAPES("c" ACUTE, "3@0:503 30@0:0");          /* not a base it knows */
    SHAPES(ACUTE "a", "30@0:0 1@2:501");          /* nothing before it */
    /* an attached mark takes no room; one on its own keeps its advance */
    SHAPES("a\xcc\xb1" "b", "1@0:501 33@0:0<-251,700> 2@3:502");
    SHAPES("c\xcc\xb1", "3@0:503 33@0:400");
    /* a mark class the subtable doesn't have */
    reset();
    gdef_standard();
    lnode *bad = mark_pos(cov(30, 0), cov(1, 2, 0), 2, mark_array(1, I(2), N(anchor(10, 500))),
                          anchor_rows(2, 2, N(anchor(1, 1), anchor(2, 2), anchor(3, 3), anchor(4, 4))));
    GPOS_LOOKUPS(1, lookup(4, 0, bad));
    build();
    SHAPES("a" ACUTE, "1@0:501 30@0:0");
    /* a later lookup that moves the base carries its marks along */
    reset();
    gdef_standard();
    GPOS_LOOKUPS(2, lookup(4, 0, base_marks()), lookup(1, 0, single_pos(1, 0x0007, I(5, 6, 9))));
    build();
    SHAPES("a" ACUTE, "1@0:510<5,6> 30@0:0<-265,206>");
    /* and one that moves the mark adds to the attachment */
    reset();
    gdef_standard();
    GPOS_LOOKUPS(2, lookup(4, 0, base_marks()), lookup(1, 0, single_pos(30, 0x0003, I(1, 2))));
    build();
    SHAPES("a" ACUTE, "1@0:501 30@0:0<-260,202>");
    /* the base is looked for at most TXT_MAX_LOOKBACK marks back */
    reset();
    gdef_standard();
    GPOS_LOOKUPS(1, lookup(4, 0, base_marks()));
    build();
    for (int marks = TXT_MAX_LOOKBACK; marks <= TXT_MAX_LOOKBACK + 1; marks++) {
        char t[1200] = "a";
        for (int i = 0; i < marks; i++) strcat(t, DIAERESIS);
        strcat(t, ACUTE);
        shape_str(t);
        CHECK_EQ(NGL, (size_t)marks + 2);
        CHECK_EQ(GL[NGL - 1].y_offset, marks <= TXT_MAX_LOOKBACK ? 200 * 64 : 0);
    }
}

static void test_mark_mark(void) {
    reset();
    gdef_standard();
    lnode *mm = mark_pos(cov(31, 0), cov(30, 0), 1, mark_array(1, I(0), N(anchor(15, 510))),
                         anchor_rows(1, 1, N(anchor(12, 900))));
    GPOS_LOOKUPS(2, lookup(4, 0, base_marks()), lookup(6, 0, mm));
    build();
    /* 30 at (-261,200); 31 on it: 12 - 15 and 900 - 510 more */
    SHAPES("a" ACUTE DIAERESIS, "1@0:501 30@0:0<-261,200> 31@0:0<-264,590>");
    /* not onto a mark that isn't the one before */
    SHAPES("a" ACUTE DOT DIAERESIS, "1@0:501 30@0:0<-261,200> 32@0:0<-261,-20> 31@0:0<-266,190>");
    reset();
    gdef_standard();
    /* but the filter can pass over the one between */
    lnode *mm2 = mark_pos(cov(31, 0), cov(30, 0), 1, mark_array(1, I(0), N(anchor(15, 510))),
                          anchor_rows(1, 1, N(anchor(12, 900))));
    GPOS_LOOKUPS(1, lookup2(6, 0x0100, 0, mm2, NULL));
    build();
    SHAPES("a" ACUTE DOT DIAERESIS, "1@0:501 30@0:0 32@0:0 31@0:0<-3,390>");
}

static void test_mark_ligature(void) {
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))));
    lnode *la = lig_array(2, 2, N(anchor(100, 700), anchor(110, -10), anchor(600, 710), NULL));
    lnode *ml = mark_pos(cov(30, 32, 0), cov(35, 0), 2, mark_array(2, I(0, 1), N(anchor(10, 500), anchor(20, 0))),
                         la);
    GPOS_LOOKUPS(1, lookup(5, 0, ml));
    build();
    /* the mark goes on the part of the ligature it followed in the text */
    SHAPES("a" ACUTE "b", "35@0:535 30@0:0<-445,200>");
    SHAPES("ab" ACUTE, "35@0:535 30@0:0<55,210>");
    SHAPES("a" DOT "b", "35@0:535 32@0:0<-445,-10>");
    SHAPES("ab" DOT, "35@0:535 32@0:0");
    SHAPES("a" ACUTE "b" ACUTE, "35@0:535 30@0:0<-445,200> 30@0:0<55,210>");
    /* each ligature keeps its own marks */
    SHAPES("a" ACUTE "bab" ACUTE, "35@0:535 30@0:0<-445,200> 35@4:535 30@4:0<55,210>");
    reset();
    gdef_standard();
    /* two ligatures joined: the parts of both are counted */
    GSUB_LOOKUPS(2, lookup(4, 0x0008, ligatures(1, 1, N(ligature(36, 2, 2)))),
                 lookup(4, 0x0008, ligatures(36, 1, N(ligature(35, 2, 3)))));
    lnode *la3 = lig_array(3, 1, N(anchor(100, 500), anchor(200, 500), anchor(300, 500)));
    lnode *ml3 = mark_pos(cov(30, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))), la3);
    GPOS_LOOKUPS(1, lookup(5, 0, ml3));
    build();
    SHAPES("a" ACUTE "bc", "35@0:535 30@0:0<-435,500>");
    SHAPES("ab" ACUTE "c", "35@0:535 30@0:0<-335,500>");
    SHAPES("abc" ACUTE, "35@0:535 30@0:0<-235,500>");
}

static void test_parts(void) {
    lnode *anchors[3];
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 3, 2, 3)))));
    for (int i = 0; i < 3; i++) anchors[i] = anchor(100 * (i + 1), 500);
    GPOS_LOOKUPS(1, lookup(5, 0, mark_pos(cov(30, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                                          lig_array(3, 1, anchors))));
    build();
    SHAPES("ab" ACUTE "c", "35@0:535 30@0:0<-335,500>");
    /* a ligature that is one part of a later one keeps its marks' places */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(2, lookup(4, 0x0008, ligatures(1, 1, N(ligature(36, 2, 2)))),
                 lookup(4, 0x0008, ligatures(3, 1, N(ligature(35, 2, 36)))));
    for (int i = 0; i < 3; i++) anchors[i] = anchor(100 * (i + 1), 500);
    GPOS_LOOKUPS(1, lookup(5, 0, mark_pos(cov(30, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                                          lig_array(3, 1, anchors))));
    build();
    SHAPES("ca" ACUTE "b", "35@0:535 30@0:0<-335,500>");
    SHAPES("cab" ACUTE, "35@0:535 30@0:0<-235,500>");
    /* two marks on different parts don't meet */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))));
    lnode *mm = mark_pos(cov(31, 0), cov(30, 0), 1, mark_array(1, I(0), N(anchor(15, 510))),
                         anchor_rows(1, 1, N(anchor(12, 900))));
    GPOS_LOOKUPS(1, lookup(6, 0, mm));
    build();
    SHAPES("a" ACUTE "b" DIAERESIS, "35@0:535 30@0:0 31@0:0");
    SHAPES("a" ACUTE DIAERESIS "b", "35@0:535 30@0:0 31@0:0<-3,390>");
    SHAPES("ab" ACUTE DIAERESIS, "35@0:535 30@0:0 31@0:0<-3,390>");
    /* marks joined into one mark stay on their part */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(2, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))),
                 lookup(4, 0, ligatures(30, 1, N(ligature(33, 2, 31)))));
    for (int i = 0; i < 2; i++) anchors[i] = anchor(100 * (i + 1), 500);
    GPOS_LOOKUPS(1, lookup(5, 0, mark_pos(cov(33, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                                          lig_array(2, 1, anchors))));
    build();
    SHAPES("a" ACUTE DIAERESIS "b", "35@0:535 33@0:0<-435,500>");
    /* a ligature as the glyph a mark stands on in a mark-to-mark lookup */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))));
    lnode *on = mark_pos(cov(30, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                         anchor_rows(1, 1, N(anchor(100, 500))));
    GPOS_LOOKUPS(1, lookup(6, 0, on));
    build();
    SHAPES("a" ACUTE "b", "35@0:535 30@0:0<-435,500>");
    /* a ligature glyph no substitution made of parts: marks go on the last */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(1, lookup(1, 0, one(3, 35)));
    for (int i = 0; i < 2; i++) anchors[i] = anchor(100 * (i + 1), 500);
    GPOS_LOOKUPS(1, lookup(5, 0, mark_pos(cov(30, 0), cov(35, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                                          lig_array(2, 1, anchors))));
    build();
    SHAPES("c" ACUTE, "35@0:535 30@0:0<-335,500>");
    /* a ligature made to the left of another leaves the other's marks alone */
    reset();
    gdef_standard();
    GSUB_LOOKUPS(2, lookup(4, 0x0008, ligatures(3, 1, N(ligature(36, 2, 4)))),
                 lookup(4, 0x0008, ligatures(1, 1, N(ligature(35, 2, 2)))));
    for (int i = 0; i < 2; i++) anchors[i] = anchor(100 * (i + 1), 500);
    GPOS_LOOKUPS(1, lookup(5, 0, mark_pos(cov(30, 0), cov(36, 0), 1, mark_array(1, I(0), N(anchor(0, 0))),
                                          lig_array(2, 1, anchors))));
    build();
    SHAPES("abc" ACUTE "d", "35@0:535 36@2:536 30@2:0<-436,500>");
}

static void test_pos_context(void) {
    reset();
    /* type 8: a after b; type 7: in "c d", d; type 9 around a single */
    lnode *back = chain3(1, N(cov(2, 0)), 1, N(cov(1, 0)), 0, NULL, 1, I(0, 3));
    lnode *ctx = context3(2, N(cov(3, 0), cov(4, 0)), 1, I(1, 4));
    GPOS_LOOKUPS(3, lookup(8, 0, back), lookup(7, 0, ctx), lookup(9, 0, extension(1, single_pos(5, 4, I(-5)))),
                 lookup(1, 0, single_pos(1, 4, I(-1))), lookup(1, 0, single_pos(4, 4, I(-2))));
    build();
    SHAPES("abacde", "1@0:501 2@1:502 1@2:500 3@3:503 4@4:502 5@5:500");
    /* cursive attachment (type 3) is not read */
    reset();
    lnode *cur = node();
    w16(cur, 1); o16(cur, cov(1, 0)); w16(cur, 1); o16(cur, anchor(0, 0)); o16(cur, anchor(9, 9));
    GPOS_LOOKUPS(1, lookup(3, 0, cur));
    build();
    SHAPES("aa", "1@0:501 1@1:501");
}

/* ---- right to left ---- */

static void test_rtl(void) {
    reset();
    gdef_standard();
    GPOS_LOOKUPS(1, lookup(4, 0, base_marks()));
    build();
    DIR = TXT_RTL;
    /* the glyphs from left to right; brackets mirrored */
    SHAPES("ab(", "41@2:541 2@1:502 1@0:501");
    SHAPES("a)", "40@1:540 1@0:501");
    /* a mark is drawn before its base, so it needs no step back */
    SHAPES("a" ACUTE "b", "2@3:502 30@0:0<240,200> 1@0:501");
    SHAPES("a" ACUTE DIAERESIS, "31@0:0<235,190> 30@0:0<240,200> 1@0:501");
    /* a mark on a mark: the one below is placed first */
    reset();
    gdef_standard();
    lnode *mm = mark_pos(cov(31, 0), cov(30, 0), 1, mark_array(1, I(0), N(anchor(15, 510))),
                         anchor_rows(1, 1, N(anchor(12, 900))));
    GPOS_LOOKUPS(3, lookup(4, 0, base_marks()), lookup(6, 0, mm), lookup(1, 0, single_pos(1, 0x0003, I(5, 6))));
    build();
    SHAPES("a" ACUTE DIAERESIS, "31@0:0<242,596> 30@0:0<245,206> 1@0:501<5,6>");
    /* a character without a mirror glyph keeps its own */
    SHAPES("\xc2\xab", "0@0:500");
    DIR = TXT_LTR;
}

/* ---- broken tables and limits ---- */

/* A lookup of 150 rules that never match, listed 40 times, then a to b:
 * 6,000 steps a character, more than TXT_WORK_PER_CHAR. */
static void test_work(void) {
    reset();
    lnode *r = rule(2, I(3), 0, NULL), *rules[150];
    for (int i = 0; i < 150; i++) rules[i] = r;
    lnode *c = node();
    w16(c, 1); o16(c, cov(1, 0)); w16(c, 1); o16(c, offsets(150, rules));
    lnode *slow = lookup(5, 0, c), *lk[41];
    for (int i = 0; i < 40; i++) lk[i] = slow;
    lk[40] = lookup(1, 0, one(1, 2));
    static int all[41];
    for (int i = 0; i < 41; i++) all[i] = i;
    lb_feature f = { .tag = "liga", .n = 41, .many = all };
    simple_layout(&GSUB, &f, 1, lk, 41);
    build();
    IDS("a", "2");
    char t[201];
    memset(t, 'a', 200);
    t[200] = 0;
    shape_str(t);
    CHECK_EQ(NGL, 200);                 /* still shaped, only not all of it */
    CHECK_EQ(GL[0].glyph, 1);
    CHECK_EQ(GL[199].glyph, 1);
}

/* Within one lookup too, nothing is tried once the steps are gone: 150 rules
 * that each compare 63 glyphs, then one that changes a. */
static void test_work_within(void) {
    reset();
    int in[63];
    for (int i = 0; i < 63; i++) in[i] = i < 62 ? 1 : 2;
    lnode *slow = rule(64, in, 0, NULL), *rules[151];
    for (int i = 0; i < 150; i++) rules[i] = slow;
    rules[150] = rule(1, NULL, 1, I(0, 1));
    lnode *c = node();
    w16(c, 1); o16(c, cov(1, 0)); w16(c, 1); o16(c, offsets(151, rules));
    GSUB_LOOKUPS(1, lookup(5, 0, c), lookup(1, 0, one(1, 26)));
    build();
    char t[301];
    memset(t, 'a', 300);
    t[300] = 0;
    shape_str(t);
    CHECK_EQ(NGL, 300);
    CHECK_EQ(GL[0].glyph, 26);
    CHECK_EQ(GL[299].glyph, 1);
}

/* A variation store with one region, listed `list` times by its one delta
 * set; the first of them moves by `delta`. */
static void long_store(fb *f, int list, int delta) {
    f->n = 0;
    p16(f, 1); p32(f, 12); p16(f, 1); p32(f, 12 + 4 + 6);
    p16(f, 1); p16(f, 1); p16(f, 0); p16(f, 16384); p16(f, 16384);
    p16(f, 1); p16(f, 1); p16(f, list);
    for (int i = 0; i < list; i++) p16(f, 0);
    p16(f, delta);
    for (int i = 1; i < list; i++) p8(f, 0);
}

static double seconds(clock_t since) { return (double)(clock() - since) / CLOCKS_PER_SEC; }

#define LONG_LIST 30000

/* A variation store costs what it lists, from the run's steps. */
static void test_variation_steps(void) {
    var_axis ax = { "wght", 100, 400, 900 };
    static fb store;
    txt_instance in;
    INSTANCE = &in;
    /* GPOS: a value with three VariationIndex tables, reached 900 times from
     * two nested contexts */
    reset();
    fvar_table(&FVAR, &ax, 1);
    long_store(&store, LONG_LIST, 5);
    gdef_table(&GDEF, NULL, NULL, 0, NULL, store.b, store.n);
    lnode *vi = variation_index(0, 0), *v = node();
    w16(v, 1); o16(v, cov(1, 0)); w16(v, 0x0070); o16(v, vi); o16(v, vi); o16(v, vi);
    static int outer[60], inner[60];
    for (int i = 0; i < 30; i++) {
        outer[2 * i + 1] = 1;
        inner[2 * i + 1] = 2;
    }
    GPOS_LOOKUPS(1, lookup(7, 0, context3(1, N(cov(1, 0)), 30, outer)),
                 lookup(7, 0, context3(1, N(cov(1, 0)), 30, inner)), lookup(1, 0, v));
    build();
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'g', 'h', 't'), 900), TXT_OK);
    CHECK_EQ(txt_plan_init(&PLAN, &F, &in, 0, 0, TXT_LTR, NULL, 0), TXT_OK);
    uint64_t steps = 0;
    clock_t t = clock();
    CHECK_EQ(txt_shape_run(&PLAN, "a", 1, GL, 80, &NGL, NULL, &steps), TXT_OK);
    CHECK(seconds(t) < 1.0);
    CHECK_EQ(steps, TXT_WORK_BASE + TXT_WORK_PER_CHAR);
    /* two lists fit in one character's steps, three don't: nothing applied */
    CHECK_EQ(GL[0].x_offset, 0);
    CHECK_EQ(GL[0].x_advance, 501 * 64);

    /* HVAR: each advance walks the list */
    static fb hvar;
    hvar.n = 0;
    p16(&hvar, 1); p16(&hvar, 0); p32(&hvar, 20); p32(&hvar, 0); p32(&hvar, 0); p32(&hvar, 0);
    pbytes(&hvar, store.b, store.n);
    set32(&hvar, 8, (uint32_t)hvar.n);
    p8(&hvar, 0); p8(&hvar, 0); p16(&hvar, 1); p8(&hvar, 0); /* every glyph: set 0, row 0 */
    reset();
    fvar_table(&FVAR, &ax, 1);
    var_extra x[] = { { "fvar", &FVAR }, { "HVAR", &hvar } };
    build_var_font(&S, x, 2, &OUT);
    free(FONT_COPY);
    FONT_COPY = malloc(OUT.n);
    memcpy(FONT_COPY, OUT.b, OUT.n);
    CHECK_EQ(txt_font_open(&F, FONT_COPY, OUT.n, 0), TXT_OK);
    CHECK_EQ(txt_advance_at(&F, &in, 1), 506); /* one advance alone is not limited */
    static char many[1001];
    memset(many, 'a', 1000);
    t = clock();
    shape_str(many);
    CHECK(seconds(t) < 2.0);
    CHECK_EQ(NGL, 1000);
    /* (TXT_MAX_VAR_WORK + 1000 * TXT_WORK_PER_CHAR) / LONG_LIST advances */
    CHECK_EQ(GL[0].x_advance, 506 * 64);
    CHECK_EQ(GL[275].x_advance, 506 * 64);
    CHECK_EQ(GL[276].x_advance, 501 * 64);
    CHECK_EQ(GL[999].x_advance, 501 * 64);

    /* without HVAR the advance comes from gvar: 4095 tuples that each move
     * the advance's end by 1 */
    static var_tuple tuples[4095];
    static const int dx[] = { 0, 1, 0, 0 };
    for (int i = 0; i < 4095; i++)
        tuples[i] = (var_tuple){ .shared = 0, .npts = -1, .dx = dx, .ndx = 4 };
    static gvar_spec g;
    g.axes = 1;
    g.nshared = 1;
    g.shared[0][0] = 1;
    g.long_offsets = 1;
    g.data.n = 0;
    g.nglyphs = 0;
    end_var(&g);
    glyph_var(&g.data, 1, tuples, 4095, NULL, -2);
    end_var(&g);
    static fb gvar;
    gvar_table(&gvar, &g, NG);
    var_extra y[] = { { "fvar", &FVAR }, { "gvar", &gvar } };
    build_var_font(&S, y, 2, &OUT);
    free(FONT_COPY);
    FONT_COPY = malloc(OUT.n);
    memcpy(FONT_COPY, OUT.b, OUT.n);
    CHECK_EQ(txt_font_open(&F, FONT_COPY, OUT.n, 0), TXT_OK);
    CHECK_EQ(txt_advance_at(&F, &in, 1), 501 + 4095);
    t = clock();
    shape_str(many);
    CHECK(seconds(t) < 2.0);
    /* each costs 4095 headers and 4095 * 8 points: 224 leave 34,784, which
     * the points of one more fit into but not its headers as well */
    CHECK_EQ(GL[0].x_advance, (501 + 4095) * 64);
    CHECK_EQ(GL[224].x_advance, (501 + 4095) * 64);
    CHECK_EQ(GL[225].x_advance, 501 * 64);
    CHECK_EQ(GL[999].x_advance, 501 * 64);
    INSTANCE = NULL;
}

static void open_extra(const var_extra *x, int n) {
    build_var_font(&S, x, n, &OUT);
    free(FONT_COPY);
    FONT_COPY = malloc(OUT.n);
    memcpy(FONT_COPY, OUT.b, OUT.n);
    CHECK_EQ(txt_font_open(&F, FONT_COPY, OUT.n, 0), TXT_OK);
}

/* gvar data for glyphs 1 (a), 2 (b) and 4 (d): tuples that move the end of
 * the advance by 1 each. a: n_a tuples of all points. b: one tuple on
 * `shared` shared point numbers. d: 16 tuples of 2,500 points of their own. */
static void advance_gvar(fb *out, int n_a, int shared) {
    static var_tuple tuples[4095];
    static const int dx[] = { 0, 1, 0, 0 };
    static int points[4096], moves[4096];
    for (int i = 0; i < 4095; i++)
        tuples[i] = (var_tuple){ .shared = 0, .npts = -1, .dx = dx, .ndx = 4 };
    static gvar_spec g;
    g.axes = 1;
    g.nshared = 1;
    g.shared[0][0] = 1;
    g.long_offsets = 1;
    g.data.n = 0;
    g.nglyphs = 0;
    end_var(&g);
    glyph_var(&g.data, 1, tuples, n_a, NULL, -2);
    end_var(&g);
    if (shared) { /* point 1 first, the advance's end, and again and again */
        for (int i = 0; i < shared; i++) {
            points[i] = 1;
            moves[i] = !i;
        }
        var_tuple t = { .shared = 0, .npts = -2, .dx = moves, .ndx = shared };
        glyph_var(&g.data, 1, &t, 1, points, shared);
    } else {
        glyph_var(&g.data, 1, tuples, 1, NULL, -2);
    }
    end_var(&g);
    end_var(&g);
    static var_tuple heavy[16];
    static int own[2500], none[2500];
    for (int i = 0; i < 16; i++)
        heavy[i] = (var_tuple){ .shared = 0, .npts = 2500, .pts = own, .dx = none, .ndx = 2500 };
    glyph_var(&g.data, 1, heavy, 16, NULL, -2);
    end_var(&g);
    gvar_table(out, &g, NG);
}

static void test_advance_steps(void) {
    var_axis ax = { "wght", 100, 400, 900 };
    static fb gvar;
    static char t[2100];
    txt_instance in;
    INSTANCE = &in;
    reset();
    fvar_table(&FVAR, &ax, 1);
    var_extra x[] = { { "fvar", &FVAR }, { "gvar", &gvar } };

    /* the first glyph refused ends it: after 224 a's, d's 14th tuple doesn't
     * fit, and b, which would cost 9, gets nothing either */
    advance_gvar(&gvar, 4095, 0);
    open_extra(x, 2);
    CHECK_EQ(txt_instance_init(&in, &F), TXT_OK);
    CHECK_EQ(txt_instance_set(&in, &F, TXT_TAG('w', 'g', 'h', 't'), 900), TXT_OK);
    CHECK_EQ(txt_advance_at(&F, &in, 2), 503);
    memset(t, 'a', 224);
    strcpy(t + 224, "db");
    memset(t + 226, 'x', 774);
    t[1000] = 0;
    shape_str(t);
    CHECK_EQ(GL[223].x_advance, (501 + 4095) * 64);
    CHECK_EQ(GL[224].x_advance, 504 * 64);
    CHECK_EQ(GL[225].x_advance, 502 * 64);

    /* shared point numbers are paid for: 2,001 b's of 1 + 4,000 + 4,004 */
    advance_gvar(&gvar, 1, 4000);
    open_extra(x, 2);
    memset(t, 'b', 2000);
    t[2000] = 0;
    shape_str(t);
    CHECK_EQ(GL[0].x_advance, 503 * 64);
    CHECK_EQ(GL[1400].x_advance, 503 * 64);
    CHECK_EQ(GL[1999].x_advance, 502 * 64);

    /* and so are components: c takes a's metrics, and 199 more parts */
    fontspec keep = S;
    size_t at = S.glyf.n;
    p16(&S.glyf, -1); p32(&S.glyf, 0); p32(&S.glyf, 0);
    for (int i = 0; i < 200; i++) {
        p16(&S.glyf, 0x0002 | (i < 199 ? 0x0020 : 0x0200));
        p16(&S.glyf, i < 199 ? 5 : 1);
        p16(&S.glyf, 0);
    }
    for (int g = 4; g <= NG; g++) S.loca[g] += (uint32_t)(S.glyf.n - at);
    advance_gvar(&gvar, 4095, 0);
    open_extra(x, 2);
    memset(t, 'c', 1000);
    t[1000] = 0;
    shape_str(t);
    CHECK_EQ(GL[222].x_advance, (503 + 4095) * 64);
    CHECK_EQ(GL[223].x_advance, 503 * 64);
    S = keep;

    /* what just fits is taken: 1,024 lists of 8,192 are the whole allowance
     * of 1,024 characters */
    static fb store, hvar;
    long_store(&store, 8192, 5);
    hvar.n = 0;
    p16(&hvar, 1); p16(&hvar, 0); p32(&hvar, 20); p32(&hvar, 0); p32(&hvar, 0); p32(&hvar, 0);
    pbytes(&hvar, store.b, store.n);
    set32(&hvar, 8, (uint32_t)hvar.n);
    p8(&hvar, 0); p8(&hvar, 0); p16(&hvar, 1); p8(&hvar, 0);
    var_extra y[] = { { "fvar", &FVAR }, { "HVAR", &hvar } };
    open_extra(y, 2);
    memset(t, 'a', 1024);
    t[1024] = 0;
    shape_str(t);
    CHECK_EQ(GL[1023].x_advance, 506 * 64);
    INSTANCE = NULL;
}

/* The steps for 64 a's when a context of them applies its record `times`. */
static uint64_t edit_steps(lnode *(*edit)(void), int times) {
    reset();
    gdef_standard();
    lnode *covs[64], *a = cov(1, 0);
    for (int i = 0; i < 64; i++) covs[i] = a;
    static int rec[8];
    for (int i = 0; i < times; i++) {
        rec[2 * i] = 0;
        rec[2 * i + 1] = 1;
    }
    GSUB_LOOKUPS(1, lookup(5, 0, context3(64, covs, times, rec)), edit());
    build();
    char t[65];
    memset(t, 'a', 64);
    t[64] = 0;
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_OK);
    uint64_t steps = 0;
    CHECK_EQ(txt_shape_run(&PLAN, t, 64, GL, 512, &NGL, NULL, &steps), TXT_OK);
    return steps;
}
static lnode *edit_insert(void) { return lookup(2, 0, sequence(1, 2, I(1, 1))); }
static lnode *edit_remove(void) { return lookup(4, 0, ligatures(1, 1, N(ligature(1, 2, 1)))); }

/* Inserting or removing under a context moves its stored places: paid for,
 * a step for every eight of them. */
static uint64_t nested_edit_steps(int times) {
    reset();
    lnode *covs[64], *a = cov(1, 0);
    for (int i = 0; i < 64; i++) covs[i] = a;
    static int rec[8];
    for (int i = 0; i < times; i++) {
        rec[2 * i] = 0;
        rec[2 * i + 1] = 2;
    }
    GSUB_LOOKUPS(1, lookup(5, 0, context3(64, covs, 1, I(0, 1))), lookup(5, 0, context3(64, covs, times, rec)),
                 edit_insert());
    build();
    char t[65];
    memset(t, 'a', 64);
    t[64] = 0;
    CHECK_EQ(txt_plan_init(&PLAN, &F, NULL, 0, 0, TXT_LTR, NULL, 0), TXT_OK);
    uint64_t steps = 0;
    CHECK_EQ(txt_shape_run(&PLAN, t, 64, GL, 512, &NGL, NULL, &steps), TXT_OK);
    return steps;
}

static void test_edit_steps(void) {
    /* both contexts' places are paid for */
    CHECK(nested_edit_steps(2) - nested_edit_steps(1) >= 128 / 8 + 4);
    CHECK(edit_steps(edit_insert, 2) - edit_steps(edit_insert, 1) >= 64 / 8 + 4);
    CHECK(edit_steps(edit_remove, 2) - edit_steps(edit_remove, 1) >= 62 / 8 + 6);
}

/* A font that uses most of the above. */
static void full_font(int variable) { /* 2: long region lists and an HVAR */
    var_axis ax = { "wght", 100, 400, 900 };
    reset();
    static fb store;
    store.n = 0;
    if (variable) {
        fvar_table(&FVAR, &ax, 1);
        var_region r = { { { 0, 1, 1 } } };
        static const int deltas[] = { -100, 10 };
        var_data d = { .items = 2, .words = 1, .nregions = 1, .regions = { 0 }, .deltas = deltas };
        var_store(&store, 1, &r, 1, &d, 1);
    }
    static fb hvar;
    hvar.n = 0;
    if (variable == 2) {
        long_store(&store, 3000, -100);
        p16(&hvar, 1); p16(&hvar, 0); p32(&hvar, 20); p32(&hvar, 0); p32(&hvar, 0); p32(&hvar, 0);
        pbytes(&hvar, store.b, store.n);
        set32(&hvar, 8, (uint32_t)hvar.n);
        p8(&hvar, 0); p8(&hvar, 0); p16(&hvar, 1); p8(&hvar, 0);
    }
    lnode *sets[2] = { cov(31, 0), cov(32, 0) };
    gdef_table(&GDEF, classes(3, 1, 26, 1, 30, 33, 3, 35, 38, 2), classes(2, 30, 31, 1, 32, 33, 2), 2, sets,
               variable ? store.b : NULL, store.n);
    lnode *c2 = node();
    w16(c2, 2); o16(c2, cov(1, 2, 0)); o16(c2, classes(2, 1, 2, 1, 3, 3, 2)); w16(c2, 2); o16(c2, NULL);
    o16(c2, offsets(1, N(rule(2, I(2), 2, I(0, 1, 1, 2)))));
    lnode *c1 = node();
    w16(c1, 1); o16(c1, cov(1, 0)); w16(c1, 1);
    o16(c1, offsets(1, N(chain_rule(1, I(2), 2, I(2), 1, I(3), 1, I(1, 3)))));
    lnode *gs[] = {
        lookup(4, 0x0008, standard_ligatures()), lookup(2, 0, sequence(8, 3, I(1, 2, 8))),
        lookup(1, 0, single1(cov_range(1, 3), 2)), lookup(6, 0, c1), lookup(5, 0x0100, c2),
        lookup(7, 0, extension(8, reverse1(2, 1, 1, N(cov(3, 0)), 1, N(cov_range(1, 9))))),
        lookup(3, 0, sequence(4, 2, I(5, 6))),
        lookup2(5, 0x0010, 1, context3(2, N(cov(6, 0), cov_range(1, 26)), 2, I(0, 1, 1, 0)), NULL),
    };
    lb_feature f = { .tag = "liga", .n = 8, .lookups = { 0, 1, 2, 3, 4, 5, 6, 7 } };
    lb_script s[] = { { .tag = "DFLT", .n = 1, .required = 0xffff },
                      { .tag = "latn", .n = 1, .required = 0, .lang = "TRK ", .ln = 1 } };
    layout_table(&GSUB, s, 2, &f, 1, gs, 8);
    lnode *t = node();
    w16(t, 1); o16(t, cov(1, 0)); w16(t, 0x0044); w16(t, -50); o16(t, variation_index(0, 0));
    lnode *p2 = node();
    w16(p2, 2); o16(p2, cov(1, 2, 0)); w16(p2, 5); w16(p2, 2); o16(p2, classes(1, 2, 2, 1));
    o16(p2, classes(1, 3, 4, 1)); w16(p2, 2); w16(p2, 2);
    for (int i = 0; i < 12; i++) w16(p2, i - 6);
    lnode *mm = mark_pos(cov(31, 0), cov(30, 0), 1, mark_array(1, I(0), N(anchor(15, 510))),
                         anchor_rows(1, 1, N(anchor3(12, 900, variation_index(0, 1), words(4, 9, 9, 1, 0)))));
    lnode *ml = mark_pos(cov(30, 32, 0), cov(35, 36, 0), 2,
                         mark_array(2, I(0, 1), N(anchor(10, 500), anchor(20, 0))),
                         lig_array(2, 2, N(anchor(100, 700), anchor(110, -10), anchor(600, 710), NULL)));
    lnode *gp[] = {
        lookup(1, 0, t), lookup(2, 0x0008, pair1(3, 4, 1, 3, 3, I(1, -10, 2, 3, -20, 4, 5, -30, 6))),
        lookup(2, 0, p2), lookup(4, 0, base_marks()), lookup(5, 0, ml), lookup(6, 0x0010, mm),
        lookup(8, 0, chain3(1, N(cov_range(1, 9)), 1, N(cov_range(1, 9)), 1, N(cov_range(1, 9)), 1, I(0, 7))),
        lookup(9, 0, extension(1, single_pos(5, 0x000f, I(1, 2, 3, 4)))),
    };
    lb_feature pf = { .tag = "kern", .n = 8, .lookups = { 0, 1, 2, 3, 4, 5, 6, 7 } };
    lb_script ps = { .tag = "DFLT", .n = 1, .required = 0xffff };
    layout_table(&GPOS, &ps, 1, &pf, 1, gp, 8);
    var_extra x[] = { { "fvar", &FVAR }, { "HVAR", &hvar }, { "GDEF", &GDEF }, { "GSUB", &GSUB }, { "GPOS", &GPOS } };
    build_var_font(&S, x, 5, &OUT);
    free(FONT_COPY);
    FONT_COPY = malloc(OUT.n);
    memcpy(FONT_COPY, OUT.b, OUT.n);
    CHECK_EQ(txt_font_open(&F, FONT_COPY, OUT.n, 0), TXT_OK);
}

static const char *const PIECES[] = {
    "a", "b", "c", "d", "e", "f", "h", "i", "x", "1", "?", " ", "(", ")", ACUTE, DIAERESIS, DOT, "\xcc\xb1",
    "\xc2\xad", "\xe2\x80\x8d", "\xff", "\xc3", "ffi", "abab",
};

static size_t random_text(char *t, size_t room) {
    size_t n = 0, want = t_rand64() % 20;
    for (size_t i = 0; i < want; i++) {
        const char *p = PIECES[t_rand64() % (sizeof PIECES / sizeof *PIECES)];
        size_t l = strlen(p);
        if (n + l >= room) break;
        memcpy(t + n, p, l);
        n += l;
    }
    return n;
}

/* What must hold however broken the font is. */
static void invariants(const txt_font *f, int e, size_t len, size_t cap, const txt_glyph *g, size_t n, int rtl) {
    CHECK(e == TXT_OK || e == TXT_ENOSPACE);
    if (e) {
        CHECK_EQ(n, txt_shape_bound(len));
        CHECK(cap < txt_shape_bound(len));
        return;
    }
    CHECK(n <= cap);
    int bad = 0;
    for (size_t i = 0; i < n; i++) {
        bad += g[i].glyph >= f->num_glyphs || g[i].cluster >= len || g[i].y_advance;
        if (i) bad += rtl ? g[i].cluster > g[i - 1].cluster : g[i].cluster < g[i - 1].cluster;
    }
    CHECK_EQ(bad, 0);
}

static void run_one(const uint8_t *font, size_t size) {
    txt_font f;
    if (txt_font_open(&f, font, size, 0)) return;
    txt_instance in;
    txt_instance_init(&in, &f);
    if (f.axis_count == 1) in.coord[0] = (int16_t)(t_rand64() % 32769 - 16384);
    txt_feature ft = { TXT_TAG('l', 'i', 'g', 'a'), (uint32_t)(t_rand64() % 4) };
    uint32_t script = t_rand64() & 1 ? TXT_TAG('l', 'a', 't', 'n') : 0;
    uint32_t lang = t_rand64() & 1 ? TXT_TAG('T', 'R', 'K', ' ') : 0;
    int rtl = t_rand64() & 1;
    static txt_plan plan;
    CHECK_EQ(txt_plan_init(&plan, &f, &in, script, lang, rtl ? TXT_RTL : TXT_LTR, &ft, t_rand64() & 1),
             TXT_OK);
    char text[64];
    size_t len = random_text(text, sizeof text), n = 0;
    char *exact = malloc(len + 1);
    memcpy(exact, text, len);
    size_t cap = t_rand64() & 3 ? txt_shape_bound(len) : t_rand64() % (len + 4);
    txt_glyph *out = malloc(cap * sizeof *out + 1);
    uint64_t steps = 0;
    clock_t t = clock();
    int e = txt_shape_run(&plan, exact, len, out, cap, &n, NULL, &steps);
    CHECK(seconds(t) < 1.0);
    CHECK(steps <= TXT_WORK_BASE + (uint64_t)TXT_WORK_PER_CHAR * len);
    invariants(&f, e, len, cap, out, n, rtl);
    free(out);
    free(exact);
}

/* Every table cut at every length, at the very end of the allocation. */
static void test_truncated(void) {
    static const char *const tags[] = { "GDEF", "GSUB", "GPOS" };
    for (int variable = 0; variable < 2; variable++) {
        full_font(variable);
        for (int k = 0; k < 3; k++) {
            size_t dir = 0;
            for (int i = 0; i < (OUT.b[4] << 8 | OUT.b[5]); i++)
                if (!memcmp(OUT.b + 12 + 16 * i, tags[k], 4)) dir = 12 + 16 * (size_t)i;
            CHECK(dir);
            const uint8_t *r = OUT.b + dir;
            size_t off = (size_t)r[8] << 24 | (size_t)r[9] << 16 | (size_t)r[10] << 8 | r[11];
            size_t len = (size_t)r[12] << 24 | (size_t)r[13] << 16 | (size_t)r[14] << 8 | r[15];
            for (size_t cut = 0; cut <= len; cut++) {
                size_t size = OUT.n + cut;
                uint8_t *copy = malloc(size);
                memcpy(copy, OUT.b, OUT.n);
                memcpy(copy + OUT.n, OUT.b + off, cut);
                for (int b = 0; b < 4; b++) {
                    copy[dir + 8 + b] = (uint8_t)(OUT.n >> (24 - 8 * b));
                    copy[dir + 12 + b] = (uint8_t)(cut >> (24 - 8 * b));
                }
                for (int i = 0; i < 6; i++) run_one(copy, size);
                free(copy);
            }
        }
    }
}

static void test_fuzz(void) {
    static uint8_t master[3][sizeof OUT.b];
    size_t size[3], first[3];
    for (int v = 0; v < 3; v++) {
        full_font(v);
        size[v] = OUT.n;
        memcpy(master[v], OUT.b, OUT.n);
        /* where the layout tables start */
        first[v] = OUT.n - GPOS.n - GSUB.n - GDEF.n - 8;
        if (v == 2) first[v] -= 1000; /* and some of HVAR */
    }
    for (int it = 0; it < 320000; it++) {
        int v = it % 16 ? it & 1 : 2; /* the long one is slow to copy */
        uint8_t *copy = malloc(size[v]);
        memcpy(copy, master[v], size[v]);
        int changes = 1 + (int)(t_rand64() % 8);
        for (int i = 0; i < changes; i++) {
            size_t at = t_rand64() % 16 ? first[v] + t_rand64() % (size[v] - first[v]) : t_rand64() % size[v];
            uint64_t how = t_rand64() % 4;
            if (how == 0) copy[at] ^= (uint8_t)(1u << (t_rand64() % 8));
            else if (how == 1) copy[at] = (uint8_t)t_rand64();
            else if (how == 2) copy[at] = 0xff;
            else copy[at] = (uint8_t)(copy[at] + (t_rand64() & 1 ? 1 : -1));
        }
        run_one(copy, size[v]);
        free(copy);
    }
}

/* The unbroken full font gives what it should, so the fuzz starts from
 * something that runs. */
static void test_full(void) {
    full_font(0);
    shape_str("ffi" ACUTE "abab(1) h");
    CHECK(NGL > 8);
}

int main(void) {
    spec_init();
    test_plain();
    test_capacity();
    test_single();
    test_multiple_alternate();
    test_ligatures();
    test_context();
    test_chain();
    test_nested();
    test_edits();
    test_null_classes();
    test_extension_reverse();
    test_flags();
    test_mark_sets();
    test_selection();
    test_single_pos();
    test_pair();
    test_variations();
    test_mark_base();
    test_mark_mark();
    test_mark_ligature();
    test_parts();
    test_pos_context();
    test_rtl();
    test_work();
    test_work_within();
    test_variation_steps();
    test_advance_steps();
    test_edit_steps();
    test_full();
    test_truncated();
    test_fuzz();
    free(FONT_COPY);
    printf("test_text_shape: %d checks, %d failures\n", check_count, check_failures);
    return check_failures != 0;
}
