/* c2o-text's layout, queries and drawing (T6) on random and hostile input,
 * under ASan and UBSan. Our own code.
 *
 * Random bytes and random mixes of the characters that matter (spaces, tabs,
 * breaks, both directions, bidi controls, marks, bad UTF-8), random styles,
 * spans, widths, limits and fallbacks, fonts with layout tables and axes,
 * fonts with random bytes changed, a cache of random size, clips, and now and
 * then an allocator that refuses. After each layout: what must hold for any
 * input.
 *
 *   test_text_fuzz [ROUNDS [SEED]] */
#include "gfx_test.h"
#include "layout.h"
#include "layout_fonts.h"
#include "ucd.h"

static lf_set SET[2];
static fb BASE[2];
static uint8_t *MUT[3];
static size_t MUT_N[3];
static txt_font GOOD[2], BAD[3];
static int bad_ok[3];

static void fonts(void) {
    lf_latin(&SET[0]);
    lf_hebrew(&SET[1]);
    lf_build(&SET[0], LF_LAYOUT | LF_AXES, &BASE[0]);
    lf_build(&SET[1], 0, &BASE[1]);
    for (int i = 0; i < 2; i++) CHECK_EQ(txt_font_open(&GOOD[i], BASE[i].b, BASE[i].n, 0), TXT_OK);
}

/* Fresh damaged copies: a few bytes, or a run of them, of a good font. */
static void mutate(void) {
    for (int i = 0; i < 3; i++) {
        const fb *from = &BASE[i == 2];
        free(MUT[i]);
        MUT_N[i] = from->n;
        MUT[i] = malloc(from->n);
        memcpy(MUT[i], from->b, from->n);
        int n = 1 + (int)(t_rand64() % (i ? 24 : 4));
        for (int k = 0; k < n; k++) {
            size_t at = t_rand64() % MUT_N[i];
            MUT[i][at] = t_rand64() % 3 ? (uint8_t)t_rand64() : t_rand64() % 2 ? 0 : 0xff;
        }
        bad_ok[i] = !txt_font_open(&BAD[i], MUT[i], MUT_N[i], 0);
    }
}

static const txt_font *any_font(int hostile) {
    if (hostile && t_rand64() % 2) {
        int i = (int)(t_rand64() % 3);
        if (bad_ok[i]) return &BAD[i];
    }
    return &GOOD[t_rand64() % 3 == 0];
}

static const char *const TOKENS[] = {
    "a", "e", "f", "i", "-", ">", "xx", " ", " ", " ", "  ", "\t", "\n", "\r", "\r\n", "\x0b", "\x0c",
    "\xc2\x85", "\x1c", "\xe2\x80\xa8", "\xe2\x80\xa9", "(", ")", "[", "]", ".", ",", "0", "9",
    "\xd7\x90", "\xd7\x91", "\xd7\x92", "\xd8\xa7", "\xd9\xa1", "\xcc\x81", "\xcc\x81\xcc\x81\xcc\x81",
    "\xc2\xad", "\xc2\xa0", "\xe2\x80\x8b", "\xe2\x80\x8d", "\xe2\x80\x8e", "\xe2\x80\x8f", "\xe2\x80\xaa",
    "\xe2\x80\xab", "\xe2\x80\xac", "\xe2\x80\xad", "\xe2\x80\xae", "\xe2\x81\xa6", "\xe2\x81\xa7",
    "\xe2\x81\xa8", "\xe2\x81\xa9", "\xe4\xb8\x80", "\xf0\x9f\x87\xa6", "\xf0\x9f\x91\xa8", "\xd0\xb1",
    "\xff", "\xc0", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x80", "\xe0\xa4\xa8\xe0\xa5\x8d",
};

static size_t random_text(char *out, size_t most) {
    size_t len = 0, want = t_rand64() % (t_rand64() % 8 ? 40 : most);
    int bytes = t_rand64() % 10 == 0;
    while (len < want) {
        if (bytes) {
            out[len++] = (char)t_rand64();
            continue;
        }
        const char *t = TOKENS[t_rand64() % (sizeof TOKENS / sizeof *TOKENS)];
        size_t n = strlen(t), times = t_rand64() % 30 ? 1 : 1 + t_rand64() % 600;
        for (; times && len + n <= most; times--, len += n) memcpy(out + len, t, n);
        if (len + n > most) break;
    }
    return len;
}

static int boundary(const uint8_t *g, size_t at) { return g[at / 8] >> (at % 8) & 1; }

static void check_layout(const txt_layout *l, const txt_paragraph *p) {
    CHECK(l->nlines >= 1);
    if (p->max_lines) CHECK(l->nlines <= p->max_lines);
    CHECK_EQ(l->lines[0].start, 0);
    int64_t top = 0;
    for (uint32_t i = 0; i < l->nlines; i++) {
        const txt_line *n = &l->lines[i];
        CHECK(n->start <= n->content && n->content <= n->end && n->end <= l->len);
        if (i) CHECK_EQ(n->start, l->lines[i - 1].end);
        CHECK(n->height >= 0 && n->width >= 0);
        CHECK_EQ(n->top, top > TXT_COORD_MAX ? TXT_COORD_MAX : top);
        top += n->height;
        CHECK(n->first_run + n->nruns <= l->nruns);
        for (uint32_t k = n->first_run; k < n->first_run + n->nruns; k++) {
            const txt_run *r = &l->runs[k];
            CHECK(r->start >= n->start && r->end <= n->end && r->start <= r->end);
            CHECK(r->face < l->nfaces);
            CHECK(r->first_glyph + r->nglyphs <= l->nglyphs);
            for (uint32_t g = r->first_glyph; g < r->first_glyph + r->nglyphs; g++) {
                uint32_t c = l->glyphs[g].cluster;
                if (r->kind == TXT_RUN_ELLIPSIS) CHECK_EQ(c, r->start);
                else CHECK(c >= r->start && c < r->end && boundary(l->graphemes, c));
            }
        }
    }
    if (!l->truncated) CHECK_EQ(l->lines[l->nlines - 1].end, l->len);
    CHECK(l->shaped <= 5 * (uint64_t)l->len + 4096);
}

static void check_queries(const txt_layout *l) {
    static txt_box boxes[64];
    for (int k = 0; k < 30; k++) {
        int32_t x = (int32_t)(t_rand64() % 200000) - 50000, y = (int32_t)(t_rand64() % 200000) - 20000;
        if (k < 3) x = k ? INT32_MAX : INT32_MIN, y = k == 2 ? INT32_MIN : INT32_MAX;
        txt_position p = txt_layout_hit(l, x, y);
        CHECK(p.offset <= l->len && boundary(l->graphemes, p.offset));
        txt_caret c;
        CHECK_EQ(txt_layout_caret(l, p, &c), TXT_OK);
        CHECK(c.line < l->nlines);
        txt_position q = { (uint32_t)(t_rand64() % (l->len + 4)), (uint8_t)(t_rand64() % 2) };
        CHECK_EQ(txt_layout_caret(l, q, &c), TXT_OK);
        CHECK(c.line < l->nlines && c.top == l->lines[c.line].top);
        uint32_t a = (uint32_t)(t_rand64() % (l->len + 4)), b = (uint32_t)(t_rand64() % (l->len + 4));
        size_t room = t_rand64() % 64, n = txt_layout_select(l, a, b, boxes, room);
        for (size_t i = 0; i < n && i < room; i++) CHECK(boxes[i].w > 0);
    }
}

/* Draws with a clip: nothing outside it changes, and inside it is what a
 * draw of the whole canvas puts there. */
static void check_draw(const txt_layout *l, txt_cache *cache) {
    static const uint32_t palette[] = { 0xFFFFFFFF, 0x80FF8040 };
    enum { W = 160, H = 96 };
    static uint32_t pixels[W * H];
    for (int i = 0; i < W * H; i++) pixels[i] = 0xFF123456;
    gfx_image img = { (uint8_t *)pixels, W, H, W * 4, GFX_XRGB8888 };
    gfx_canvas c;
    if (gfx_canvas_init(&c, &img, &t_al)) return;
    gfx_irect clip = { 10, 8, 120, 70 };
    gfx_clip_rect(&c, clip);
    int32_t x = (int32_t)(t_rand64() % 8000) - 4000, y = (int32_t)(t_rand64() % 8000) - 4000;
    int e = txt_layout_draw(l, cache, &c, x, y, palette, 2);
    CHECK(e == TXT_OK || e == TXT_ELIMIT || e == TXT_ENOMEM || e == TXT_EFORMAT || e == TXT_EINVAL ||
          e == TXT_EUNSUPPORTED);
    CHECK(cache->bytes <= cache->limit);
    int outside = 0;
    for (int py = 0; py < H; py++)
        for (int px = 0; px < W; px++)
            if (px < clip.x || px >= clip.x + clip.w || py < clip.y || py >= clip.y + clip.h)
                outside += pixels[py * W + px] != 0xFF123456;
    CHECK_EQ(outside, 0);
    gfx_canvas_free(&c);
    static uint32_t whole[W * H];
    for (int i = 0; i < W * H; i++) whole[i] = 0xFF123456;
    gfx_image all = { (uint8_t *)whole, W, H, W * 4, GFX_XRGB8888 };
    if (gfx_canvas_init(&c, &all, &t_al)) return;
    int e2 = txt_layout_draw(l, cache, &c, x, y, palette, 2);
    gfx_canvas_free(&c);
    if (e || e2) return;
    int differ = 0;
    for (int py = clip.y; py < clip.y + clip.h; py++)
        for (int px = clip.x; px < clip.x + clip.w; px++) differ += pixels[py * W + px] != whole[py * W + px];
    CHECK_EQ(differ, 0);
}

int main(int argc, char **argv) {
    long rounds = argc > 1 ? atol(argv[1]) : 12000;
    t_rng = argc > 2 ? strtoull(argv[2], NULL, 0) | 1 : 0x51F0A3C7u;
    fonts();
    static char text[1 << 14];
    static txt_style sty[TXT_MAX_STYLES];
    static txt_span spans[256];
    static const txt_font *fall[TXT_MAX_FALLBACK];
    static txt_feature feat[2] = { { TXT_TAG('l', 'i', 'g', 'a'), 0 }, { TXT_TAG('k', 'e', 'r', 'n'), 0 } };
    txt_cache cache;
    CHECK_EQ(txt_cache_init(&cache, &t_al, 20000), TXT_OK);
    long made = 0, refused = 0;
    for (long i = 0; i < rounds && !check_failures; i++) {
        if (i % 16 == 0) {
            txt_cache_clear(&cache); /* the damaged fonts move */
            mutate();
        }
        int hostile = t_rand64() % 2 != 0;
        size_t len = random_text(text, i % 200 ? 600 : sizeof text);
        uint8_t *copy = malloc(len + !len); /* exact, for ASan */
        memcpy(copy, text, len);
        txt_paragraph p;
        memset(&p, 0, sizeof p);
        p.text = (const char *)copy;
        p.len = len;
        p.nstyles = 1 + (uint32_t)(t_rand64() % 3);
        p.styles = sty;
        for (uint32_t s = 0; s < p.nstyles; s++) {
            sty[s] = (txt_style){ .font = any_font(hostile),
                                  .size = 1 + (uint32_t)(t_rand64() % (t_rand64() % 6 ? TXT_PX(40) : TXT_MAX_SIZE)),
                                  .weight = (uint16_t)(t_rand64() % 2 ? t_rand64() : 0),
                                  .optical = (uint16_t)(t_rand64() % 2 ? t_rand64() % 64 : 0),
                                  .colour = (uint8_t)(t_rand64() % 2),
                                  .features = feat, .nfeatures = (uint32_t)(t_rand64() % 3) };
        }
        uint32_t ns = 0;
        if (t_rand64() % 2) {
            spans[ns++] = (txt_span){ 0, (uint32_t)(t_rand64() % p.nstyles) };
            for (size_t at = 1 + t_rand64() % 9; at < len && ns < 256; at += 1 + t_rand64() % 17)
                spans[ns++] = (txt_span){ (uint32_t)at, (uint32_t)(t_rand64() % p.nstyles) };
        }
        p.spans = spans;
        p.nspans = ns;
        p.nfallback = (uint32_t)(t_rand64() % (TXT_MAX_FALLBACK + 1));
        for (uint32_t k = 0; k < p.nfallback; k++) fall[k] = any_font(hostile);
        p.fallback = fall;
        p.language = t_rand64() % 4 ? 0 : TXT_TAG('T', 'R', 'K', ' ');
        p.direction = (enum txt_dir)(t_rand64() % 3);
        switch (t_rand64() % 6) {
        case 0: p.width = TXT_NO_WIDTH; break;
        case 1: p.width = (int32_t)(t_rand64() % 3); break;
        case 2: p.width = (int32_t)(t_rand64() % (TXT_MAX_WIDTH + 1u)); break;
        default: p.width = (int32_t)(t_rand64() % 30000); break;
        }
        p.align = (txt_align)(t_rand64() % 3);
        p.wrap = t_rand64() % 4 != 0;
        p.ellipsis = t_rand64() % 3 == 0;
        p.max_lines = t_rand64() % 3 ? 0 : (uint32_t)(t_rand64() % 6);
        p.tab = t_rand64() % 2 ? 0 : (int32_t)(t_rand64() % 2 ? t_rand64() % 4000 : t_rand64() % INT32_MAX);

        int refuse = t_rand64() % 16 == 0;
        t_budget = refuse ? (int)(t_rand64() % 40) : 1 << 30;
        gfx_allocator a = { t_alloc_budget, t_free_count, NULL };
        t_live = 0;
        int before = t_budget;
        txt_layout l;
        int e = txt_layout_make(&l, &p, &a);
        CHECK(e == TXT_OK || e == TXT_ELIMIT || (refuse && e == TXT_ENOMEM));
        if (e) refused++;
        else {
            made++;
            check_layout(&l, &p);
            check_queries(&l);
            check_draw(&l, &cache);
            txt_layout_free(&l);
        }
        CHECK_EQ(t_live, -(before - t_budget)); /* every block given back */
        free(copy);
        if (check_failures) fprintf(stderr, "test_text_fuzz: round %ld\n", i);
    }
    txt_cache_free(&cache);
    printf("test_text_fuzz: %ld layouts, %ld refused or over a limit\n", made, refused);
    CHECK_DONE("test_text_fuzz");
}
