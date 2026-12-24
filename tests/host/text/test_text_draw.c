/* c2o-text's glyph cache and drawing (T6). Our own code.
 *
 *  - the cache against a model of it (least recently used out, the byte
 *    limit, what the current draw uses kept), and its masks against a cache
 *    that never drops anything;
 *  - a drawn layout against filling every glyph's outline where it belongs,
 *    in linear light, with room for the masks' 8-bit rounding;
 *  - golden frames at several sizes (TXT_WRITE_PPM=<dir> writes them to look
 *    at); clips; small caches; glyphs too big for a mask; limits; broken
 *    fonts; refused allocations. */
#include "gfx_test.h"
#include "layout.h"
#include "layout_fonts.h"

static lf_set LAT_SET, HEB_SET;
static fb LAT_B, HEB_B;
static txt_font LAT, HEB;
static const txt_font *FALL[1] = { &HEB };

static void fonts(void) {
    lf_latin(&LAT_SET);
    lf_hebrew(&HEB_SET);
    lf_build(&LAT_SET, 0, &LAT_B);
    lf_build(&HEB_SET, 0, &HEB_B);
    CHECK_EQ(txt_font_open(&LAT, LAT_B.b, LAT_B.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&HEB, HEB_B.b, HEB_B.n, 0), TXT_OK);
}

static txt_face face(const txt_font *f, int size) {
    txt_face t = { .font = f, .size = (uint32_t)TXT_PX(size) };
    txt_instance_init(&t.in, f);
    return t;
}

/* ---- the cache ---- */

static void test_cache_basics(void) {
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 100000), TXT_OK);
    txt_cache_begin(&c);
    txt_face f = face(&LAT, 20);
    txt_mask m;
    int a = lf_glyph(&LAT_SET, 'a');
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 0, &m), 1);
    CHECK(m.width > 0 && m.height > 0 && m.width < 20 && m.height < 20);
    CHECK(m.top < 0 && m.left >= 0);
    CHECK_EQ(c.misses, 1);
    CHECK_EQ(c.bytes, txt_cache_cost(m.width, m.height));
    txt_mask again;
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 0, &again), 1);
    CHECK_EQ(c.hits, 1);
    CHECK(again.data == m.data);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 1, &again), 1); /* a quarter right: another entry */
    CHECK_EQ(c.misses, 2);
    /* a space has no coverage, and is remembered too */
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)lf_glyph(&LAT_SET, ' '), 0, &m), 1);
    CHECK_EQ(m.width, 0);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)lf_glyph(&LAT_SET, ' '), 0, &m), 1);
    CHECK_EQ(c.hits, 2);
    /* another size, another instance, another font: other entries */
    txt_face g = face(&LAT, 21), h = face(&HEB, 20), i = f;
    i.in.coord[3] = 5;
    CHECK_EQ(txt_cache_glyph(&c, &g, (uint32_t)a, 0, &m), 1);
    CHECK_EQ(txt_cache_glyph(&c, &h, 2, 0, &m), 1);
    CHECK_EQ(txt_cache_glyph(&c, &i, (uint32_t)a, 0, &m), 1);
    CHECK_EQ(c.misses, 6);
    /* too big for a mask: the outline is left in c.path */
    txt_face big = face(&LAT, 600);
    CHECK_EQ(txt_cache_glyph(&c, &big, (uint32_t)a, 0, &m), 0);
    CHECK(c.path.npts > 0);
    CHECK_EQ(c.bypasses, 1);
    /* bad arguments */
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 4, &m), TXT_EINVAL);
    CHECK_EQ(txt_cache_glyph(&c, &f, LAT.num_glyphs, 0, &m), TXT_EINVAL);
    CHECK_EQ(txt_cache_glyph(&c, NULL, 1, 0, &m), TXT_EINVAL);
    CHECK_EQ(txt_cache_glyph(NULL, &f, 1, 0, &m), TXT_EINVAL);
    txt_cache_clear(&c);
    CHECK_EQ(c.bytes, 0);
    CHECK_EQ(c.count, 0);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 0, &m), 1);
    CHECK_EQ(c.misses, 8);
    txt_cache_free(&c);
    CHECK_EQ(txt_cache_init(NULL, &t_al, 0), TXT_EINVAL);
    CHECK_EQ(txt_cache_init(&c, NULL, 0), TXT_EINVAL);
    txt_cache_free(&c);
}

/* Thousands of keys that differ only in the instance or the quarter pixel,
 * so that many share a bucket of the table: each is its own entry. */
static void test_cache_shared_buckets(void) {
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, (size_t)1 << 26), TXT_OK);
    txt_cache_begin(&c);
    txt_face f = face(&LAT, 7);
    txt_mask m;
    uint32_t a = (uint32_t)lf_glyph(&LAT_SET, 'a');
    enum { N = 4000 };
    for (int twice = 0; twice < 2; twice++)
        for (int i = 0; i < N; i++)
            for (uint32_t q = 0; q < 4; q++) {
                f.in.coord[0] = (int16_t)i;
                CHECK_EQ(txt_cache_glyph(&c, &f, a, q, &m), 1);
            }
    CHECK_EQ(c.misses, 4 * N);
    CHECK_EQ(c.hits, 4 * N);
    CHECK_EQ(c.count, 4 * N);
    txt_cache_free(&c);
}

static void draw_into(gfx_image *img, const txt_layout *l, txt_cache *c, int32_t x, int32_t y,
                      const gfx_irect *clip, int want);
static void uncull(txt_layout *l);

/* The hash mixes the quarter pixel in last, so two quarters of one glyph are
 * always 255 buckets or more apart. The cache must not rely on that: with one
 * entry put into every bucket, another quarter still isn't taken for it. */
static void test_cache_quarter_in_one_bucket(void) {
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    txt_cache_begin(&c);
    txt_face f = face(&LAT, 20);
    txt_mask m;
    uint32_t a = (uint32_t)lf_glyph(&LAT_SET, 'a');
    CHECK_EQ(txt_cache_glyph(&c, &f, a, 0, &m), 1);
    uint32_t own = 0;
    while (own < TXT_CACHE_BUCKETS && !c.buckets[own]) own++;
    CHECK(own < TXT_CACHE_BUCKETS);
    if (own == TXT_CACHE_BUCKETS) return;
    struct txt_cache_entry *e = c.buckets[own];
    for (uint32_t i = 0; i < TXT_CACHE_BUCKETS; i++) c.buckets[i] = e;
    CHECK_EQ(txt_cache_glyph(&c, &f, a, 1, &m), 1);
    CHECK_EQ(c.hits, 0);
    CHECK_EQ(c.misses, 2);
    for (uint32_t i = 0; i < TXT_CACHE_BUCKETS; i++)
        if (i != own && c.buckets[i] == e) c.buckets[i] = NULL;
    txt_cache_free(&c);
}

/* Every opened font has its own id, so the cache can't take one font's mask
 * for another's opened into the same memory; dropping a font takes its
 * entries only. */
static void test_font_ids(void) {
    static lf_set set;
    static fb tall_b;
    lf_latin(&set);
    lf_set_adv(&set, 'a', 900); /* a wider "a" */
    lf_build(&set, 0, &tall_b);
    txt_font f, g;
    CHECK_EQ(txt_font_open(&f, LAT_B.b, LAT_B.n, 0), TXT_OK);
    CHECK_EQ(txt_font_open(&g, LAT_B.b, LAT_B.n, 0), TXT_OK);
    CHECK(f.id != 0 && g.id != 0 && f.id != g.id);
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    txt_cache_begin(&c);
    uint32_t a = (uint32_t)lf_glyph(&set, 'a');
    txt_face fa = face(&f, 20), ga = face(&g, 20);
    txt_mask m;
    CHECK_EQ(txt_cache_glyph(&c, &fa, a, 0, &m), 1);
    int32_t narrow = m.width;
    CHECK_EQ(txt_cache_glyph(&c, &ga, a, 0, &m), 1);
    CHECK_EQ(c.count, 2);
    /* the same txt_font, now holding another font */
    CHECK_EQ(txt_font_open(&f, tall_b.b, tall_b.n, 0), TXT_OK);
    fa = face(&f, 20);
    CHECK_EQ(txt_cache_glyph(&c, &fa, a, 0, &m), 1);
    CHECK(m.width > narrow);
    CHECK_EQ(c.count, 3);
    txt_cache_drop_font(&c, &g);
    CHECK_EQ(c.count, 2);
    CHECK_EQ(txt_cache_glyph(&c, &fa, a, 0, &m), 1);
    CHECK_EQ(c.hits, 1);
    CHECK_EQ(txt_cache_glyph(&c, &ga, a, 0, &m), 1);
    CHECK_EQ(c.count, 3);
    txt_cache_drop_font(&c, &f);
    txt_cache_drop_font(&c, &g);
    CHECK_EQ(c.count, 1); /* what the first contents of f drew: no font names it now */
    txt_cache_drop_font(NULL, &f);
    txt_cache_drop_font(&c, NULL);
    txt_cache_free(&c);
}

/* A glyph whose outline is broken: its error is kept, so it isn't decoded
 * again, and a draw leaves it out, draws the rest and says so. */
static void test_broken_glyph(void) {
    static uint8_t broken[1 << 17];
    memcpy(broken, LAT_B.b, LAT_B.n);
    txt_font f;
    CHECK_EQ(txt_font_open(&f, broken, LAT_B.n, 0), TXT_OK);
    uint32_t a = (uint32_t)lf_glyph(&LAT_SET, 'a');
    const uint8_t *entry = broken + f.loca.off + 4 * a;
    uint32_t at = f.glyf.off + ((uint32_t)entry[0] << 24 | (uint32_t)entry[1] << 16 | (uint32_t)entry[2] << 8 | entry[3]);
    broken[at] = 0x7f; /* 32767 contours */
    broken[at + 1] = 0xff;
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    txt_cache_begin(&c);
    txt_face fc = face(&f, 20);
    txt_mask m;
    CHECK_EQ(txt_cache_glyph(&c, &fc, a, 0, &m), TXT_EFORMAT);
    CHECK_EQ(txt_cache_glyph(&c, &fc, a, 0, &m), TXT_EFORMAT);
    CHECK_EQ(c.misses, 1);
    txt_style st = { .font = &f, .size = TXT_PX(20) };
    txt_paragraph p = { .text = "bab", .len = 3, .styles = &st, .nstyles = 1, .width = TXT_NO_WIDTH };
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    gfx_image img = t_image(60, 40, GFX_XRGB8888), blank = t_image(60, 40, GFX_XRGB8888);
    draw_into(&blank, &l, &c, TXT_PX(200), 0, NULL, TXT_OK); /* all off the canvas */
    for (int again = 0; again < 2; again++) draw_into(&img, &l, &c, 0, 0, NULL, TXT_EFORMAT);
    CHECK(t_hash(&img) != t_hash(&blank));
    txt_layout_free(&l);
    txt_cache_free(&c);
    free(img.data);
    free(blank.data);
}

/* A mask of exactly the limit's size stays; one byte less and it doesn't. */
static void test_cache_limit_edges(void) {
    txt_face f = face(&LAT, 20);
    txt_mask m;
    int a = lf_glyph(&LAT_SET, 'a'), b = lf_glyph(&LAT_SET, 'b');
    txt_cache c;
    txt_cache_init(&c, &t_al, 100000);
    txt_cache_begin(&c);
    txt_cache_glyph(&c, &f, (uint32_t)a, 0, &m);
    size_t alone = c.bytes;
    txt_cache_glyph(&c, &f, (uint32_t)b, 0, &m);
    size_t one = c.bytes - alone; /* b's, the taller of the two */
    CHECK(one >= alone);
    txt_cache_free(&c);
    txt_cache_init(&c, &t_al, one);
    txt_cache_begin(&c);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 0, &m), 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)b, 0, &m), 1); /* the same draw: a stays */
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.evictions, 0);
    CHECK_EQ(c.uncached, 1);
    CHECK(m.data == c.scratch);
    txt_cache_begin(&c);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)b, 0, &m), 1); /* a new draw: b takes its place */
    CHECK_EQ(c.evictions, 1);
    CHECK_EQ(c.count, 1);
    CHECK(c.bytes <= one);
    txt_cache_free(&c);
    txt_cache_init(&c, &t_al, alone - 1);
    txt_cache_begin(&c);
    CHECK_EQ(txt_cache_glyph(&c, &f, (uint32_t)a, 0, &m), 1);
    CHECK_EQ(c.count, 0);
    CHECK_EQ(c.bytes, 0);
    txt_cache_free(&c);
}

typedef struct { const txt_font *font; int size; uint32_t glyph, quarter; size_t cost; uint64_t draw; } key;

/* Random lookups against a model: an array in least recently used order. */
static void test_cache_model(void) {
    static const int sizes[] = { 8, 10, 13, 20, 40, 120, 400 };
    for (int round = 0; round < 40; round++) {
        size_t limit = round < 2 ? (size_t)round * 100 : (size_t)(t_rand64() % 40000);
        txt_cache c, all;
        CHECK_EQ(txt_cache_init(&c, &t_al_count, limit), TXT_OK);
        CHECK_EQ(txt_cache_init(&all, &t_al, (size_t)1 << 28), TXT_OK);
        static key list[4096]; /* list[0]: the least recently used */
        size_t n = 0, bytes = 0;
        uint64_t draw = 0, hits = 0, misses = 0, evictions = 0, uncached = 0, bypasses = 0;
        uint32_t spread = 3 + (uint32_t)(t_rand64() % 60);
        for (int op = 0; op < 1500; op++) {
            if (!op || t_rand64() % 40 == 0) {
                txt_cache_begin(&c);
                draw++;
            }
            const txt_font *font = t_rand64() % 8 ? &LAT : &HEB;
            int size = sizes[t_rand64() % (t_rand64() % 8 ? 5 : 7)];
            uint32_t glyph = (uint32_t)(t_rand64() % spread) % font->num_glyphs, quarter = (uint32_t)(t_rand64() % 4);
            txt_face f = face(font, size);
            txt_mask m, ref;
            int r = txt_cache_glyph(&c, &f, glyph, quarter, &m), want = txt_cache_glyph(&all, &f, glyph, quarter, &ref);
            CHECK_EQ(r, want);
            if (r == 1) {
                CHECK(m.width == ref.width && m.height == ref.height && m.left == ref.left && m.top == ref.top);
                for (int32_t y = 0; y < m.height; y++)
                    CHECK(!memcmp(m.data + (size_t)y * (size_t)m.stride, ref.data + (size_t)y * (size_t)ref.stride,
                                  (size_t)m.width));
            }
            size_t i = 0;
            while (i < n && !(list[i].font == font && list[i].size == size && list[i].glyph == glyph &&
                              list[i].quarter == quarter)) i++;
            if (i < n) {
                hits++;
                key k = list[i];
                k.draw = draw;
                memmove(list + i, list + i + 1, (n - i - 1) * sizeof *list);
                list[n - 1] = k;
            } else {
                misses++;
                if (!r) {
                    bypasses++;
                } else {
                    size_t cost = txt_cache_cost(m.width, m.height);
                    while (cost <= limit && bytes + cost > limit && n && list[0].draw != draw) {
                        bytes -= list[0].cost;
                        memmove(list, list + 1, (--n) * sizeof *list);
                        evictions++;
                    }
                    if (bytes + cost > limit) uncached++;
                    else {
                        list[n++] = (key){ font, size, glyph, quarter, cost, draw };
                        bytes += cost;
                    }
                }
            }
            CHECK_EQ(c.hits, hits);
            CHECK_EQ(c.misses, misses);
            CHECK_EQ(c.evictions, evictions);
            CHECK_EQ(c.uncached, uncached);
            CHECK_EQ(c.bypasses, bypasses);
            CHECK_EQ(c.bytes, bytes);
            CHECK_EQ(c.count, n);
            CHECK(c.bytes <= limit);
            if (check_failures) return;
        }
        txt_cache_free(&c);
        txt_cache_free(&all);
        CHECK_EQ(t_live, 0);
    }
}

/* ---- drawing ---- */

static const uint32_t PALETTE[3] = { 0xFFECEFF4, 0xFF4FA3FF, 0x80FFB347 };

static const char SAMPLE[] = "Hamburgefons iv 0123 (the) quick-brown fox, jumps!\n"
                             "\xd7\x90\xd7\x91\xd7\x92 abc a\xcc\x81\xc2\xa0\xe2\x98\xba\tend";

static txt_style STY[3];
static txt_span SPAN[4];

static int sample(txt_layout *l, const char *text, int size, int width) {
    STY[0] = (txt_style){ .font = &LAT, .size = (uint32_t)TXT_PX(size) };
    STY[1] = STY[0];
    STY[1].colour = 1;
    STY[2] = STY[0];
    STY[2].colour = 2;
    STY[2].size = (uint32_t)TXT_PX(size) * 3 / 2;
    SPAN[0] = (txt_span){ 0, 0 };
    SPAN[1] = (txt_span){ 6, 1 };
    SPAN[2] = (txt_span){ 16, 2 };
    SPAN[3] = (txt_span){ 24, 0 };
    txt_paragraph p = { .text = text, .len = strlen(text), .styles = STY, .nstyles = 3, .spans = SPAN, .nspans = 4,
                        .fallback = FALL, .nfallback = 1, .direction = TXT_DIR_AUTO, .width = TXT_PX(width),
                        .wrap = 1 };
    return txt_layout_make(l, &p, &t_al);
}

/* Fills every glyph's outline where txt_layout_draw should put its mask. */
static void reference(const txt_layout *l, gfx_canvas *c, int32_t x, int32_t y) {
    gfx_path path;
    gfx_path_init(&path, &t_al);
    for (uint32_t k = 0; k < l->nruns; k++) {
        const txt_run *r = &l->runs[k];
        const txt_face *f = &l->faces[r->face];
        gfx_paint paint = gfx_paint_solid(gfx_color_from_argb(PALETTE[f->colour]));
        for (uint32_t g = r->first_glyph; g < r->first_glyph + r->nglyphs; g++) {
            int64_t px = (int64_t)x + l->glyphs[g].x, py = (int64_t)y + l->glyphs[g].y;
            int64_t q = (int64_t)floor((double)(px + 8) / 16), iy = (int64_t)floor((double)(py + 32) / 64);
            gfx_path_reset(&path);
            CHECK_EQ(txt_glyph_outline_at(f->font, &f->in, l->glyphs[g].glyph,
                                          (float)f->size / 64.0f / (float)f->font->units_per_em,
                                          (float)((double)q / 4), (float)iy, &path), TXT_OK);
            gfx_fill_path(c, &path, GFX_NONZERO, &paint, GFX_BLEND_SRC_OVER);
        }
    }
    gfx_path_free(&path);
}

/* Outlines whose variation data is dear count against a draw's steps. */
static void test_variation_steps(void) {
    static lf_set set;
    static fb busy_b;
    static txt_font busy;
    lf_latin(&set);
    lf_build(&set, LF_AXES | LF_BUSY, &busy_b);
    CHECK_EQ(txt_font_open(&busy, busy_b.b, busy_b.n, 0), TXT_OK);
    static char many[2001];
    memset(many, 'a', 2000);
    txt_style st = { .font = &busy, .size = TXT_PX(10), .weight = 900 };
    txt_paragraph p = { .text = many, .len = 2000, .styles = &st, .nstyles = 1, .width = TXT_PX(1000), .wrap = 1 };
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    gfx_image img = t_image(1000, 300, GFX_XRGB8888);
    CHECK(l.height <= TXT_PX(300)); /* every glyph is on the canvas */
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 0), TXT_OK); /* every glyph drawn anew */
    gfx_canvas cv;
    gfx_canvas_init(&cv, &img, &t_al);
    CHECK_EQ(txt_layout_draw(&l, &c, &cv, 0, 0, PALETTE, 3), TXT_ELIMIT);
    CHECK(c.misses < 2000);
    txt_cache_free(&c);
    /* kept masks cost nothing again, and a glyph refused for the budget
     * isn't remembered as broken */
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    for (int again = 0; again < 2; again++) CHECK_EQ(txt_layout_draw(&l, &c, &cv, 0, 0, PALETTE, 3), TXT_OK);
    txt_cache_free(&c);
    gfx_canvas_free(&cv);
    free(img.data);
    txt_layout_free(&l);
}

/* The draw counts what reading a glyph takes and what its path holds: one
 * that is long to read and draws nothing, or fails once it is read, or has a
 * path twice as long as what was read, can't be read at every one of a
 * draw's places. Kept masks and kept errors cost nothing again. */
static void test_heavy_outlines(void) {
    static lf_set set;
    static fb b;
    static txt_font heavy;
    lf_latin(&set);
    lf_build(&set, LF_HEAVY | LF_DENSE, &b);
    CHECK_EQ(txt_font_open(&heavy, b.b, b.n, 0), TXT_OK);
    for (int which = 0; which < 3; which++) {
        int error = which == 1 ? TXT_EFORMAT : TXT_ELIMIT; /* the first one a draw reports */
        static char text[1001];
        for (int i = 0; i < 1000; i++) text[i] = i % 2 ? "abc"[which] : 'x';
        txt_style st = { .font = &heavy, .size = TXT_PX(10) };
        txt_paragraph p = { .text = text, .len = 1000, .styles = &st, .nstyles = 1, .width = TXT_PX(200), .wrap = 1 };
        txt_layout l;
        CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
        CHECK(l.height <= TXT_PX(500)); /* every glyph is on the canvas */
        gfx_image img = t_image(220, 500, GFX_XRGB8888);
        txt_cache c;
        CHECK_EQ(txt_cache_init(&c, &t_al, 0), TXT_OK); /* every glyph read anew */
        draw_into(&img, &l, &c, 0, 0, NULL, error);
        CHECK(c.misses < 200); /* 30,000 contours, 60,000 points read or in the path */
        txt_cache_free(&c);
        CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
        draw_into(&img, &l, &c, 0, 0, NULL, which == 1 ? TXT_EFORMAT : TXT_OK);
        CHECK_EQ(c.misses + c.hits, 1000);
        CHECK(c.misses <= 4 * 2); /* each of the two in four quarters */
        txt_cache_free(&c);
        free(img.data);
        txt_layout_free(&l);
    }
}

/* A big glyph is filled in pieces, and each piece reads its whole path: the
 * points of the pieces count against the draw too. A path of 60,000 points
 * in 64 pieces is within it once, a second time is past it. */
static void test_piece_points(void) {
    static lf_set set;
    static fb b;
    static txt_font dense;
    lf_latin(&set);
    lf_build(&set, LF_DENSE, &b);
    CHECK_EQ(txt_font_open(&dense, b.b, b.n, 0), TXT_OK);
    gfx_image img = t_image(2048, 2048, GFX_XRGB8888);
    for (int n = 1; n <= 2; n++) {
        txt_style st = { .font = &dense, .size = TXT_PX(1000) };
        txt_paragraph p = { .text = "ccc", .len = (size_t)n, .styles = &st, .nstyles = 1, .width = TXT_NO_WIDTH };
        txt_layout l;
        CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
        for (uint32_t i = 0; i < l.nglyphs; i++) l.glyphs[i].x = 0, l.glyphs[i].y = TXT_PX(2000);
        uncull(&l);
        txt_cache c;
        CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
        draw_into(&img, &l, &c, 0, 0, NULL, n == 1 ? TXT_OK : TXT_ELIMIT);
        CHECK_EQ(c.bypasses, n);
        txt_cache_free(&c);
        txt_layout_free(&l);
    }
    free(img.data);
}

/* The largest difference of any channel of two RGBA16 images. */
static int differ(const gfx_image *a, const gfx_image *b) {
    int most = 0;
    for (int y = 0; y < a->height; y++)
        for (int x = 0; x < a->width; x++)
            for (int k = 0; k < 4; k++) {
                int d = abs((int)t_px16(a, x, y)[k] - (int)t_px16(b, x, y)[k]);
                if (d > most) most = d;
            }
    return most;
}

static void draw_into(gfx_image *img, const txt_layout *l, txt_cache *c, int32_t x, int32_t y,
                      const gfx_irect *clip, int want) {
    gfx_canvas cv;
    CHECK_EQ(gfx_canvas_init(&cv, img, &t_al), GFX_OK);
    gfx_clear(&cv, gfx_color_from_argb(0xFF101418));
    if (clip) gfx_clip_rect(&cv, *clip);
    gfx_set_matrix(&cv, gfx_matrix_translate(1000, 1000)); /* not used by the draw */
    CHECK_EQ(txt_layout_draw(l, c, &cv, x, y, PALETTE, 3), want);
    CHECK_EQ(cv.st.matrix.e, 1000);
    CHECK_EQ(cv.error, GFX_OK);
    gfx_canvas_free(&cv);
}

static void test_against_outlines(void) {
    static const int sizes[] = { 9, 13, 24, 57 };
    static const size_t limits[] = { 1u << 20, 0, 3000 };
    for (int s = 0; s < 4; s++) {
        txt_layout l;
        CHECK_EQ(sample(&l, SAMPLE, sizes[s], sizes[s] * 22), TXT_OK);
        int w = sizes[s] * 24, h = l.height / 64 + 16;
        gfx_image ref = t_image(w, h, GFX_RGBA16), got = t_image(w, h, GFX_RGBA16);
        gfx_canvas cv;
        gfx_canvas_init(&cv, &ref, &t_al);
        gfx_clear(&cv, gfx_color_from_argb(0xFF101418));
        int32_t x = TXT_PX(5) + 21, y = TXT_PX(3) + 40; /* not on whole pixels */
        reference(&l, &cv, x, y);
        gfx_canvas_free(&cv);
        for (int k = 0; k < 3; k++) {
            txt_cache c;
            txt_cache_init(&c, &t_al, limits[k]);
            for (int again = 0; again < 2; again++) {
                draw_into(&got, &l, &c, x, y, NULL, TXT_OK);
                CHECK(differ(&ref, &got) <= 200); /* a mask's 8 bits: 257 a step */
            }
            txt_cache_free(&c);
        }
        free(ref.data);
        free(got.data);
        txt_layout_free(&l);
    }
}

/* A clipped draw changes nothing outside the clip and inside it gives what
 * an unclipped draw gives. */
static void test_clip(void) {
    txt_layout l;
    CHECK_EQ(sample(&l, SAMPLE, 17, 250), TXT_OK);
    gfx_image whole = t_image(300, 200, GFX_XRGB8888), part = t_image(300, 200, GFX_XRGB8888),
              blank = t_image(300, 200, GFX_XRGB8888);
    txt_cache c;
    txt_cache_init(&c, &t_al, 1u << 20);
    draw_into(&whole, &l, &c, TXT_PX(4), TXT_PX(4), NULL, TXT_OK);
    gfx_canvas cv;
    gfx_canvas_init(&cv, &blank, &t_al);
    gfx_clear(&cv, gfx_color_from_argb(0xFF101418));
    gfx_canvas_free(&cv);
    for (int k = 0; k < 200; k++) {
        gfx_irect r = { (int32_t)(t_rand64() % 320) - 10, (int32_t)(t_rand64() % 220) - 10,
                        (int32_t)(t_rand64() % 90), (int32_t)(t_rand64() % (k % 3 ? 90 : 4)) };
        draw_into(&part, &l, &c, TXT_PX(4), TXT_PX(4), &r, TXT_OK);
        int bad = 0;
        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 300; x++) {
                int in = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
                bad += t_px32(&part, x, y) != t_px32(in ? &whole : &blank, x, y);
            }
        CHECK_EQ(bad, 0);
    }
    /* moved partly and wholly off the canvas */
    static const int at[][2] = { { -100, -30 }, { 290, 190 }, { -5000, 0 }, { 0, -5000 }, { 4000, 4000 } };
    for (int k = 0; k < 5; k++) draw_into(&part, &l, &c, TXT_PX(at[k][0]), TXT_PX(at[k][1]), NULL, TXT_OK);
    draw_into(&part, &l, &c, INT32_MAX, INT32_MIN, NULL, TXT_OK);
    draw_into(&part, &l, &c, INT32_MIN, INT32_MAX, NULL, TXT_OK);
    txt_cache_free(&c);
    free(whole.data);
    free(part.data);
    free(blank.data);
    txt_layout_free(&l);
}

/* Partial redraws: whatever the clip, what is inside it is what a whole draw
 * puts there, also for a glyph ten ems wide and marks piled far above the
 * line, of which only a far part may be inside. */
static void test_partial_redraws(void) {
    static lf_set set;
    static fb b;
    static txt_font odd;
    lf_latin(&set);
    lf_set_adv(&set, 'W', 10000);
    lf_build(&set, LF_LAYOUT | LF_STACK, &b);
    CHECK_EQ(txt_font_open(&odd, b.b, b.n, 0), TXT_OK);
    char text[128] = "aWa x";
    for (int i = 0; i < 20; i++) strcat(text, "\xcc\x81");
    strcat(text, " yz\naaW \xd7\x90\xd7\x91 W!");
    txt_style st = { .font = &odd, .size = TXT_PX(20) };
    txt_paragraph p = { .text = text, .len = strlen(text), .styles = &st, .nstyles = 1, .fallback = FALL,
                        .nfallback = 1, .width = TXT_NO_WIDTH };
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    enum { W = 520, H = 200, X = 7, Y = 110 };
    gfx_image whole = t_image(W, H, GFX_XRGB8888), part = t_image(W, H, GFX_XRGB8888),
              blank = t_image(W, H, GFX_XRGB8888);
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    draw_into(&whole, &l, &c, TXT_PX(X), TXT_PX(Y), NULL, TXT_OK);
    gfx_canvas cv;
    gfx_canvas_init(&cv, &blank, &t_al);
    gfx_clear(&cv, gfx_color_from_argb(0xFF101418));
    gfx_canvas_free(&cv);
    /* the far parts are there at all: the right end of the first W, the top
     * of the pile of marks */
    /* (the first baseline is 18 px under Y, the stack reaches 94 px up) */
    static const gfx_irect far[] = { { 180, 120, 15, 6 }, { 0, 32, 520, 10 } };
    for (int k = 0; k < 2; k++) {
        int inked = 0;
        for (int y = far[k].y; y < far[k].y + far[k].h; y++)
            for (int x = far[k].x; x < far[k].x + far[k].w; x++) inked += t_px32(&whole, x, y) != t_px32(&blank, x, y);
        CHECK(inked > 0);
    }
    for (int k = 0; k < 300; k++) {
        gfx_irect r = k < 2 ? far[k] : (gfx_irect){ (int32_t)(t_rand64() % W) - 8, (int32_t)(t_rand64() % H) - 8,
                                                    1 + (int32_t)(t_rand64() % (k % 2 ? 60 : 6)),
                                                    1 + (int32_t)(t_rand64() % (k % 2 ? 60 : 6)) };
        if (k % 3 == 2) txt_cache_clear(&c); /* also when nothing is cached yet */
        draw_into(&part, &l, &c, TXT_PX(X), TXT_PX(Y), &r, TXT_OK);
        int bad = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int in = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
                bad += t_px32(&part, x, y) != t_px32(in ? &whole : &blank, x, y);
            }
        CHECK_EQ(bad, 0);
        if (bad) break;
    }
    /* a run's ink box holds what its glyphs draw */
    for (uint32_t i = 0; i < l.nruns; i++) {
        const txt_run *r = &l.runs[i];
        CHECK(r->nglyphs == 0 || (r->ink_x0 <= r->ink_x1 && r->ink_y0 <= r->ink_y1));
    }
    txt_cache_free(&c);
    free(whole.data);
    free(part.data);
    free(blank.data);
    txt_layout_free(&l);
}

/* The same for glyphs too big for a mask: exactly, also in the soft edges. */
static void test_partial_redraws_big(void) {
    static const int sizes[] = { 368, 520, 640 };
    enum { W = 320, H = 240 };
    gfx_image whole = t_image(W, H, GFX_XRGB8888), part = t_image(W, H, GFX_XRGB8888);
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    int bad = 0;
    t_rng = 0x6C7F5A11u; /* k = 35 showed the difference a direct fill makes */
    for (int k = 0; k < 90 && !bad; k++) {
        txt_layout l;
        CHECK_EQ(sample(&l, "og@(e) \xd7\x90", sizes[k % 3], 6000), TXT_OK);
        int32_t x = -(int32_t)(t_rand64() % (uint64_t)l.width),
                y = -(int32_t)(t_rand64() % (uint64_t)l.height);
        draw_into(&whole, &l, &c, x, y, NULL, TXT_OK);
        for (int j = 0; j < 6; j++) {
            gfx_irect r = { (int32_t)(t_rand64() % W), (int32_t)(t_rand64() % H), 1 + (int32_t)(t_rand64() % 200),
                            1 + (int32_t)(t_rand64() % 120) };
            draw_into(&part, &l, &c, x, y, &r, TXT_OK);
            for (int py = r.y; py < H && py < r.y + r.h; py++)
                for (int px = r.x; px < W && px < r.x + r.w; px++) bad += t_px32(&part, px, py) != t_px32(&whole, px, py);
        }
        txt_layout_free(&l);
    }
    CHECK_EQ(bad, 0);
    CHECK(c.bypasses > 0);
    txt_cache_free(&c);
    free(whole.data);
    free(part.data);
}

static void golden(const char *name, int size, int w, int h, uint64_t want) {
    txt_layout l;
    CHECK_EQ(sample(&l, SAMPLE, size, w - 8), TXT_OK);
    gfx_image img = t_image(w, h, GFX_XRGB8888);
    txt_cache c;
    txt_cache_init(&c, &t_al, 1u << 20);
    draw_into(&img, &l, &c, TXT_PX(4), TXT_PX(4), NULL, TXT_OK);
    const char *dir = getenv("TXT_WRITE_PPM");
    if (dir) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
        t_write_ppm(&img, path);
    }
    uint64_t h_ = t_hash(&img);
    check_count++;
    if (h_ != want) {
        check_failures++;
        fprintf(stderr, "golden %s: 0x%016llx\n", name, (unsigned long long)h_);
    }
    txt_cache_free(&c);
    free(img.data);
    txt_layout_free(&l);
}

static void test_goldens(void) {
    golden("text-11", 11, 200, 90, 0x9ef5a3860632b8afull);
    golden("text-13", 13, 240, 100, 0x54557d031b7825ceull);
    golden("text-17", 17, 300, 130, 0xa8792ae780553bd6ull);
    golden("text-24", 24, 400, 180, 0x0faea1434e152a41ull);
    golden("text-48", 48, 800, 360, 0x10e985024a65d8beull);
}

/* For tests that move glyphs by hand: every run may then be anywhere. */
static void uncull(txt_layout *l) {
    for (uint32_t i = 0; i < l->nruns; i++) {
        txt_run *r = &l->runs[i];
        r->ink_x0 = r->ink_y0 = -TXT_COORD_MAX;
        r->ink_x1 = r->ink_y1 = r->reach_left = r->reach_right = TXT_COORD_MAX;
    }
}

/* Glyphs too big for a mask are filled directly, and match; a draw's limits
 * stop a hostile amount of them. */
static void test_big(void) {
    txt_layout l;
    CHECK_EQ(sample(&l, "Hi g", 500, 2000), TXT_OK);
    gfx_image ref = t_image(1000, 600, GFX_RGBA16), got = t_image(1000, 600, GFX_RGBA16);
    gfx_canvas cv;
    gfx_canvas_init(&cv, &ref, &t_al);
    gfx_clear(&cv, gfx_color_from_argb(0xFF101418));
    reference(&l, &cv, 0, 0);
    gfx_canvas_free(&cv);
    txt_cache c;
    txt_cache_init(&c, &t_al, 1u << 20);
    draw_into(&got, &l, &c, 0, 0, NULL, TXT_OK);
    CHECK_EQ(c.bypasses, 3); /* H, i and g; the space is kept */
    CHECK(differ(&ref, &got) <= 200);
    txt_cache_free(&c);
    free(ref.data);
    free(got.data);
    txt_layout_free(&l);

    /* many huge glyphs on top of one another: the area limit */
    static char many[4096];
    memset(many, 'H', sizeof many - 1);
    STY[0] = (txt_style){ .font = &LAT, .size = TXT_MAX_SIZE };
    txt_paragraph p = { .text = many, .len = sizeof many - 1, .styles = STY, .nstyles = 1, .width = 0, .wrap = 0 };
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    for (uint32_t i = 0; i < l.nglyphs; i++) l.glyphs[i].x = 0;
    uncull(&l);
    gfx_image big = t_image(1280, 800, GFX_XRGB8888);
    txt_cache_init(&c, &t_al, 1u << 20);
    draw_into(&big, &l, &c, 0, 0, NULL, TXT_ELIMIT);
    CHECK(c.bypasses <= TXT_DRAW_MAX_RASTERS);
    txt_cache_free(&c);
    free(big.data);
    txt_layout_free(&l);

    /* many different glyphs that don't stay: the count limit */
    static char mixed[60000];
    for (size_t i = 0; i < sizeof mixed - 1; i++) mixed[i] = (char)('a' + i % 26);
    STY[0] = (txt_style){ .font = &LAT, .size = TXT_PX(10) };
    p = (txt_paragraph){ .text = mixed, .len = sizeof mixed - 1, .styles = STY, .nstyles = 1,
                         .width = TXT_PX(1200), .wrap = 1 };
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    for (uint32_t i = 0; i < l.nlines; i++) l.lines[i].top = 0;
    for (uint32_t i = 0; i < l.nglyphs; i++) l.glyphs[i].y = TXT_PX(20);
    uncull(&l);
    gfx_image small = t_image(1280, 40, GFX_XRGB8888);
    txt_cache_init(&c, &t_al, 0);
    draw_into(&small, &l, &c, 0, 0, NULL, TXT_ELIMIT);
    CHECK_EQ(c.misses, TXT_DRAW_MAX_RASTERS);
    txt_cache_free(&c);
    /* with room to keep them there is no limit to hits */
    txt_cache_init(&c, &t_al, 1u << 20);
    draw_into(&small, &l, &c, 0, 0, NULL, TXT_OK);
    CHECK_EQ(c.misses + c.hits, l.nglyphs);
    txt_cache_free(&c);
    free(small.data);
    txt_layout_free(&l);
}

/* Cached masks count against a draw's area too: thousands of big masks on
 * one spot stop at the limit, while a whole 4K page of small text, far more
 * than any screen needs, is drawn. */
static void test_area(void) {
    enum { MARKS = 8000 };
    static char marks[1 + 2 * MARKS + 1] = "a";
    for (int i = 0; i < MARKS; i++) memcpy(marks + 1 + 2 * i, "\xcc\x81", 2);
    txt_style st = { .font = &LAT, .size = TXT_MAX_SIZE };
    txt_paragraph p = { .text = marks, .len = 1 + 2 * MARKS, .styles = &st, .nstyles = 1, .width = TXT_NO_WIDTH };
    txt_layout l;
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    gfx_image img = t_image(1000, 1100, GFX_XRGB8888);
    txt_cache c;
    CHECK_EQ(txt_cache_init(&c, &t_al, 1u << 20), TXT_OK);
    draw_into(&img, &l, &c, 0, 0, NULL, TXT_ELIMIT);
    CHECK(c.hits > 1000 && c.bypasses == 1); /* the marks are cached masks */
    free(img.data);
    txt_layout_free(&l);

    enum { PAGE = 3840 / 9 * 2160 / 24 };
    static char page[PAGE];
    for (int i = 0; i < PAGE; i++) page[i] = (char)('a' + i % 26);
    st.size = TXT_PX(20);
    p = (txt_paragraph){ .text = page, .len = PAGE, .styles = &st, .nstyles = 1, .width = TXT_PX(3840), .wrap = 1 };
    CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
    CHECK(l.height >= TXT_PX(2160));
    img = t_image(3840, 2160, GFX_XRGB8888);
    txt_cache_clear(&c);
    draw_into(&img, &l, &c, 0, 0, NULL, TXT_OK);
    txt_cache_free(&c);
    free(img.data);
    txt_layout_free(&l);
}

static void test_draw_errors(void) {
    txt_layout l;
    CHECK_EQ(sample(&l, SAMPLE, 13, 200), TXT_OK);
    gfx_image img = t_image(200, 100, GFX_XRGB8888);
    gfx_canvas cv;
    gfx_canvas_init(&cv, &img, &t_al);
    txt_cache c;
    txt_cache_init(&c, &t_al, 1000);
    uint64_t before = t_hash(&img);
    CHECK_EQ(txt_layout_draw(&l, &c, &cv, 0, 0, PALETTE, 2), TXT_EINVAL); /* colour 2 is used */
    CHECK_EQ(txt_layout_draw(&l, &c, &cv, 0, 0, NULL, 3), TXT_EINVAL);
    CHECK_EQ(txt_layout_draw(&l, NULL, &cv, 0, 0, PALETTE, 3), TXT_EINVAL);
    CHECK_EQ(txt_layout_draw(NULL, &c, &cv, 0, 0, PALETTE, 3), TXT_EINVAL);
    CHECK_EQ(txt_layout_draw(&l, &c, NULL, 0, 0, PALETTE, 3), TXT_EINVAL);
    CHECK_EQ(t_hash(&img), before);
    txt_cache_free(&c);
    gfx_canvas_free(&cv);
    /* every refused allocation: an error or a whole picture, nothing left */
    for (int n = 0; n < 40; n++) {
        txt_cache d;
        gfx_allocator a = { t_alloc_budget, t_free_count, NULL };
        t_budget = n;
        t_live = 0;
        int e = txt_cache_init(&d, &a, 1u << 16);
        int made = n - t_budget;
        if (e) {
            CHECK_EQ(e, TXT_ENOMEM);
            CHECK_EQ(t_live, -made);
            continue;
        }
        gfx_canvas_init(&cv, &img, &t_al);
        e = txt_layout_draw(&l, &d, &cv, 0, 0, PALETTE, 3);
        CHECK(e == TXT_OK || e == TXT_ENOMEM);
        gfx_canvas_free(&cv);
        made = n - t_budget;
        txt_cache_free(&d);
        CHECK_EQ(t_live, -made);
    }
    free(img.data);
    txt_layout_free(&l);
}

int main(void) {
    fonts();
    t_rng = 0x6C7F5A11u;
    test_cache_basics();
    test_cache_shared_buckets();
    test_cache_quarter_in_one_bucket();
    test_broken_glyph();
    test_font_ids();
    test_variation_steps();
    test_heavy_outlines();
    test_piece_points();
    test_cache_limit_edges();
    test_cache_model();
    test_against_outlines();
    test_clip();
    test_partial_redraws();
    test_partial_redraws_big();
    test_goldens();
    test_big();
    test_area();
    test_draw_errors();
    CHECK_DONE("test_text_draw");
}
