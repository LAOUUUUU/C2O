/* c2o-text layout (T6): the work and memory bounds, on paragraphs made to be
 * as expensive as they can be. Our own code.
 *
 * Bounds checked (docs/modules/text.md): the shaper is given at most 5 bytes
 * a byte of text and 4 KiB more, and uses no more steps than one layout's
 * budget, also with a variable font made dear; memory at its peak is at most
 * 512 bytes a byte of text and 8 MiB more; a query does not get slower as
 * the square of the text. The times printed are with sanitizers on.
 *
 *   test_text_bounds [BYTES] */
#include <time.h>
#include "gfx_test.h"
#include "layout.h"
#include "layout_fonts.h"

static size_t now_bytes, peak_bytes;

static void *p_alloc(size_t n, void *u) {
    (void)u;
    uint64_t *p = malloc(n + 16);
    if (!p) return NULL;
    p[0] = n;
    now_bytes += n;
    if (now_bytes > peak_bytes) peak_bytes = now_bytes;
    return p + 2;
}
static void p_free(void *q, void *u) {
    (void)u;
    if (!q) return;
    uint64_t *p = (uint64_t *)q - 2;
    now_bytes -= p[0];
    free(p);
}
static const gfx_allocator AL = { p_alloc, p_free, NULL };

static lf_set SET[2];
static fb BYTES[2];
static txt_font FONT[2];
static const txt_font *FALL[1] = { &FONT[1] };
static txt_style STY[2];
static txt_span *SPANS;

static double ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* `unit` again and again after `head`, len bytes in all. */
static char *repeat(size_t len, const char *head, const char *unit) {
    char *s = malloc(len + 1);
    size_t h = strlen(head), u = strlen(unit), at = h;
    memcpy(s, head, h);
    for (; at + u <= len; at += u) memcpy(s + at, unit, u);
    for (; at < len; at++) s[at] = ' ';
    return s;
}

static const txt_font *MAIN = &FONT[0];
static uint16_t WEIGHT;
static uint64_t last_steps;

static void run(const char *name, char *text, size_t len, int32_t width, int wrap, int ellipsis, int spans) {
    txt_paragraph p;
    memset(&p, 0, sizeof p);
    STY[0].font = STY[1].font = MAIN;
    STY[0].weight = STY[1].weight = WEIGHT;
    p.text = text;
    p.len = len;
    p.styles = STY;
    p.nstyles = 2;
    p.fallback = FALL;
    p.nfallback = 1;
    p.direction = TXT_DIR_AUTO;
    p.width = width;
    p.wrap = (uint8_t)wrap;
    p.ellipsis = (uint8_t)ellipsis;
    if (spans) { /* a new style at every byte */
        p.spans = SPANS;
        p.nspans = (uint32_t)(len < TXT_MAX_SPANS ? len : TXT_MAX_SPANS);
    }
    now_bytes = peak_bytes = 0;
    txt_layout l;
    double t0 = ms();
    CHECK_EQ(txt_layout_make(&l, &p, &AL), TXT_OK);
    double t1 = ms();
    size_t peak = peak_bytes;
    int32_t bottom = l.height;
    for (int i = 0; i < 100; i++) {
        txt_position q = txt_layout_hit(&l, (int32_t)(t_rand64() % 100000),
                                        (int32_t)(t_rand64() % ((uint64_t)bottom + 1)));
        txt_caret c;
        CHECK_EQ(txt_layout_caret(&l, q, &c), TXT_OK);
    }
    size_t boxes = txt_layout_select(&l, 0, (uint32_t)len, NULL, 0);
    double t2 = ms();
    CHECK(l.shaped <= 5 * (uint64_t)len + 4096);
    CHECK(l.steps <= TXT_LAYOUT_STEPS_BASE + TXT_LAYOUT_STEPS_PER_BYTE * (uint64_t)len);
    last_steps = l.steps;
    CHECK(peak <= 512 * len + (8u << 20));
    printf("  %-22s %7u lines %7u glyphs  shaped %4.2f/byte  peak %5.1f MB (%3.0f/byte)  %5.0f ms, queries %4.0f ms\n",
           name, l.nlines, l.nglyphs, (double)l.shaped / (double)len, (double)peak / 1e6, (double)peak / (double)len,
           t1 - t0, t2 - t1);
    (void)boxes;
    txt_layout_free(&l);
    CHECK_EQ(now_bytes, 0);
    free(text);
}

/* Where layout.c keeps a glyph's box, among its 4096 places. */
static uint32_t box_slot(uint32_t face, uint32_t glyph) { return (((face << 16 | glyph) + 1) * 2654435761u) >> 20; }

/* A glyph that takes long to read and draws nothing, or can't be drawn at
 * all, whose box has the same place as another's, so that taking turns they
 * are both read every time: the reading comes out of the ink bounds' budget.
 * The other glyph is found in one of 32 styles of the same font. */
static void heavy_outlines(const char *name, char heavy, size_t len) {
    static fb b;
    static txt_font f;
    static txt_style styles[TXT_MAX_STYLES];
    static lf_set set;
    set = SET[0];
    int at = lf_glyph(&set, (uint32_t)heavy) - 1, second = lf_glyph(&set, 'a') - 1;
    lf_char swap = set.c[at]; /* the heavy one is glyph 2, for which there is another */
    set.c[at] = set.c[second];
    set.c[second] = swap;
    lf_build(&set, LF_HEAVY, &b);
    CHECK_EQ(txt_font_open(&f, b.b, b.n, 0), TXT_OK);
    uint32_t face = 0, glyph = (uint32_t)lf_glyph(&set, (uint32_t)heavy);
    char other = 0;
    for (uint32_t s = 1; s < TXT_MAX_STYLES && !other; s++)
        for (char c = 'c'; c <= 'z' && !other; c++)
            if (box_slot(s, (uint32_t)lf_glyph(&set, (uint32_t)c)) == box_slot(0, glyph)) face = s, other = c;
    CHECK(other != 0);
    for (uint32_t s = 0; s < TXT_MAX_STYLES; s++) styles[s] = (txt_style){ .font = &f, .size = TXT_PX(16) };
    char *text = malloc(len);
    txt_span *spans = malloc(len * sizeof *spans);
    for (size_t i = 0; i < len; i++) {
        text[i] = i & 1 ? other : heavy;
        spans[i] = (txt_span){ (uint32_t)i, i & 1 ? face : 0 };
    }
    txt_paragraph p = { .text = text, .len = len, .styles = styles, .nstyles = TXT_MAX_STYLES, .spans = spans,
                        .nspans = (uint32_t)len, .width = TXT_PX(400), .wrap = 1 };
    txt_layout l;
    double t0 = ms();
    CHECK_EQ(txt_layout_make(&l, &p, &AL), TXT_OK);
    double t1 = ms();
    uint64_t budget = TXT_INK_WORK_BASE + (uint64_t)TXT_INK_WORK_PER_BYTE * len;
    CHECK(l.decoded > TXT_INK_WORK_BASE);                /* they were read again and again ... */
    CHECK(l.decoded <= budget + 2 * TXT_MAX_POINTS);     /* ... up to the budget and one glyph more */
    printf("  %-22s %7zu bytes: outline work %llu of %llu  %5.0f ms\n", name, len, (unsigned long long)l.decoded,
           (unsigned long long)budget, t1 - t0);
    txt_layout_free(&l);
    free(spans);
    free(text);
}

/* The time of some queries of a layout of `unit` repeated to len bytes, the
 * least of three goes. */
static double query_ms(const char *unit, size_t len, int32_t width) {
    char *text = repeat(len, "", unit);
    txt_paragraph p = { .text = text, .len = len, .styles = STY, .nstyles = 1, .fallback = FALL, .nfallback = 1,
                        .direction = TXT_DIR_AUTO, .width = width, .wrap = 1 };
    STY[0].font = &FONT[0];
    STY[0].weight = 0;
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &p, &AL), TXT_OK);
    double best = 1e30;
    for (int go = 0; go < 3; go++) {
        double t0 = ms();
        for (int i = 0; i < 12; i++) {
            txt_position q = txt_layout_hit(&l, (int32_t)(t_rand64() % ((uint64_t)l.width + 1)),
                                            (int32_t)(t_rand64() % ((uint64_t)l.height + 1)));
            txt_caret c;
            CHECK_EQ(txt_layout_caret(&l, q, &c), TXT_OK);
            txt_layout_select(&l, 0, (uint32_t)len, NULL, 0);
        }
        double t = ms() - t0;
        if (t < best) best = t;
    }
    txt_layout_free(&l);
    free(text);
    return best;
}

/* Four times the text may cost a query about four times as much, never
 * sixteen: queries don't grow with the square. */
static void queries_scale(const char *name, const char *unit, size_t len, int32_t width) {
    double small = query_ms(unit, len / 4, width), big = query_ms(unit, len, width);
    printf("  queries, %-22s %7.2f ms at %zu bytes, %7.2f ms at %zu\n", name, small, len / 4, big, len);
    CHECK(big < 9 * small + 5);
}

int main(int argc, char **argv) {
    size_t n = argc > 1 ? (size_t)atol(argv[1]) : 1u << 17;
    lf_latin(&SET[0]);
    lf_hebrew(&SET[1]);
    lf_build(&SET[0], LF_LAYOUT, &BYTES[0]);
    lf_build(&SET[1], 0, &BYTES[1]);
    for (int i = 0; i < 2; i++) CHECK_EQ(txt_font_open(&FONT[i], BYTES[i].b, BYTES[i].n, 0), TXT_OK);
    STY[0] = (txt_style){ .font = &FONT[0], .size = TXT_PX(10) };
    STY[1] = (txt_style){ .font = &FONT[0], .size = TXT_PX(20) };
    SPANS = malloc(TXT_MAX_SPANS * sizeof *SPANS);
    for (uint32_t i = 0; i < TXT_MAX_SPANS; i++) SPANS[i] = (txt_span){ i, i & 1 };

    printf("test_text_bounds: %zu bytes each\n", n);
    run("one long word", repeat(n, "", "a"), n, TXT_PX(100), 1, 0, 0);
    run("width 0", repeat(n, "", "a"), n, 0, 1, 0, 0);
    run("width 0, words", repeat(n, "", "ab "), n, 0, 1, 0, 0);
    run("no width", repeat(n, "", "word "), n, TXT_NO_WIDTH, 1, 0, 0);
    run("new lines", repeat(n, "", "\n"), n, TXT_PX(100), 1, 0, 0);
    run("tabs", repeat(n, "", "\t"), n, TXT_PX(100), 1, 0, 0);
    run("spaces", repeat(n, "", " "), n, TXT_PX(100), 1, 0, 0);
    run("one cluster of marks", repeat(n, "a", "\xcc\x81"), n, TXT_PX(100), 1, 0, 0);
    run("marks, width 0", repeat(n, "a", "\xcc\x81"), n, 0, 1, 1, 0);
    run("zero width, one word", repeat(n, "a a a ", "\xe2\x81\xa0"), n, TXT_PX(3), 1, 0, 0);
    run("zero width spaces", repeat(n, "", "\xe2\x80\x8b"), n, TXT_PX(3), 1, 0, 0);
    run("kern at every break", repeat(n, "", "-a"), n, TXT_PX(4), 1, 0, 0);
    run("ligatures to break", repeat(n, "", "->"), n, TXT_PX(5), 1, 0, 0);
    run("cut, no wrap", repeat(n, "", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"), n, TXT_PX(30), 0, 1, 0);
    run("cut, one long line", repeat(n, "", "a"), n, TXT_PX(30), 0, 1, 0);
    run("both directions", repeat(n, "", "ab \xd7\x90\xd7\x91 12 "), n, TXT_PX(200), 1, 0, 0);
    run("direction controls", repeat(n, "", "\xe2\x81\xa7\xd7\x90\xe2\x81\xa6" "a("), n, TXT_PX(200), 1, 0, 0);
    run("one line, both ways", repeat(n, "", "a\xd7\x90"), n, TXT_NO_WIDTH, 1, 0, 0);
    run("paragraphs", repeat(n, "", "\xd7\x90\xe2\x80\xa9"), n, TXT_PX(100), 1, 0, 0);
    run("a style a byte", repeat(n, "", "ab "), n, TXT_PX(100), 1, 0, 1);
    run("bad UTF-8", repeat(n, "", "\xff\xc0\x80"), n, TXT_PX(100), 1, 0, 0);
    /* every line is far wider alone than in the text: without its budget
     * the retries would shape the rest of the text again for each line */
    static fb chain_b;
    static txt_font chain;
    lf_build(&SET[0], LF_LAYOUT | LF_CHAIN, &chain_b);
    CHECK_EQ(txt_font_open(&chain, chain_b.b, chain_b.n, 0), TXT_OK);
    MAIN = &chain;
    char *hostile = repeat(n, "", "a");
    for (size_t i = 2 * TXT_ITEM_BYTES - 1; i < n; i += 2 * TXT_ITEM_BYTES)
        hostile[i] = 'z'; /* at the end of every piece */
    run("retries, budget", hostile, n, TXT_PX(100), 1, 0, 0);
    char *cut = repeat(n, "", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaz\n");
    run("retries, ellipses", cut, n, TXT_PX(12), 0, 1, 0);
    /* a variable font whose every advance is very dear (16 x 16384 steps):
     * one budget for the whole layout, and each advance found once */
    static fb slow_b;
    static txt_font slow;
    lf_build(&SET[0], LF_SLOW, &slow_b);
    CHECK_EQ(txt_font_open(&slow, slow_b.b, slow_b.n, 0), TXT_OK);
    MAIN = &slow;
    WEIGHT = 900;
    size_t m = n / 8;
    run("dear advances, width 0", repeat(m, "", "a"), m, 0, 1, 0, 0);
    CHECK(last_steps < 1u << 21); /* one glyph: looked up once */
    run("dear, a style a byte", repeat(m, "", "a"), m, TXT_PX(100), 1, 0, 1);
    CHECK(last_steps < 1u << 21);
    run("dear, a tab a letter", repeat(m, "", "a\t"), m, TXT_PX(100), 1, 0, 0);
    run("dear, every letter", repeat(m, "", "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"), m, 0, 1, 0, 0);
    MAIN = &FONT[0];
    WEIGHT = 0;
    heavy_outlines("glyph draws nothing", 'a', 4096);
    heavy_outlines("glyph fails late", 'b', 4096);
    queries_scale("one line", "word ", n, TXT_NO_WIDTH);
    queries_scale("one line, both ways", "a\xd7\x90", n, TXT_NO_WIDTH);
    queries_scale("one cluster", "\xcc\x81", n, TXT_NO_WIDTH);
    queries_scale("tabs", "a\t", n, TXT_NO_WIDTH);
    queries_scale("many lines", "word ", n, TXT_PX(100));
    free(SPANS);
    CHECK_DONE("test_text_bounds");
}
