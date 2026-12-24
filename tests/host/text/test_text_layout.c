/* c2o-text layout (T6): lines, places, hit testing and selection, with the
 * numbers worked out by hand. Our own code.
 *
 * The fonts are layout_fonts.h's. At 10 px the main font (1000 units to the
 * em) has a-z 320 (5 px; i 128, l 160, m and w 480), a space 160, lines 768
 * high (ascent 9 px, descent 3 px) with the baseline at 576. The second
 * font (500 units) has Hebrew letters 384 wide, lines 1472 high.
 *
 * A line is written "start-end/content width@x", with "!" after an
 * ellipsised one; a glyph "c:x", c being its character (its mirror for a
 * mirrored one), "#n" for glyphs that stand for none. */
#include "gfx_test.h"
#include "layout.h"
#include "layout_fonts.h"
#include "ucd.h"

static lf_set LAT_SET, HEB_SET;
static fb LAT_B, LATL_B, LATN_B, AXES_B, HEB_B;
static txt_font LAT, LATL, LATN, AXES, HEB;
static const txt_font *FALL[TXT_MAX_FALLBACK];
static txt_style STY[4];
static txt_span SPAN[8];
static txt_paragraph P;
static txt_layout L;

static void fonts(void) {
    lf_latin(&LAT_SET);
    lf_hebrew(&HEB_SET);
    lf_build(&LAT_SET, 0, &LAT_B);
    lf_build(&LAT_SET, LF_LAYOUT, &LATL_B);
    lf_build(&HEB_SET, 0, &HEB_B);
    lf_build(&LAT_SET, LF_LAYOUT | LF_LATN, &LATN_B);
    CHECK_EQ(txt_font_open(&LATN, LATN_B.b, LATN_B.n, 0), TXT_OK);
    lf_build(&LAT_SET, LF_AXES, &AXES_B);
    CHECK_EQ(txt_font_open(&AXES, AXES_B.b, AXES_B.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&LAT, LAT_B.b, LAT_B.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&LATL, LATL_B.b, LATL_B.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&HEB, HEB_B.b, HEB_B.n, 0), TXT_OK);
}

/* A fresh paragraph: 10 px main font with the Hebrew one behind it,
 * wrapping, no width. */
static void para(const char *text) {
    memset(&P, 0, sizeof P);
    memset(STY, 0, sizeof STY);
    STY[0] = (txt_style){ .font = &LAT, .size = TXT_PX(10) };
    FALL[0] = &HEB;
    P.text = text;
    P.len = strlen(text);
    P.styles = STY;
    P.nstyles = 1;
    P.fallback = FALL;
    P.nfallback = 1;
    P.direction = TXT_DIR_AUTO;
    P.width = TXT_NO_WIDTH;
    P.wrap = 1;
}

static int make(void) {
    txt_layout_free(&L);
    int e = txt_layout_make(&L, &P, &t_al);
    CHECK_EQ(e, TXT_OK);
    return e;
}

static const char *lines(void) {
    static char s[4][1024];
    static int k;
    char *o = s[k = (k + 1) % 4];
    size_t n = 0;
    o[0] = 0;
    for (uint32_t i = 0; i < L.nlines && n < 900; i++) {
        const txt_line *l = &L.lines[i];
        n += (size_t)snprintf(o + n, 1024 - n, "%s%u-%u/%u %d@%d%s", i ? " | " : "", l->start, l->end, l->content,
                              l->width, l->x, l->ellipsis ? "!" : "");
    }
    return o;
}

static uint32_t cp_of(const txt_font *f, uint32_t glyph) {
    const lf_set *s = f == &HEB ? &HEB_SET : &LAT_SET;
    return glyph && glyph <= (uint32_t)s->n ? s->c[glyph - 1].cp : 0;
}

/* The glyphs of line i, left to right. */
static const char *glyphs(uint32_t i) {
    static char s[4][1024];
    static int k;
    char *o = s[k = (k + 1) % 4];
    size_t n = 0;
    o[0] = 0;
    if (i >= L.nlines) return "no line";
    for (uint32_t r = L.lines[i].first_run; r < L.lines[i].first_run + L.lines[i].nruns; r++) {
        const txt_run *run = &L.runs[r];
        for (uint32_t g = run->first_glyph; g < run->first_glyph + run->nglyphs && n < 900; g++) {
            uint32_t cp = cp_of(L.faces[run->face].font, L.glyphs[g].glyph);
            char c[8] = { 0 };
            if (!cp) snprintf(c, sizeof c, "#%u", L.glyphs[g].glyph);
            else if (cp < 0x80) c[0] = (char)cp;
            else if (cp < 0x800) { c[0] = (char)(0xC0 | cp >> 6); c[1] = (char)(0x80 | (cp & 63)); }
            else { c[0] = (char)(0xE0 | cp >> 12); c[1] = (char)(0x80 | (cp >> 6 & 63)); c[2] = (char)(0x80 | (cp & 63)); }
            n += (size_t)snprintf(o + n, 1024 - n, "%s%s:%d", n ? " " : "", c, L.glyphs[g].x);
        }
    }
    return o;
}

#define LINES(want) CHECK_STR(lines(), want)
#define GLYPHS(i, want) CHECK_STR(glyphs(i), want)

/* "א" "ב" "ג" */
#define ALEF "\xd7\x90"
#define BET "\xd7\x91"
#define GIMEL "\xd7\x92"

/* ---- the basics ---- */

static void test_one_line(void) {
    para("ab");
    make();
    LINES("0-2/2 640@0");
    GLYPHS(0, "a:0 b:320");
    CHECK_EQ(L.nlines, 1);
    CHECK_EQ(L.lines[0].top, 0);
    CHECK_EQ(L.lines[0].height, 768);
    CHECK_EQ(L.lines[0].baseline, 576);
    CHECK_EQ(L.glyphs[0].y, 576);
    CHECK_EQ(L.glyphs[0].cluster, 0);
    CHECK_EQ(L.glyphs[1].cluster, 1);
    CHECK_EQ(L.width, 640);
    CHECK_EQ(L.height, 768);
    CHECK_EQ(L.truncated, 0);
    CHECK_EQ(L.lines[0].rtl, 0);

    para("");
    make();
    LINES("0-0/0 0@0");
    CHECK_EQ(L.lines[0].height, 768);
    CHECK_EQ(L.height, 768);
    CHECK_EQ(L.nruns, 0);

    para("");
    P.text = NULL;
    make();
    LINES("0-0/0 0@0");

    /* a combining mark takes no room; a soft hyphen shows nothing */
    para("a\xcc\x81" "b\xc2\xad" "c");
    make();
    LINES("0-7/7 960@0");
    GLYPHS(0, "a:0 \xcc\x81:320 b:320 c:640");
}

static void test_wrap(void) {
    para("aaa bbb");
    P.width = 1300;
    make();
    LINES("0-4/3 960@0 | 4-7/7 960@0");
    CHECK_EQ(L.lines[1].top, 768);
    CHECK_EQ(L.lines[1].baseline, 768 + 576);
    CHECK_EQ(L.height, 1536);
    CHECK_EQ(L.width, 960);
    GLYPHS(0, "a:0 a:320 a:640  :960");
    GLYPHS(1, "b:0 b:320 b:640");

    para("aaa bbb"); /* exactly as wide as the text */
    P.width = 960 + 160 + 960;
    make();
    LINES("0-7/7 2080@0");
    P.width--;
    make();
    LINES("0-4/3 960@0 | 4-7/7 960@0");

    para("aaa    bbb"); /* spaces hang: they don't count */
    P.width = 960;
    make();
    LINES("0-7/3 960@0 | 7-10/10 960@0");

    para("aaa bbb");
    P.wrap = 0;
    P.width = 100;
    make();
    LINES("0-7/7 2080@0");

    para("\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x80"); /* ideographs break between */
    P.width = 1500;
    make();
    LINES("0-6/6 1280@0 | 6-9/9 640@0");
}

static void test_hard_breaks(void) {
    para("a\nbb\r\nc");
    make();
    LINES("0-2/1 320@0 | 2-6/4 640@0 | 6-7/7 320@0");
    CHECK_EQ(L.nlines, 3);
    GLYPHS(1, "b:0 b:320");
    para("a\n");
    make();
    LINES("0-2/1 320@0 | 2-2/2 0@0");
    para("\n\n");
    make();
    LINES("0-1/0 0@0 | 1-2/1 0@0 | 2-2/2 0@0");
    CHECK_EQ(L.height, 3 * 768);
    para("a \n b");
    make();
    LINES("0-3/1 320@0 | 3-5/5 480@0");
    /* other breaks: a line separator, a vertical tab, a paragraph separator */
    para("a\xe2\x80\xa8" "b\x0b" "c\xe2\x80\xa9" "d");
    make();
    LINES("0-4/1 320@0 | 4-6/5 320@0 | 6-10/7 320@0 | 10-11/11 320@0");
    /* a separator that only the bidi rules know (U+001C) */
    para("a\x1c" "b");
    make();
    LINES("0-2/1 320@0 | 2-3/3 320@0");
}

static void test_long_words(void) {
    para("aaaaaaaa");
    P.width = 960;
    make();
    LINES("0-3/3 960@0 | 3-6/6 960@0 | 6-8/8 640@0");

    para("ab c");
    P.width = 0;
    make();
    LINES("0-1/1 320@0 | 1-3/2 320@0 | 3-4/4 320@0");

    para("x aaaaaa"); /* the word starts on a line of its own, then is cut */
    P.width = 960;
    make();
    LINES("0-2/1 320@0 | 2-5/5 960@0 | 5-8/8 960@0");

    para("a\xcc\x81\xcc\x81" "b"); /* a cluster isn't cut */
    P.width = 0;
    make();
    LINES("0-5/5 320@0 | 5-6/6 320@0");
}

/* A no-break space and a figure space don't hang: they count. */
static void test_no_break_spaces(void) {
    para("aa\xc2\xa0");
    make();
    LINES("0-4/4 800@0");
    para("aa\xe2\x80\x87"); /* no font has it: the missing glyph */
    make();
    LINES("0-5/5 960@0");
    para("aa\xe2\x80\x83"); /* an em space hangs */
    make();
    LINES("0-5/2 640@0");
}

static void test_alignment(void) {
    para("ab");
    P.width = 1280;
    P.align = TXT_ALIGN_END;
    make();
    LINES("0-2/2 640@640");
    GLYPHS(0, "a:640 b:960");
    P.align = TXT_ALIGN_CENTRE;
    make();
    LINES("0-2/2 640@320");
    P.align = TXT_ALIGN_START;
    P.direction = TXT_DIR_RTL;
    make();
    LINES("0-2/2 640@640");
    CHECK_EQ(L.lines[0].rtl, 1);
    P.align = TXT_ALIGN_END;
    make();
    LINES("0-2/2 640@0");

    para("a\nbbb"); /* with no width, lines align to the widest */
    P.align = TXT_ALIGN_END;
    make();
    LINES("0-2/1 320@640 | 2-5/5 960@0");

    para("aaaa"); /* over the width: it starts at the start edge */
    P.width = 640;
    P.wrap = 0;
    P.align = TXT_ALIGN_END;
    make();
    LINES("0-4/4 1280@0");
    P.direction = TXT_DIR_RTL;
    make();
    LINES("0-4/4 1280@-640");
}

static void test_tabs(void) {
    para("a\tb");
    P.tab = 1000;
    make();
    LINES("0-3/3 1320@0");
    GLYPHS(0, "a:0 b:1000");
    para("aaaa\tb\t\tc");
    P.tab = 1000;
    make();
    GLYPHS(0, "a:0 a:320 a:640 a:960 b:2000 c:4000");
    para("a\tb"); /* the default: eight spaces */
    make();
    GLYPHS(0, "a:0 b:1280");
    para("aa\t"); /* a tab at the end hangs */
    P.tab = 1000;
    P.width = 640;
    make();
    LINES("0-3/2 640@0");
    para("aa\tbb"); /* stops count from the line's start on every line */
    P.tab = 1000;
    P.width = 900;
    make();
    LINES("0-3/2 640@0 | 3-5/5 640@0");

    para(ALEF "\t" BET); /* right to left, the stops count from the right */
    P.width = 2000;
    make();
    LINES("0-5/5 1664@336");
    GLYPHS(0, BET ":336 " ALEF ":1616");
}

/* A stop closer than half a space of the first style is passed over, so a
 * tab never shrinks to almost nothing: with a font whose characters are all
 * 600 units wide, eight end a hair before the default stop at 12 and 14 px. */
static void test_tab_minimum(void) {
    static lf_set set;
    static fb b;
    static txt_font mono;
    set.n = 0;
    set.upem = 1000;
    lf_add(&set, ' ', '~', 600);
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&mono, b.b, b.n, 0), TXT_OK);
    static const struct { int size, stop; } at[] = { { 12, 7376 }, { 14, 8608 } };
    for (int i = 0; i < 2; i++) {
        para("aaaaaaaa\tb");
        STY[0].font = &mono;
        STY[0].size = TXT_PX(at[i].size);
        make();
        CHECK_EQ(L.glyphs[L.nglyphs - 1].x, at[i].stop); /* the second stop */
    }
    /* a width given by the program too: "a" ends at 320, a space is 160 */
    static const struct { int tab, b; } w[] = { { 330, 660 }, { 400, 400 }, { 50, 400 }, { 1000, 1000 } };
    for (int i = 0; i < 4; i++) {
        para("a\tb");
        P.tab = w[i].tab;
        make();
        CHECK_EQ(L.glyphs[1].x, w[i].b);
    }
}

/* ---- fonts and styles ---- */

/* A font whose space has no width asks for no minimum: a tab at a stop
 * still goes on to the next one. */
static void test_tab_without_minimum(void) {
    static lf_set set;
    static fb b;
    static txt_font f;
    lf_latin(&set);
    lf_set_adv(&set, ' ', 0);
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&f, b.b, b.n, 0), TXT_OK);
    para("aa\tb"); /* "aa" ends on the first stop */
    STY[0].font = &f;
    P.tab = 640;
    make();
    LINES("0-4/4 1600@0");
    GLYPHS(0, "a:0 a:320 b:1280");
}

static void test_fallback(void) {
    para("a" ALEF);
    make();
    LINES("0-3/3 704@0");
    CHECK_EQ(L.nruns, 2);
    CHECK_EQ(L.runs[0].face, 0);
    CHECK_EQ(L.runs[1].face, 1);
    CHECK_EQ(L.lines[0].height, 1472);
    CHECK_EQ(L.lines[0].baseline, 1152);
    CHECK_EQ(L.glyphs[0].y, 1152);
    /* a character no font has: the main font's missing glyph */
    para("a\xe2\x98\xba");
    make();
    LINES("0-4/4 640@0");
    GLYPHS(0, "a:0 #0:320");
    CHECK_EQ(L.nruns, 1);
    /* a cluster stays in one font: the second has no combining mark */
    para(ALEF "\xcc\x81");
    make();
    CHECK_EQ(L.nruns, 1);
    CHECK_EQ(L.runs[0].face, 1);
    /* without the fallback it is the missing glyph */
    para("a" ALEF);
    P.nfallback = 0;
    make();
    GLYPHS(0, "a:0 #0:320");
}

static void test_styles(void) {
    para("aaaa");
    STY[1] = (txt_style){ .font = &LAT, .size = TXT_PX(20), .colour = 1 };
    P.nstyles = 2;
    SPAN[0] = (txt_span){ 0, 0 };
    SPAN[1] = (txt_span){ 2, 1 };
    P.spans = SPAN;
    P.nspans = 2;
    make();
    LINES("0-4/4 1920@0");
    CHECK_EQ(L.lines[0].height, (18 + 5) * 64);
    CHECK_EQ(L.lines[0].baseline, 18 * 64);
    GLYPHS(0, "a:0 a:320 a:640 a:1280");
    CHECK_EQ(L.nruns, 2);
    CHECK_EQ(L.faces[L.runs[0].face].colour, 0);
    CHECK_EQ(L.faces[L.runs[1].face].colour, 1);
    CHECK_EQ(L.faces[L.runs[1].face].size, TXT_PX(20));

    /* the line's height is that of its own text */
    para("aa\naa");
    STY[1] = (txt_style){ .font = &LAT, .size = TXT_PX(20) };
    P.nstyles = 2;
    SPAN[0] = (txt_span){ 0, 0 };
    SPAN[1] = (txt_span){ 3, 1 };
    P.spans = SPAN;
    P.nspans = 2;
    make();
    CHECK_EQ(L.lines[0].height, 768);
    CHECK_EQ(L.lines[1].height, 1472);
    CHECK_EQ(L.lines[1].top, 768);

    /* half the line gap goes above the text, in whole pixels: 2 px at 200 */
    para("a");
    STY[0].size = TXT_PX(200);
    make();
    CHECK_EQ(L.lines[0].height, (180 + 50 + 2) * 64);
    CHECK_EQ(L.lines[0].baseline, (180 + 1) * 64);

    /* the line after a last break takes the style the text ended with */
    para("a\n");
    STY[0].size = TXT_PX(20);
    make();
    CHECK_EQ(L.lines[1].height, 1472);
    /* a span that starts at the end has no text to give its style to */
    para("a\n");
    STY[1] = STY[0];
    STY[1].size = TXT_PX(20);
    P.nstyles = 2;
    SPAN[0] = (txt_span){ 0, 0 };
    SPAN[1] = (txt_span){ 2, 1 };
    P.spans = SPAN;
    P.nspans = 2;
    make();
    CHECK_EQ(L.lines[1].height, 768);
}

/* A font that makes more glyphs than characters: the shaper is given more
 * room when it asks; past 4 glyphs a byte (and 64 more) the layout refuses. */
static void test_growth(void) {
    static lf_set set;
    static fb grow_b, burst_b;
    static txt_font grow, burst;
    lf_latin(&set);
    lf_build(&set, LF_LAYOUT | LF_GROW, &grow_b);
    lf_build(&set, LF_LAYOUT | LF_BURST, &burst_b);
    CHECK_EQ(txt_font_open(&grow, grow_b.b, grow_b.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&burst, burst_b.b, burst_b.n, 0), TXT_OK);
    static char many[101];
    memset(many, 'a', 100);
    para(many);
    STY[0].font = &grow;
    make();
    CHECK_EQ(L.nglyphs, 400);
    CHECK_EQ(L.nlines, 1);
    CHECK_EQ(L.width, 400 * 320);
    /* forty from one character: one run stops at its own limit; many runs
     * of one character each go past the whole text's */
    static txt_span sp[20];
    STY[0].font = &burst;
    para("aaaaaaaaaaaaaaaaaaaa");
    STY[0].font = &burst;
    STY[1] = STY[0];
    P.nstyles = 2;
    for (int i = 0; i < 20; i++) sp[i] = (txt_span){ (uint32_t)i, (uint32_t)(i & 1) };
    P.spans = sp;
    P.nspans = 20;
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &P, &t_al_count), TXT_ELIMIT);
    CHECK_EQ(t_live, 0);
}

/* The font is chosen for a whole cluster: the style's has "(" but not the
 * accent on it, the fallback has both. */
static void test_cluster_font(void) {
    para("(\xcc\x81");
    STY[0].font = &HEB;
    FALL[0] = &LAT;
    make();
    CHECK_EQ(L.nruns, 1);
    CHECK_EQ(L.runs[0].face, 1);
}

/* Pieces are shaped about TXT_ITEM_BYTES at a time, ending after a space
 * where there is one. */
static void test_long_pieces(void) {
    static char long_text[6001];
    memset(long_text, 'a', 6000);
    para(long_text);
    make();
    CHECK(L.nruns >= 3);
    for (uint32_t i = 0; i < L.nruns; i++) CHECK(L.runs[i].end - L.runs[i].start <= 2 * TXT_ITEM_BYTES);
    CHECK_EQ(L.width, 6000 * 320);
    long_text[1500] = ' ';
    para(long_text);
    make();
    CHECK_EQ(L.runs[0].end, 1501);
}

/* A glyph's offsets move where it is drawn, not the pen; y upwards. */
static void test_offsets(void) {
    para("a!a");
    STY[0].font = &LATL;
    make();
    CHECK_EQ(L.nglyphs, 3);
    CHECK_EQ(L.glyphs[1].pen, 320);
    CHECK_EQ(L.glyphs[1].x, 320 + 64);
    CHECK_EQ(L.glyphs[1].y, L.lines[0].baseline - 128);
    CHECK_EQ(L.glyphs[2].x, 320 + 160);
}

/* What fits doesn't depend on how the widths were rounded: at sizes where
 * positions are fractions, laying out again at the widest line's width
 * gives the same lines. */
static void test_rounding_slack(void) {
    static char words[600];
    static const char *const w[] = { "a ", "il ", "mm ", "(x) ", "of ", "words ", "jj, " };
    for (int round = 0; round < 400; round++) {
        size_t n = 0;
        while (n < 80 + (size_t)(t_rand64() % 400)) {
            const char *t = w[t_rand64() % 7];
            memcpy(words + n, t, strlen(t));
            n += strlen(t);
        }
        words[n] = 0;
        para(words);
        STY[0].size = 500 + (uint32_t)(t_rand64() % 900);
        P.width = TXT_PX(20 + t_rand64() % 200);
        make();
        uint32_t lines_ = L.nlines, ends[64];
        for (uint32_t i = 0; i < lines_ && i < 64; i++) ends[i] = L.lines[i].end;
        P.width = L.width;
        make();
        CHECK_EQ(L.nlines, lines_);
        for (uint32_t i = 0; i < lines_ && i < 64 && i < L.nlines; i++) CHECK_EQ(L.lines[i].end, ends[i]);
        if (check_failures) return;
    }
}

/* Each level's direction is used for the widths too: with a ")" three times
 * as wide as "(", a measured width still fits. */
static void test_mirrored_widths(void) {
    static lf_set set;
    static fb b;
    static txt_font wide;
    lf_latin(&set);
    lf_set_adv(&set, ')', 900);
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&wide, b.b, b.n, 0), TXT_OK);
    para("! a(b"); /* "(" is left to right here, between two letters */
    STY[0].font = &wide;
    P.direction = TXT_DIR_RTL;
    make();
    CHECK_EQ(L.nlines, 1);
    P.width = L.width;
    make();
    CHECK_EQ(L.nlines, 1);
}

/* The style's weight and optical size reach the font's axes; by default the
 * optical size is the size in px. The axes are wght 100..900 (default 400)
 * and opsz 14..32 (default 14). */
static void test_axes(void) {
    para("a");
    STY[0].font = &AXES;
    STY[0].size = TXT_PX(23);
    make();
    CHECK_EQ(L.faces[0].in.coord[0], 0);
    CHECK_EQ(L.faces[0].in.coord[1], 8192);
    STY[0].optical = 32;
    STY[0].weight = 900;
    make();
    CHECK_EQ(L.faces[0].in.coord[0], 16384);
    CHECK_EQ(L.faces[0].in.coord[1], 16384);
}

static void test_shaping(void) {
    para("fi->");
    STY[0].font = &LATL;
    make();
    LINES("0-4/4 1088@0"); /* two ligatures: 512 and 576 */
    CHECK_EQ(L.nglyphs, 2);
    para("fi->");
    make();
    LINES("0-4/4 960@0"); /* without them: f 320, i 128, - 192, > 320 */

    /* the ligature "->" is split at a line's edge: each line is shaped alone */
    para("a->b");
    STY[0].font = &LATL;
    P.width = 700;
    make();
    LINES("0-2/2 512@0 | 2-4/4 640@0");
    GLYPHS(0, "a:0 -:320");
    GLYPHS(1, ">:0 b:320");

    /* the kern (-, a) makes "xx-" narrower next to "aaaa" than alone: the
     * line goes back to what fits */
    para("xx-aaaa");
    STY[0].font = &LATL;
    P.width = 800;
    make();
    CHECK_EQ(L.lines[0].end, 2);
    P.width = 832;
    make();
    CHECK_EQ(L.lines[0].end, 3);
    CHECK_EQ(L.lines[0].width, 832);

    /* a feature turned off */
    static const txt_feature off[] = { { TXT_TAG('l', 'i', 'g', 'a'), 0 } };
    para("fi->");
    STY[0].font = &LATL;
    STY[0].features = off;
    STY[0].nfeatures = 1;
    make();
    CHECK_EQ(L.nglyphs, 4);

    /* each piece is shaped as its script: these ligatures are only latn's;
     * digits before the letters take their script */
    para("12fi");
    STY[0].font = &LATN;
    make();
    CHECK_EQ(L.nglyphs, 3);
    para("12->"); /* nothing Latin here */
    STY[0].font = &LATN;
    make();
    CHECK_EQ(L.nglyphs, 4);
}

/* A line is at least as high as its own style's font, also when only a
 * fallback font's glyphs are on it (here one with a tighter line: 2000 units
 * to the em, so half as high). */
static void test_line_height_own_style(void) {
    static lf_set set;
    static fb b;
    static txt_font small;
    lf_hebrew(&set);
    set.upem = 2000;
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&small, b.b, b.n, 0), TXT_OK);
    para("ab\n" ALEF "\n" ALEF "b\n" ALEF);
    P.direction = TXT_DIR_LTR;
    FALL[0] = &small;
    make();
    CHECK_EQ(L.nlines, 4);
    for (uint32_t i = 0; i < L.nlines; i++) {
        CHECK_EQ(L.lines[i].height, 768);
        CHECK_EQ(L.lines[i].baseline - L.lines[i].top, 576);
    }
}

/* ---- direction ---- */

static void test_bidi(void) {
    para("ab " ALEF BET GIMEL " cd");
    make();
    CHECK_EQ(L.nlines, 1);
    GLYPHS(0, "a:0 b:320  :640 " GIMEL ":800 " BET ":1184 " ALEF ":1568  :1952 c:2112 d:2432");
    CHECK_EQ(L.lines[0].width, 2752);
    CHECK_EQ(L.lines[0].rtl, 0);

    para(ALEF BET " cd"); /* the first strong character decides */
    make();
    CHECK_EQ(L.lines[0].rtl, 1);
    GLYPHS(0, "c:0 d:320  :640 " BET ":800 " ALEF ":1184");

    para(ALEF "(" BET ")"); /* brackets are mirrored */
    make();
    GLYPHS(0, "(:0 " BET ":192 ):576 " ALEF ":768");

    /* a trailing space hangs on the left of right-to-left text */
    para(ALEF " " BET);
    P.width = 600;
    make();
    LINES("0-3/2 384@216 | 3-5/5 384@216");
    GLYPHS(0, " :56 " ALEF ":216");

    /* a cluster has one level, its first byte's: here a vowel sign (left to
     * right by itself) on a Hebrew letter doesn't split the Hebrew */
    para(ALEF BET "\xe0\xa4\xbe" GIMEL "\xd7\x93");
    P.direction = TXT_DIR_LTR;
    make();
    GLYPHS(0, "\xd7\x93:0 " GIMEL ":384 #0:768 " BET ":1088 " ALEF ":1472");

    para("ab\n" ALEF);
    P.width = 1280;
    make();
    LINES("0-3/2 640@0 | 3-5/5 384@896"); /* each paragraph its own direction */
}

/* ---- ellipsis ---- */

static void test_ellipsis(void) {
    para("aaaaaaaa");
    P.wrap = 0;
    P.width = 1600;
    P.ellipsis = 1;
    make();
    LINES("0-8/3 1440@0!");
    GLYPHS(0, "a:0 a:320 a:640 \xe2\x80\xa6:960");
    CHECK_EQ(L.truncated, 1);
    CHECK_EQ(L.runs[L.nruns - 1].kind, TXT_RUN_ELLIPSIS);

    para("aaa bbbb"); /* no space before the ellipsis */
    P.wrap = 0;
    P.width = 1600;
    P.ellipsis = 1;
    make();
    LINES("0-8/3 1440@0!");

    para("aaa bbb"); /* what fits is left alone */
    P.wrap = 0;
    P.width = 2080;
    P.ellipsis = 1;
    make();
    LINES("0-7/7 2080@0");
    CHECK_EQ(L.truncated, 0);

    para("aaa bbb ccc");
    P.width = 1000;
    P.ellipsis = 1;
    P.max_lines = 2;
    make();
    LINES("0-4/3 960@0 | 4-11/5 800@0!");
    CHECK_EQ(L.truncated, 1);
    CHECK_EQ(L.nlines, 2);
    P.max_lines = 3;
    make();
    CHECK_EQ(L.nlines, 3);
    CHECK_EQ(L.truncated, 0);

    para("aaa bbb ccc"); /* without the ellipsis the rest is just left out */
    P.width = 1000;
    P.max_lines = 1;
    make();
    LINES("0-4/3 960@0");
    CHECK_EQ(L.truncated, 1);

    para("ab\ncd"); /* more lines follow a line that fits */
    P.ellipsis = 1;
    P.max_lines = 1;
    make();
    LINES("0-5/2 1120@0!");

    para("ab\ncd\n"); /* the empty last line is no text left out */
    P.ellipsis = 1;
    P.max_lines = 2;
    make();
    CHECK_EQ(L.nlines, 2);
    CHECK_EQ(L.truncated, 0);

    para("aaaa"); /* too narrow for anything else */
    P.wrap = 0;
    P.width = 100;
    P.ellipsis = 1;
    make();
    LINES("0-4/0 480@0!");

    para(ALEF BET GIMEL ALEF BET GIMEL); /* at the left end */
    P.wrap = 0;
    P.width = 1700;
    P.ellipsis = 1;
    make();
    CHECK_EQ(L.lines[0].content, 6);
    GLYPHS(0, "\xe2\x80\xa6:68 " GIMEL ":548 " BET ":932 " ALEF ":1316");

    /* the second font alone lacks U+2026 and '.': one missing glyph */
    para(ALEF BET GIMEL ALEF);
    STY[0].font = &HEB;
    P.nfallback = 0;
    P.wrap = 0;
    P.width = 1000;
    P.ellipsis = 1;
    make();
    CHECK_EQ(L.lines[0].ellipsis, 1);
    CHECK(L.lines[0].width <= 1000);

    /* with a fallback that has it */
    para(ALEF BET GIMEL ALEF);
    STY[0].font = &HEB;
    FALL[0] = &LAT;
    P.wrap = 0;
    P.width = 1300;
    P.ellipsis = 1;
    make();
    GLYPHS(0, "\xe2\x80\xa6:52 " BET ":532 " ALEF ":916");
}

/* The ellipsis takes the style before it, so its width depends on where the
 * cut falls: what fits is judged with the ellipsis each cut would get. */
static void test_ellipsis_styles(void) {
    static char many[72];
    memset(many, 'a', 71);
    /* a huge first letter and small ones: its own ellipsis (150 px) wouldn't
     * fit beside it, the small one (7.5 px) leaves room for 18 more */
    for (int wrap = 0; wrap < 2; wrap++) {
        para(many);
        STY[0].size = TXT_PX(200);
        STY[1] = (txt_style){ .font = &LAT, .size = TXT_PX(10) };
        SPAN[0] = (txt_span){ 0, 0 };
        SPAN[1] = (txt_span){ 1, 1 };
        P.nstyles = 2;
        P.spans = SPAN;
        P.nspans = 2;
        P.width = TXT_PX(200);
        P.wrap = (uint8_t)wrap;
        P.ellipsis = 1;
        P.max_lines = 1;
        make();
        LINES("0-71/19 12640@0!");
    }

    /* a heading word, then small text: the small ellipsis (8.25 px) takes
     * the place of the heading's (36 px), and 14 letters fit, not 9 */
    static char title[80] = "Title ";
    memset(title + 6, 'a', 70);
    para(title);
    STY[0].size = TXT_PX(48);
    STY[1] = (txt_style){ .font = &LAT, .size = TXT_PX(11) };
    SPAN[0] = (txt_span){ 0, 0 };
    SPAN[1] = (txt_span){ 6, 1 };
    P.nstyles = 2;
    P.spans = SPAN;
    P.nspans = 2;
    P.width = TXT_PX(200);
    P.wrap = 0;
    P.ellipsis = 1;
    make();
    LINES("0-76/20 12522@0!");

    /* a big letter among small ones: right after it its ellipsis doesn't
     * fit, a few small letters further on the small one does */
    para("aaaaaaaaaaaaaa");
    STY[0].size = TXT_PX(100);
    STY[1] = (txt_style){ .font = &LAT, .size = TXT_PX(10) };
    SPAN[0] = (txt_span){ 0, 1 };
    SPAN[1] = (txt_span){ 3, 0 };
    SPAN[2] = (txt_span){ 4, 1 };
    P.nstyles = 2;
    P.spans = SPAN;
    P.nspans = 3;
    P.width = TXT_PX(100);
    P.wrap = 0;
    P.ellipsis = 1;
    make();
    LINES("0-14/9 6240@0!");
}

/* Stepping back before an ellipsis takes off width each time, so clusters
 * without any can't use up the steps. */
static void test_ellipsis_zero_width(void) {
    static char text[128] = "aaa";
    for (int i = 0; i < 12; i++) strcat(text, "\xe2\x80\x8b");
    strcat(text, "aaaaaaaaaa");
    para(text);
    P.wrap = 0;
    P.width = 3 * 320 + 480 - 10; /* "aaa" and the ellipsis, less a hair */
    P.ellipsis = 1;
    make();
    CHECK(L.lines[0].width <= P.width);
    CHECK_EQ(L.lines[0].content, 2);
}

/* A cut line is charged for what it shapes, not for the whole line it cuts:
 * ten long lines, each cut back a few narrow letters, all end up fitting. */
static void test_ellipsis_budget(void) {
    static lf_set set;
    static fb b;
    static txt_font thin;
    lf_latin(&set);
    lf_set_adv(&set, 'i', 20); /* 12.8/64 px at 10 px: five within 1 px */
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&thin, b.b, b.n, 0), TXT_OK);
    static char text[10 * 2001 + 1];
    for (int i = 0; i < 10 * 2001; i++) text[i] = i % 2001 == 2000 ? '\n' : 'i';
    para(text);
    STY[0].font = &thin;
    P.wrap = 0;
    P.width = 2000;
    P.ellipsis = 1;
    make();
    CHECK_EQ(L.nlines, 11);
    for (uint32_t i = 0; i < L.nlines; i++) CHECK(L.lines[i].width <= P.width);
}

/* A font with "." and no U+2026 ends with three full stops. */
static void test_three_dots(void) {
    static lf_set set;
    static fb b;
    static txt_font f;
    lf_latin(&set);
    for (int i = 0; i < set.n; i++)
        if (set.c[i].cp == 0x2026) set.c[i].cp = 0x2027;
    lf_build(&set, 0, &b);
    CHECK_EQ(txt_font_open(&f, b.b, b.n, 0), TXT_OK);
    para("aaaaaaaa");
    STY[0].font = &f;
    P.wrap = 0;
    P.width = 1600;
    P.ellipsis = 1;
    make();
    LINES("0-8/3 1440@0!");
    CHECK_EQ(L.nglyphs, 6);
    for (uint32_t i = 3; i < 6; i++) {
        CHECK_EQ(L.glyphs[i].glyph, (uint32_t)lf_glyph(&set, '.'));
        CHECK_EQ(L.glyphs[i].x, 960 + 160 * (int)(i - 3));
    }
}

/* Positions saturate; queries stay inside the range. */
static void test_saturation(void) {
    static char many[30001];
    memset(many, 'm', 30000);
    para(many);
    STY[0].size = TXT_MAX_SIZE;
    make();
    CHECK_EQ(L.nlines, 1);
    CHECK_EQ(L.width, TXT_COORD_MAX);
    CHECK_EQ(L.glyphs[29999].pen, TXT_COORD_MAX);
    txt_box b[4];
    size_t n = txt_layout_select(&L, 0, 30000, b, 4);
    CHECK_EQ(n, 1);
    CHECK_EQ(b[0].x, 0);
    CHECK_EQ(b[0].w, TXT_COORD_MAX);
    txt_position p = txt_layout_hit(&L, INT32_MAX, 0);
    CHECK(p.offset <= 30000);
    txt_caret c;
    CHECK_EQ(txt_layout_caret(&L, (txt_position){ 30000, 0 }, &c), TXT_OK);
    CHECK_EQ(c.x, TXT_COORD_MAX);
}

/* ---- hit testing, the caret, selection ---- */

static const char *hit(int32_t x, int32_t y) {
    static char s[4][32];
    static int k;
    char *o = s[k = (k + 1) % 4];
    txt_position p = txt_layout_hit(&L, x, y);
    snprintf(o, 32, "%u%s", p.offset, p.upstream ? "^" : "");
    return o;
}

static const char *caret(uint32_t offset, int upstream) {
    static char s[4][64];
    static int k;
    char *o = s[k = (k + 1) % 4];
    txt_caret c;
    int e = txt_layout_caret(&L, (txt_position){ offset, (uint8_t)upstream }, &c);
    if (e) snprintf(o, 64, "error %d", e);
    else snprintf(o, 64, "%d@%u", c.x, c.line);
    return o;
}

static const char *select_str(uint32_t from, uint32_t to) {
    static char s[4][256];
    static int k;
    char *o = s[k = (k + 1) % 4];
    txt_box b[16];
    size_t n = txt_layout_select(&L, from, to, b, 16), at = 0;
    o[0] = 0;
    for (size_t i = 0; i < n && i < 16; i++)
        at += (size_t)snprintf(o + at, 256 - at, "%s%d,%d %dx%d", i ? " | " : "", b[i].x, b[i].y, b[i].w, b[i].h);
    CHECK_EQ(txt_layout_select(&L, from, to, NULL, 0), n);
    return o;
}

static void test_hit(void) {
    para("ab");
    make();
    CHECK_STR(hit(-100, 0), "0");
    CHECK_STR(hit(0, 0), "0");
    CHECK_STR(hit(159, 100), "0");
    CHECK_STR(hit(160, 100), "1^");
    CHECK_STR(hit(319, 100), "1^");
    CHECK_STR(hit(320, 100), "1");
    CHECK_STR(hit(639, 100), "2^");
    CHECK_STR(hit(5000, 5000), "2^");
    CHECK_STR(hit(0, -5000), "0");
    CHECK_STR(caret(0, 0), "0@0");
    CHECK_STR(caret(1, 0), "320@0");
    CHECK_STR(caret(1, 1), "320@0");
    CHECK_STR(caret(2, 0), "640@0");
    CHECK_STR(caret(2, 1), "640@0");
    CHECK_STR(caret(99, 0), "640@0");
    CHECK_STR(caret(0, 1), "0@0");

    para("aaa bbb"); /* at a wrap the two sides are on two lines */
    P.width = 1300;
    make();
    CHECK_STR(caret(4, 0), "0@1");
    CHECK_STR(caret(4, 1), "1120@0");
    CHECK_STR(hit(5000, 0), "4^");
    CHECK_STR(hit(-1, 800), "4");

    para("ab\ncd");
    make();
    CHECK_STR(hit(5000, 0), "2^"); /* before the break, not after */
    CHECK_STR(caret(2, 0), "640@0");
    CHECK_STR(caret(3, 0), "0@1");
    CHECK_STR(caret(3, 1), "0@1");

    para("a\n"); /* in an empty line the caret is where the line starts */
    P.width = 1000;
    P.align = TXT_ALIGN_CENTRE;
    make();
    CHECK_STR(caret(2, 0), "500@1");

    para("a\n");
    make();
    CHECK_STR(caret(2, 0), "0@1");
    CHECK_STR(caret(2, 1), "0@1");
    CHECK_STR(hit(5000, 800), "2");

    para("");
    make();
    CHECK_STR(hit(100, 100), "0");
    CHECK_STR(caret(0, 0), "0@0");

    para("a\xcc\x81" "b"); /* never inside a cluster */
    make();
    CHECK_STR(caret(1, 0), "0@0");
    CHECK_STR(caret(1, 1), "0@0"); /* moved to the cluster's start first */
    CHECK_STR(caret(2, 1), "0@0");
    CHECK_STR(hit(300, 0), "3^");
    CHECK_STR(select_str(1, 3), "0,0 320x768"); /* out to whole clusters */
    CHECK_STR(select_str(2, 4), "0,0 640x768");

    para("fi"); /* a ligature's room is shared */
    STY[0].font = &LATL;
    make();
    CHECK_EQ(L.nglyphs, 1);
    CHECK_STR(caret(1, 0), "256@0");
    CHECK_STR(hit(200, 0), "1^");
    CHECK_STR(hit(300, 0), "1");
    CHECK_STR(select_str(1, 2), "256,0 256x768");

    para("ab " ALEF BET GIMEL " cd");
    make();
    CHECK_STR(caret(3, 0), "1952@0"); /* before alef: its right edge */
    CHECK_STR(caret(3, 1), "800@0");  /* after the space */
    CHECK_STR(caret(9, 0), "1952@0");
    CHECK_STR(caret(9, 1), "800@0");  /* after gimel: its left edge */
    CHECK_STR(caret(5, 0), "1568@0");
    CHECK_STR(hit(1900, 0), "3");
    CHECK_STR(hit(1600, 0), "5^");
    CHECK_STR(hit(850, 0), "9^");
    CHECK_STR(select_str(1, 5), "320,0 480x1472 | 1568,0 384x1472");
    CHECK_STR(select_str(5, 1), "320,0 480x1472 | 1568,0 384x1472");
    CHECK_STR(select_str(0, 12), "0,0 2752x1472");
    CHECK_STR(select_str(3, 3), "");
    CHECK_STR(select_str(3, 9), "800,0 1152x1472");

    para("ab\ncd"); /* over lines; the break adds nothing */
    make();
    CHECK_STR(select_str(1, 4), "320,0 320x768 | 0,768 320x768");

    para("aaaaaaaa"); /* what an ellipsis hides is at the ellipsis */
    P.wrap = 0;
    P.width = 1600;
    P.ellipsis = 1;
    make();
    CHECK_STR(caret(3, 0), "960@0");
    CHECK_STR(caret(6, 0), "960@0");
    CHECK_STR(caret(8, 0), "960@0");
    CHECK_STR(hit(1000, 0), "3");
    CHECK_STR(hit(5000, 0), "3");
    CHECK_STR(select_str(5, 6), "960,0 480x768");

    para("aaa bbb"); /* text past max_lines */
    P.width = 1000;
    P.max_lines = 1;
    make();
    CHECK_STR(caret(6, 0), "1120@0");
}

/* The layout keeps nothing of the text: queries work once it is gone. */
static void test_text_not_kept(void) {
    static const char text[] = "ab\xc2\xad" "c \xd7\x90\xd7\x91\ndef ghi";
    char *copy = malloc(sizeof text - 1);
    memcpy(copy, text, sizeof text - 1);
    para(text);
    P.width = 2000;
    make();
    static int32_t xs[32];
    txt_caret c;
    for (uint32_t at = 0; at < sizeof text; at++) {
        CHECK_EQ(txt_layout_caret(&L, (txt_position){ at, 1 }, &c), TXT_OK);
        xs[at] = c.x;
    }
    txt_box want[8], got[8];
    size_t n = txt_layout_select(&L, 1, 12, want, 8);
    txt_layout_free(&L);
    P.text = copy;
    CHECK_EQ(txt_layout_make(&L, &P, &t_al), TXT_OK);
    free(copy); /* ASan stops any read of it */
    for (uint32_t at = 0; at < sizeof text; at++) {
        CHECK_EQ(txt_layout_caret(&L, (txt_position){ at, 1 }, &c), TXT_OK);
        CHECK_EQ(c.x, xs[at]);
    }
    CHECK_EQ(txt_layout_select(&L, 1, 12, got, 8), n);
    CHECK(!memcmp(got, want, n * sizeof *got));
    CHECK(txt_layout_hit(&L, 100, 100).offset <= sizeof text - 1);
}

/* ---- arguments, limits, memory ---- */

static int try_make(void) {
    txt_layout l;
    int e = txt_layout_make(&l, &P, &t_al_count);
    if (!e) txt_layout_free(&l);
    else CHECK(!l.lines && !l.glyphs && !l.runs && !l.nlines);
    return e;
}

static void test_arguments(void) {
    para("ab");
    txt_layout_free(&L);
    CHECK_EQ(txt_layout_make(NULL, &P, &t_al), TXT_EINVAL);
    CHECK_EQ(txt_layout_make(&L, NULL, &t_al), TXT_EINVAL);
    txt_layout_free(&L);
    CHECK_EQ(txt_layout_make(&L, &P, NULL), TXT_EINVAL);
    para("ab"); P.text = NULL; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.nstyles = 0; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.nstyles = TXT_MAX_STYLES + 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.styles = NULL; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); STY[0].font = NULL; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); STY[0].size = 0; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); STY[0].size = TXT_MAX_SIZE + 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); STY[0].size = TXT_MAX_SIZE; CHECK_EQ(try_make(), TXT_OK);
    para("ab"); STY[0].nfeatures = 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.nfallback = TXT_MAX_FALLBACK + 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); FALL[0] = NULL; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.width = -1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.width = TXT_MAX_WIDTH + 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.width = TXT_MAX_WIDTH; CHECK_EQ(try_make(), TXT_OK);
    para("ab"); P.tab = -1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.align = (txt_align)3; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.direction = (enum txt_dir)3; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.nspans = 1; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.spans = SPAN; P.nspans = 1; SPAN[0] = (txt_span){ 1, 0 }; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.spans = SPAN; P.nspans = 1; SPAN[0] = (txt_span){ 0, 1 }; CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.spans = SPAN; P.nspans = 2; SPAN[0] = (txt_span){ 0, 0 }; SPAN[1] = (txt_span){ 0, 0 };
    CHECK_EQ(try_make(), TXT_EINVAL);
    para("ab"); P.len = TXT_MAX_TEXT + 1; CHECK_EQ(try_make(), TXT_ELIMIT);
    CHECK_EQ(t_live, 0);
    para("ab");
    make();
    txt_caret c;
    CHECK_EQ(txt_layout_caret(&L, (txt_position){ 0, 0 }, NULL), TXT_EINVAL);
    CHECK_EQ(txt_layout_caret(NULL, (txt_position){ 0, 0 }, &c), TXT_EINVAL);
    CHECK_EQ(txt_layout_hit(NULL, 0, 0).offset, 0);
    CHECK_EQ(txt_layout_select(NULL, 0, 1, NULL, 0), 0);
    txt_layout_free(NULL);
}

static void test_no_memory(void) {
    para("aaa " ALEF BET " bbb\tccc\nddd\xe2\x80\xa9" ALEF " fi-> eee fff");
    STY[0].font = &LATL;
    P.width = 1500;
    P.ellipsis = 1;
    P.max_lines = 6;
    int n;
    for (n = 0; n < 1000; n++) {
        t_budget = n;
        txt_layout l;
        int e = txt_layout_make(&l, &P, &t_al_budget);
        if (!e) {
            txt_layout_free(&l);
            break;
        }
        CHECK_EQ(e, TXT_ENOMEM);
        CHECK(!l.lines && !l.glyphs);
    }
    CHECK(n > 5 && n < 1000);
    for (int k = 0; k < n; k++) { /* and no block is left behind */
        t_budget = k;
        t_live = 0;
        gfx_allocator a = { t_alloc_budget, t_free_count, NULL };
        txt_layout l;
        int e = txt_layout_make(&l, &P, &a);
        CHECK_EQ(e, TXT_ENOMEM);
        CHECK_EQ(t_live, -k);
    }
}

int main(void) {
    fonts();
    test_one_line();
    test_wrap();
    test_hard_breaks();
    test_long_words();
    test_no_break_spaces();
    test_alignment();
    test_tabs();
    test_tab_minimum();
    test_tab_without_minimum();
    test_fallback();
    test_styles();
    test_line_height_own_style();
    test_axes();
    test_growth();
    test_cluster_font();
    test_long_pieces();
    test_mirrored_widths();
    test_offsets();
    test_rounding_slack();
    test_shaping();
    test_bidi();
    test_ellipsis();
    test_ellipsis_styles();
    test_three_dots();
    test_ellipsis_zero_width();
    test_ellipsis_budget();
    test_saturation();
    test_hit();
    test_text_not_kept();
    test_arguments();
    test_no_memory();
    txt_layout_free(&L);
    CHECK_DONE("test_text_layout");
}
