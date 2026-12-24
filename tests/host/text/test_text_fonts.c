/* c2o-text against real variable fonts, which aren't in the repository:
 *
 *   make test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]
 *
 * FONT_DIR holds inter/InterVariable.ttf and
 * jetbrains/JetBrainsMono[wght].ttf. STATIC_DIR, if given, holds the static
 * JetBrains Mono fonts (JetBrainsMono-Thin.ttf and so on): instances of the
 * variable font must have their advances, and outlines close to theirs.
 *
 * Shaping: kerning, figures, ligatures and accents, with the steps used and
 * the time taken. The exact kerning values and accent places are Inter 4.1's,
 * read from its tables by a separate script.
 * Our own code; the fonts are only read. */
#include "gfx_test.h"
#include "internal.h"
#include "layout.h"
#include <time.h>

typedef struct { uint8_t *d; size_t n; txt_font f; } font;

static int load(font *t, const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", name); check_failures++; return 0; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    t->d = malloc((size_t)n);
    t->n = fread(t->d, 1, (size_t)n, f);
    fclose(f);
    int e = txt_font_open(&t->f, t->d, t->n, 0);
    CHECK_EQ(e, TXT_OK);
    return !e;
}

static int same_path(const gfx_path *a, const gfx_path *b) {
    return a->npts == b->npts && a->nverbs == b->nverbs && !memcmp(a->verbs, b->verbs, a->nverbs) &&
           !memcmp(a->pts, b->pts, a->npts * sizeof *a->pts);
}

/* A composite that takes a component's metrics (USE_MY_METRICS). */
static int takes_metrics(const txt_font *f, uint32_t glyph) {
    const uint8_t *loca = f->data + f->loca.off;
    uint32_t a = f->long_loca ? u32(loca + 4 * (size_t)glyph) : 2 * u16(loca + 2 * (size_t)glyph);
    uint32_t b = f->long_loca ? u32(loca + 4 * (size_t)glyph + 4) : 2 * u16(loca + 2 * (size_t)glyph + 2);
    const uint8_t *g = f->data + f->glyf.off + a;
    if (b == a || s16(g) >= 0) return 0;
    uint32_t flags;
    for (const uint8_t *p = g + 10;; p += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0)) {
        flags = u16(p);
        if (flags & 0x200) return 1;
        if (!(flags & 0x20)) return 0;
    }
}

/* Every glyph at the default, the corners of the axes and between: it draws,
 * and HVAR's advance agrees with gvar's phantom points to the unit of
 * rounding. A composite with USE_MY_METRICS is counted apart: without HVAR
 * the component's points decide, and a font's HVAR may say otherwise
 * (Inter 4.1 does, for two glyphs). */
static void sweep(const char *dir, const char *name) {
    font t;
    if (!load(&t, dir, name)) return;
    int axes = txt_axis_count(&t.f);
    CHECK(axes >= 1 && axes <= 4);
    txt_axis a[4];
    printf("%s: %u glyphs,", name, t.f.num_glyphs);
    for (int i = 0; i < axes; i++) {
        CHECK_EQ(txt_axis_info(&t.f, (uint32_t)i, &a[i]), TXT_OK);
        printf(" %c%c%c%c %g..%g..%g", (char)(a[i].tag >> 24), (char)(a[i].tag >> 16), (char)(a[i].tag >> 8),
               (char)a[i].tag, (double)a[i].min, (double)a[i].def, (double)a[i].max);
    }
    printf("\n");
    txt_font no_hvar = t.f;
    no_hvar.hvar.len = 0;
    gfx_path p, q;
    gfx_path_init(&p, &t_al);
    gfx_path_init(&q, &t_al);
    int places = 1;
    for (int i = 0; i < axes; i++) places *= 4;
    long drawn = 0, errors = 0, differ = 0, borrowed = 0;
    int worst = 0, worst_borrowed = 0;
    for (int k = 0; k < places; k++) {
        txt_instance in;
        txt_instance_init(&in, &t.f);
        for (int i = 0, r = k; i < axes; i++, r /= 4) {
            float v[4] = { a[i].def, a[i].min, a[i].max, a[i].min + (a[i].max - a[i].min) * 0.7f };
            CHECK_EQ(txt_instance_set(&in, &t.f, a[i].tag, v[r % 4]), TXT_OK);
        }
        for (uint32_t g = 0; g < t.f.num_glyphs; g++) {
            gfx_path_reset(&p);
            int e = txt_glyph_outline_at(&t.f, &in, g, 1, 0, 0, &p);
            if (e) errors++;
            else drawn++;
            if (!k) { /* the default instance: the same bits as without one */
                gfx_path_reset(&q);
                CHECK_EQ(txt_glyph_outline(&t.f, g, 1, 0, 0, &q), e);
                CHECK(same_path(&p, &q));
                CHECK_EQ(txt_advance_at(&t.f, &in, g), txt_advance(&t.f, g));
            }
            int d = abs((int)txt_advance_at(&t.f, &in, g) - (int)txt_advance_at(&no_hvar, &in, g));
            if (d > 1 && takes_metrics(&t.f, g)) {
                borrowed++;
                if (d > worst_borrowed) worst_borrowed = d;
                continue;
            }
            if (d) differ++;
            if (d > worst) worst = d;
        }
    }
    printf("  %d places, %ld outlines, %ld errors; HVAR and phantom-point advances differ in %ld, by at most %d\n"
           "  composites with USE_MY_METRICS whose HVAR disagrees: %ld, by at most %d\n",
           places, drawn, errors, differ, worst, borrowed, worst_borrowed);
    CHECK_EQ(errors, 0);
    CHECK(worst <= 1);
    gfx_path_free(&p);
    gfx_path_free(&q);
    free(t.d);
}

/* ---- against the static fonts ---- */

/* How thick the area is where two fillings differ, at one pixel per font
 * unit: the number of times its pixels can be peeled before none is left.
 * 0: no pixel differs by half or more. */
static int thickness(const gfx_path *a, const gfx_path *b) {
    float x0 = 0, y0 = 0, x1 = 1, y1 = 1;
    for (int k = 0; k < 2; k++) {
        const gfx_path *p = k ? b : a;
        for (uint32_t i = 0; i < p->npts; i++) {
            if (p->pts[i].x < x0) x0 = p->pts[i].x;
            if (p->pts[i].y < y0) y0 = p->pts[i].y;
            if (p->pts[i].x > x1) x1 = p->pts[i].x;
            if (p->pts[i].y > y1) y1 = p->pts[i].y;
        }
    }
    int w = (int)(x1 - x0) + 4, h = (int)(y1 - y0) + 4;
    gfx_image im[2];
    for (int k = 0; k < 2; k++) {
        const gfx_path *p = k ? b : a;
        im[k] = t_image(w, h, GFX_A8);
        gfx_canvas cv;
        CHECK_EQ(gfx_canvas_init(&cv, &im[k], &t_al), GFX_OK);
        gfx_path moved;
        gfx_path_init(&moved, &t_al);
        uint32_t at = 0;
        float dx = 2 - x0, dy = 2 - y0;
        for (uint32_t v = 0; v < p->nverbs; v++) {
            const gfx_point *q = p->pts + at;
            if (p->verbs[v] == GFX_MOVE) { gfx_path_move_to(&moved, q->x + dx, q->y + dy); at++; }
            else if (p->verbs[v] == GFX_LINE) { gfx_path_line_to(&moved, q->x + dx, q->y + dy); at++; }
            else if (p->verbs[v] == GFX_QUAD) {
                gfx_path_quad_to(&moved, q[0].x + dx, q[0].y + dy, q[1].x + dx, q[1].y + dy);
                at += 2;
            } else gfx_path_close(&moved);
        }
        gfx_paint white = gfx_paint_solid(gfx_color_from_argb(0xFFFFFFFF));
        gfx_fill_path(&cv, &moved, GFX_NONZERO, &white, GFX_BLEND_SRC_OVER);
        gfx_path_free(&moved);
        gfx_canvas_free(&cv);
    }
    uint8_t *m = calloc((size_t)w * (size_t)h, 1), *n = calloc((size_t)w * (size_t)h, 1);
    long left = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int d = abs(im[0].data[y * im[0].stride + x] - im[1].data[y * im[1].stride + x]);
            m[y * w + x] = d >= 128;
            left += d >= 128;
        }
    int rounds = 0;
    while (left) {
        rounds++;
        left = 0;
        memset(n, 0, (size_t)w * (size_t)h);
        for (int y = 1; y < h - 1; y++)
            for (int x = 1; x < w - 1; x++) {
                int i = y * w + x;
                n[i] = m[i] && m[i - 1] && m[i + 1] && m[i - w] && m[i + w];
                left += n[i];
            }
        memcpy(m, n, (size_t)w * (size_t)h);
    }
    free(m);
    free(n);
    free(im[0].data);
    free(im[1].data);
    return rounds;
}

static void compare(const char *dir, const char *statics) {
    static const struct { const char *name; float weight; } w[] = {
        { "Thin", 100 }, { "ExtraLight", 200 }, { "Light", 300 }, { "Regular", 400 },
        { "Medium", 500 }, { "SemiBold", 600 }, { "Bold", 700 }, { "ExtraBold", 800 },
    };
    font v;
    if (!load(&v, dir, "jetbrains/JetBrainsMono[wght].ttf")) return;
    gfx_path p, q;
    gfx_path_init(&p, &t_al);
    gfx_path_init(&q, &t_al);
    for (int k = 0; k < 8; k++) {
        char name[128];
        snprintf(name, sizeof name, "JetBrainsMono-%s.ttf", w[k].name);
        font s;
        if (!load(&s, statics, name)) continue;
        txt_instance in;
        txt_instance_init(&in, &v.f);
        CHECK_EQ(txt_instance_set(&in, &v.f, TXT_TAG('w', 'g', 'h', 't'), w[k].weight), TXT_OK);
        long mapped = 0, advances = 0, alike = 0, other = 0, thick = 0, off = 0;
        double worst = 0;
        int worst_thick = 0;
        uint32_t worst_at = 0, thick_at = 0;
        /* each glyph once, by the first character that shows it */
        static uint8_t seen[65536];
        memset(seen, 0, sizeof seen);
        for (uint32_t c = 0; c <= 0x10ffff; c++) {
            uint32_t a = txt_glyph_index(&s.f, c), b = txt_glyph_index(&v.f, c);
            if (!a) continue;
            if (!b) { off++; continue; }
            if (seen[a]) continue;
            seen[a] = 1;
            mapped++;
            if (txt_advance(&s.f, a) != txt_advance_at(&v.f, &in, b)) advances++;
            gfx_path_reset(&p);
            gfx_path_reset(&q);
            CHECK_EQ(txt_glyph_outline(&s.f, a, 1, 0, 0, &p), TXT_OK);
            CHECK_EQ(txt_glyph_outline_at(&v.f, &in, b, 1, 0, 0, &q), TXT_OK);
            if (p.npts == q.npts && p.nverbs == q.nverbs && !memcmp(p.verbs, q.verbs, p.nverbs)) {
                double most = 0;
                for (uint32_t i = 0; i < p.npts; i++) {
                    double d = hypot((double)p.pts[i].x - q.pts[i].x, (double)p.pts[i].y - q.pts[i].y);
                    if (d > most) most = d;
                }
                /* same shape of path is not enough: the points may be in another order */
                if (most <= 4) {
                    alike++;
                    if (most > worst) { worst = most; worst_at = c; }
                    continue;
                }
            }
            other++;
            int t = thickness(&p, &q);
            if (t > 1) thick++;
            if (t > worst_thick) { worst_thick = t; thick_at = c; }
        }
        printf("  %-10s %4ld glyphs by character (%ld not in the variable font): advances differ %ld; "
               "%ld point for point, at most %.3f units (U+%04X); %ld with other points, filled at "
               "1 px/unit: %ld differ more than a hairline, thickest %d (U+%04X)\n",
               w[k].name, mapped, off, advances, alike, worst, worst_at, other, thick, worst_thick, thick_at);
        CHECK_EQ(advances, 0);
        CHECK(worst_thick <= 2);
        free(s.d);
    }
    gfx_path_free(&p);
    gfx_path_free(&q);
    free(v.d);
}

/* ---- shaping ---- */

#define ROOM 8192
static txt_glyph GL[ROOM];
static size_t NGL;

static uint64_t shape(const txt_font *f, const txt_instance *in, const char *tag, const char *text, size_t len) {
    static txt_plan plan;
    txt_feature ft = { 0, 1 };
    if (tag) ft.tag = TXT_TAG(tag[0], tag[1], tag[2], tag[3]);
    CHECK_EQ(txt_plan_init(&plan, f, in, TXT_TAG('l', 'a', 't', 'n'), 0, TXT_LTR, &ft, tag != NULL), TXT_OK);
    uint64_t steps = 0;
    CHECK_EQ(txt_shape_run(&plan, text, len, GL, ROOM, &NGL, NULL, &steps), TXT_OK);
    return steps;
}

static void row(const txt_font *f, const txt_instance *in, const char *tag, const char *label, const char *text) {
    shape(f, in, tag, text, strlen(text));
    printf("  %-22s", label);
    for (size_t i = 0; i < NGL; i++) {
        printf(" %u:%g", GL[i].glyph, GL[i].x_advance / 64.0);
        if (GL[i].x_offset || GL[i].y_offset) printf("<%g,%g>", GL[i].x_offset / 64.0, GL[i].y_offset / 64.0);
    }
    printf("\n");
}

/* The outlines of a shaped text, at one pixel per font unit. */
static void draw(const txt_font *f, const txt_instance *in, const char *text, gfx_path *p) {
    shape(f, in, NULL, text, strlen(text));
    gfx_path_reset(p);
    int32_t pen = 0;
    for (size_t i = 0; i < NGL; i++) {
        CHECK_EQ(txt_glyph_outline_at(f, in, GL[i].glyph, 1, (float)(pen + GL[i].x_offset) / 64.0f,
                                      (float)-GL[i].y_offset / 64.0f, p), TXT_OK);
        pen += GL[i].x_advance;
    }
}

/* A letter and combining accents against the precomposed character. thickest:
 * -1 where the font draws the precomposed one another way. */
static void alike(const txt_font *f, const txt_instance *in, const char *label, const char *apart,
                  const char *whole, int thickest) {
    gfx_path p, q;
    gfx_path_init(&p, &t_al);
    gfx_path_init(&q, &t_al);
    draw(f, in, apart, &p);
    size_t glyphs = NGL;
    int32_t wide = 0;
    for (size_t i = 0; i < NGL; i++) wide += GL[i].x_advance;
    draw(f, in, whole, &q);
    int thick = thickness(&p, &q);
    printf("  %-22s %zu glyph(s), advance %g against %g, difference %d pixels thick\n", label, glyphs,
           wide / 64.0, GL[0].x_advance / 64.0, thick);
    CHECK_EQ(wide, GL[0].x_advance);
    if (thickest >= 0) CHECK(thick <= thickest);
    gfx_path_free(&p);
    gfx_path_free(&q);
}

/* Both ligature glyphs differ from the characters' own, at their width. */
static void changes(const txt_font *f, const char *text) {
    shape(f, NULL, NULL, text, strlen(text));
    CHECK_EQ(NGL, strlen(text));
    for (size_t i = 0; i < NGL; i++) {
        CHECK(GL[i].glyph != txt_glyph_index(f, (uint8_t)text[i]));
        CHECK_EQ(GL[i].x_advance, 600 * 64);
    }
}

static void digits(const txt_font *f, const char *tag, int want_equal) {
    shape(f, NULL, tag, "0123456789", 10);
    CHECK_EQ(NGL, 10);
    int equal = 1;
    for (size_t i = 1; i < NGL; i++) equal &= GL[i].x_advance == GL[0].x_advance;
    CHECK_EQ(equal, want_equal);
}

static void cost(const txt_font *f, const txt_instance *in) {
    static const char *const s = "The quick (brown) fox != jumps -> over the lazy dog. www.AVATAR.To "
                                 "0123 e\xcc\x81 \xce\x91\xce\xb2 \xd0\x93\xd0\xb0 ";
    static char big[4096];
    size_t len = 0, l = strlen(s);
    while (len + l < 3000) {
        memcpy(big + len, s, l);
        len += l;
    }
    uint64_t steps = 0;
    clock_t t = clock();
    for (int i = 0; i < 20; i++) steps = shape(f, in, NULL, big, len);
    double us = (double)(clock() - t) * 1e6 / CLOCKS_PER_SEC / 20;
    printf("  %zu bytes: %zu glyphs, %.0f steps a byte (of %u a character), %.0f us with sanitizers on\n", len,
           NGL, (double)steps / (double)len, TXT_WORK_PER_CHAR, us);
    CHECK(steps / len < TXT_WORK_PER_CHAR / 4);
}

static void shaping(const char *dir) {
    font inter, mono;
    if (!load(&inter, dir, "inter/InterVariable.ttf") || !load(&mono, dir, "jetbrains/JetBrainsMono[wght].ttf"))
        return;
    const txt_font *f = &inter.f;
    printf("shaping, Inter: glyph:advance<x,y>\n");
    static const char *const pairs[] = { "AV", "To", "Ty" };
    static const int kern[] = { -140, -160, -128 };
    for (int i = 0; i < 3; i++) {
        row(f, NULL, NULL, pairs[i], pairs[i]);
        CHECK_EQ(GL[0].x_advance, 64 * (txt_advance(f, txt_glyph_index(f, (uint8_t)pairs[i][0])) + kern[i]));
    }
    row(f, NULL, NULL, "0123456789", "0123456789");
    digits(f, NULL, 0);
    row(f, NULL, "tnum", "0123456789 tnum", "0123456789");
    digits(f, "tnum", 1);
    row(f, NULL, NULL, "->", "->");
    row(f, NULL, NULL, "e U+0301", "e\xcc\x81");
    row(f, NULL, NULL, "x U+0323 b", "x\xcc\xa3" "b");
    CHECK_EQ(GL[1].x_advance, 0); /* the font gives this mark 495; it is attached */
    static const char *const accents[][3] = {
        { "e U+0301", "e\xcc\x81", "\xc3\xa9" },
        { "E U+0301", "E\xcc\x81", "\xc3\x89" },
        { "i U+0301", "i\xcc\x81", "\xc3\xad" },
        { "a U+0323", "a\xcc\xa3", "\xe1\xba\xa1" },
        { "o U+0308", "o\xcc\x88", "\xc3\xb6" },
        { "e U+0302 U+0301", "e\xcc\x82\xcc\x81", "\xe1\xba\xbf" },
    };
    /* Vietnamese: the accents stack by the anchors; the precomposed glyph has
     * the acute beside the circumflex */
    for (size_t i = 0; i < 6; i++) alike(f, NULL, accents[i][0], accents[i][1], accents[i][2], i < 5 ? 0 : -1);
    shape(f, NULL, NULL, accents[5][1], strlen(accents[5][1]));
    CHECK_EQ(GL[1].x_offset, -838 * 64);
    CHECK_EQ(GL[1].y_offset, 440 * 64);
    static const float weights[] = { 100, 900 };
    static const int stack[][2] = { { -794, 445 }, { -924, 464 } }, av[] = { -140, -180 };
    for (int w = 0; w < 2; w++) {
        txt_instance in;
        txt_instance_init(&in, f);
        CHECK_EQ(txt_instance_set(&in, f, TXT_TAG('w', 'g', 'h', 't'), weights[w]), TXT_OK);
        printf(" at weight %g\n", (double)weights[w]);
        row(f, &in, NULL, "AV", "AV");
        CHECK_EQ(GL[0].x_advance, 64 * (txt_advance_at(f, &in, txt_glyph_index(f, 'A')) + av[w]));
        row(f, &in, NULL, "e U+0302 U+0301", "e\xcc\x82\xcc\x81");
        CHECK_EQ(GL[1].x_offset, stack[w][0] * 64);
        CHECK_EQ(GL[1].y_offset, stack[w][1] * 64);
    }
    cost(f, NULL);
    /* a varied instance also pays for its variation data: the advances stay
     * the font's to the end of a long run */
    txt_instance bold;
    txt_instance_init(&bold, f);
    CHECK_EQ(txt_instance_set(&bold, f, TXT_TAG('w', 'g', 'h', 't'), 900), TXT_OK);
    cost(f, &bold);
    CHECK_EQ(GL[NGL - 1].x_advance, 64 * txt_advance_at(f, &bold, GL[NGL - 1].glyph));

    f = &mono.f;
    printf("shaping, JetBrains Mono\n");
    static const char *const codes[] = { "!=", "=>", "->", "==", "<=", "::" };
    for (int i = 0; i < 6; i++) {
        row(f, NULL, NULL, codes[i], codes[i]);
        changes(f, codes[i]);
    }
    /* 2.304 has no ligature for these: no contextual lookup takes w */
    row(f, NULL, NULL, "www", "www");
    for (size_t i = 0; i < NGL; i++) CHECK_EQ(GL[i].glyph, txt_glyph_index(f, 'w'));
    row(f, NULL, NULL, "e U+0301", "e\xcc\x81");
    /* its precomposed accents are drawn a little apart from its marks */
    for (size_t i = 0; i < 6; i++) alike(f, NULL, accents[i][0], accents[i][1], accents[i][2], i < 5 ? 0 : -1);
    cost(f, NULL);
    free(inter.d);
    free(mono.d);
}

/* ---- layout and drawing (T6) ---- */

static const char *const PARAS[] = {
    "The quick brown fox jumps over the lazy dog. AVATAR To Ty: 0123456789, fi ffl -> != >=",
    "\xce\x9e\xce\xb5\xcf\x83\xce\xba\xce\xb5\xcf\x80\xce\xac\xce\xb6\xcf\x89 \xcf\x84\xce\xb7\xce\xbd \xcf\x88\xcf\x85\xcf\x87\xce\xbf\xcf\x86\xce\xb8\xcf\x8c\xcf\x81\xce\xb1",
    "\xd0\xa1\xd1\x8a\xd0\xb5\xd1\x88\xd1\x8c \xd0\xb6\xd0\xb5 \xd0\xb5\xd1\x89\xd1\x91 \xd1\x8d\xd1\x82\xd0\xb8\xd1\x85 \xd0\xbc\xd1\x8f\xd0\xb3\xd0\xba\xd0\xb8\xd1\x85 \xd0\xb1\xd1\x83\xd0\xbb\xd0\xbe\xd0\xba",
    "Cr\xc3\xa8me br\xc3\xbbl\xc3\xa9""e, Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t, e\xcc\x81 a\xcc\x88\xcc\x81 \xc5\x81\xc3\xb3""d\xc5\xba.",
    "Mixed \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d (world) 123 \xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 end",
};

static void layouts(const char *dir) {
    font inter, mono;
    if (!load(&inter, dir, "inter/InterVariable.ttf") || !load(&mono, dir, "jetbrains/JetBrainsMono[wght].ttf"))
        return;
    static const txt_font *fall[2];
    fall[0] = &mono.f;
    static const int sizes[] = { 9 * 64, 11 * 64, 13 * 64, 13 * 64 + 17, 18 * 64, 32 * 64 };
    static const uint32_t palette[] = { 0xFFECEFF4 };
    size_t lines = 0, queries = 0;
    txt_cache cache;
    CHECK_EQ(txt_cache_init(&cache, &t_al, 1u << 20), TXT_OK);
    gfx_image got = t_image(520, 400, GFX_RGBA16), ref = t_image(520, 400, GFX_RGBA16);
    for (size_t t = 0; t < sizeof PARAS / sizeof *PARAS; t++)
        for (size_t s = 0; s < sizeof sizes / sizeof *sizes; s++) {
            txt_style sty = { .font = t == 1 ? &mono.f : &inter.f, .size = (uint32_t)sizes[s],
                              .weight = (uint16_t)(s % 2 ? 600 : 0) };
            txt_paragraph p = { .text = PARAS[t], .len = strlen(PARAS[t]), .styles = &sty, .nstyles = 1,
                                .fallback = fall, .nfallback = 1, .direction = TXT_DIR_AUTO, .width = TXT_NO_WIDTH,
                                .wrap = 1 };
            txt_layout l;
            CHECK_EQ(txt_layout_make(&l, &p, &t_al), TXT_OK);
            CHECK_EQ(l.nlines, 1);
            /* what was measured fits: the same width again is one line */
            p.width = l.width;
            txt_layout m;
            CHECK_EQ(txt_layout_make(&m, &p, &t_al), TXT_OK);
            CHECK_EQ(m.nlines, 1);
            CHECK_EQ(m.width, l.width);
            txt_layout_free(&m);
            p.width = l.width - 1;
            CHECK_EQ(txt_layout_make(&m, &p, &t_al), TXT_OK);
            CHECK(m.nlines == 2);
            txt_layout_free(&m);
            for (int w = 60; w <= 500; w += 73) {
                p.width = TXT_PX(w);
                CHECK_EQ(txt_layout_make(&m, &p, &t_al), TXT_OK);
                lines += m.nlines;
                for (uint32_t i = 0; i < m.nlines; i++) {
                    CHECK(m.lines[i].width <= p.width); /* no cluster here is wider */
                    if (i) CHECK_EQ(m.lines[i].start, m.lines[i - 1].end);
                }
                /* every boundary's caret hits back to the same caret */
                for (uint32_t at = 0; at <= p.len; at++) {
                    if (at < p.len && !(m.graphemes[at / 8] >> (at % 8) & 1)) continue;
                    for (int up = 0; up < 2; up++) {
                        txt_caret c, d;
                        CHECK_EQ(txt_layout_caret(&m, (txt_position){ at, (uint8_t)up }, &c), TXT_OK);
                        txt_position q = txt_layout_hit(&m, c.x, c.top + c.height / 2);
                        CHECK_EQ(txt_layout_caret(&m, q, &d), TXT_OK);
                        CHECK(d.line == c.line && abs(d.x - c.x) <= 64); /* kerned boxes may overlap */
                        queries++;
                    }
                }
                txt_layout_free(&m);
            }
            /* cached masks against the outlines themselves */
            p.width = TXT_PX(500);
            CHECK_EQ(txt_layout_make(&m, &p, &t_al), TXT_OK);
            gfx_canvas a, b;
            gfx_canvas_init(&a, &got, &t_al);
            gfx_canvas_init(&b, &ref, &t_al);
            gfx_clear(&a, gfx_color_from_argb(0xFF000000));
            gfx_clear(&b, gfx_color_from_argb(0xFF000000));
            CHECK_EQ(txt_layout_draw(&m, &cache, &a, TXT_PX(3) + 7, TXT_PX(2), palette, 1), TXT_OK);
            gfx_path path;
            gfx_path_init(&path, &t_al);
            gfx_paint paint = gfx_paint_solid(gfx_color_from_argb(palette[0]));
            for (uint32_t r = 0; r < m.nruns; r++) {
                const txt_face *f = &m.faces[m.runs[r].face];
                for (uint32_t g = m.runs[r].first_glyph; g < m.runs[r].first_glyph + m.runs[r].nglyphs; g++) {
                    int32_t x = TXT_PX(3) + 7 + m.glyphs[g].x, y = TXT_PX(2) + m.glyphs[g].y;
                    gfx_path_reset(&path);
                    CHECK_EQ(txt_glyph_outline_at(f->font, &f->in, m.glyphs[g].glyph,
                                                  (float)f->size / 64.0f / (float)f->font->units_per_em,
                                                  (float)((x + 8) >> 4) / 4.0f, (float)((y + 32) >> 6), &path),
                             TXT_OK);
                    gfx_fill_path(&b, &path, GFX_NONZERO, &paint, GFX_BLEND_SRC_OVER);
                }
            }
            int most = 0;
            for (size_t i = 0; i < (size_t)got.stride * (size_t)got.height; i += 2) {
                uint16_t u, v;
                memcpy(&u, got.data + i, 2);
                memcpy(&v, ref.data + i, 2);
                if (abs((int)u - (int)v) > most) most = abs((int)u - (int)v);
            }
            CHECK(most <= 300);
            gfx_path_free(&path);
            gfx_canvas_free(&a);
            gfx_canvas_free(&b);
            txt_layout_free(&m);
            txt_layout_free(&l);
        }
    /* real fonts stay far inside a layout's steps, also a line a letter and
     * at a weight that isn't the default */
    static char many[20000];
    static const char unit[] = "Waffle -> To (AV) != 1/2, e\xcc\x81 ";
    for (size_t i = 0; i < sizeof many; i++) many[i] = unit[i % (sizeof unit - 1)];
    double most = 0;
    for (int which = 0; which < 2; which++)
        for (int width = 0; width <= 1; width++) {
            txt_style sty = { .font = which ? &mono.f : &inter.f, .size = TXT_PX(13), .weight = 600 };
            txt_paragraph p = { .text = many, .len = sizeof many, .styles = &sty, .nstyles = 1,
                                .width = width ? TXT_PX(300) : 0, .wrap = 1 };
            txt_layout m;
            CHECK_EQ(txt_layout_make(&m, &p, &t_al), TXT_OK);
            double used = (double)m.steps / (TXT_LAYOUT_STEPS_BASE + (double)TXT_LAYOUT_STEPS_PER_BYTE * sizeof many);
            if (used > most) most = used;
            txt_layout_free(&m);
        }
    printf("layout steps: at most %.0f%% of the budget\n", most * 100);
    CHECK(most < 0.4);
    printf("layout: %zu lines, %zu caret round trips, cache %llu hits %llu misses %zu bytes\n", lines, queries,
           (unsigned long long)cache.hits, (unsigned long long)cache.misses, cache.bytes);
    txt_cache_free(&cache);
    free(got.data);
    free(ref.data);
    free(inter.d);
    free(mono.d);
}

int main(int argc, char **argv) {
    if (argc < 2 || !*argv[1]) {
        fprintf(stderr, "usage: test_text_fonts FONT_DIR [STATIC_DIR]\n");
        return 2;
    }
    sweep(argv[1], "inter/InterVariable.ttf");
    sweep(argv[1], "jetbrains/JetBrainsMono[wght].ttf");
    shaping(argv[1]);
    layouts(argv[1]);
    if (argc > 2 && *argv[2]) compare(argv[1], argv[2]);
    CHECK_DONE("test_text_fonts");
}
