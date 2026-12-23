/* c2o-text against real variable fonts, which aren't in the repository:
 *
 *   make test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]
 *
 * FONT_DIR holds inter/InterVariable.ttf and
 * jetbrains/JetBrainsMono[wght].ttf. STATIC_DIR, if given, holds the static
 * JetBrains Mono fonts (JetBrainsMono-Thin.ttf and so on): instances of the
 * variable font must have their advances, and outlines close to theirs.
 * Our own code; the fonts are only read. */
#include "gfx_test.h"
#include "internal.h"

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

int main(int argc, char **argv) {
    if (argc < 2 || !*argv[1]) {
        fprintf(stderr, "usage: test_text_fonts FONT_DIR [STATIC_DIR]\n");
        return 2;
    }
    sweep(argv[1], "inter/InterVariable.ttf");
    sweep(argv[1], "jetbrains/JetBrainsMono[wght].ttf");
    if (argc > 2 && *argv[2]) compare(argv[1], argv[2]);
    CHECK_DONE("test_text_fonts");
}
