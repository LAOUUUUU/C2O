/* c2o-gfx: the coverage rasteriser. Exact coverage for pixel-aligned
 * shapes, areas for random polygons, fill rules, clipping, huge and
 * broken coordinates, determinism, and a 300,000-path fuzz. Our own code. */
#include "gfx_test.h"
#include "gfx_internal.h"

enum { MAXW = 256 };
static uint16_t covbuf[MAXW * MAXW];
static int cw, ch, spans_outside;
static gfx_irect cur_clip;

static void collect(void *ctx, int32_t y, int32_t x, int32_t n, const uint16_t *cov) {
    (void)ctx;
    if (y < cur_clip.y || y >= cur_clip.y + cur_clip.h || x < cur_clip.x || x + n > cur_clip.x + cur_clip.w) {
        spans_outside++;
        return;
    }
    for (int32_t i = 0; i < n; i++) covbuf[y * cw + x + i] = cov[i];
}

/* Render a path's coverage into covbuf (w x h, clip inside it). */
static int render(const gfx_path *p, gfx_matrix m, enum gfx_fill_rule rule, int w, int h, gfx_irect clip) {
    static int64_t acc[(MAXW + 2) * GFX_BAND];
    static uint16_t cov[MAXW];
    cw = w; ch = h; cur_clip = clip;
    memset(covbuf, 0, sizeof covbuf);
    gfx_raster r;
    gfx_raster_init(&r, &t_al, clip);
    gfx_raster_add_path(&r, p, m);
    int e = gfx_raster_sweep(&r, rule, acc, cov, collect, NULL);
    gfx_raster_free(&r);
    return e;
}
static gfx_irect full(int w, int h) { return (gfx_irect){ 0, 0, w, h }; }

static double sum_cov(int w, int h) {
    double s = 0;
    for (int i = 0; i < w * h; i++) s += covbuf[i];
    return s / 65535.0;
}

static void test_aligned(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_rect(&p, 2, 3, 5, 5);
    CHECK_EQ(render(&p, gfx_matrix_identity(), GFX_NONZERO, 10, 10, full(10, 10)), GFX_OK);
    int bad = 0;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++) {
            int in = x >= 2 && x < 7 && y >= 3 && y < 8;
            if (covbuf[y * 10 + x] != (in ? 65535 : 0)) bad++;
        }
    CHECK_EQ(bad, 0);
    CHECK_EQ(spans_outside, 0);
    /* half-pixel edges: half coverage */
    gfx_path_reset(&p);
    gfx_path_rect(&p, 2.5f, 3, 4, 2);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 10, 10, full(10, 10));
    CHECK(abs((int)covbuf[3 * 10 + 2] - 32768) <= 1);
    CHECK(abs((int)covbuf[3 * 10 + 6] - 32768) <= 1);
    CHECK_EQ(covbuf[3 * 10 + 4], 65535);
    /* the same rect drawn the other way round: same coverage */
    gfx_path_reset(&p);
    gfx_path_move_to(&p, 2, 3); gfx_path_line_to(&p, 2, 8); gfx_path_line_to(&p, 7, 8); gfx_path_line_to(&p, 7, 3);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 10, 10, full(10, 10));
    CHECK_EQ(covbuf[5 * 10 + 4], 65535);
    CHECK_EQ(covbuf[5 * 10 + 7], 0);
    gfx_path_free(&p);
}

static double tri_area(double ax, double ay, double bx, double by, double cx, double cy) {
    return fabs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay)) / 2;
}

static void test_areas(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    double worst = 0;
    for (int i = 0; i < 2000; i++) {
        double x[3], y[3];
        for (int k = 0; k < 3; k++) { x[k] = t_range(1, 63); y[k] = t_range(1, 63); }
        gfx_path_reset(&p);
        gfx_path_move_to(&p, (float)x[0], (float)y[0]);
        gfx_path_line_to(&p, (float)x[1], (float)y[1]);
        gfx_path_line_to(&p, (float)x[2], (float)y[2]);
        render(&p, gfx_matrix_identity(), GFX_NONZERO, 64, 64, full(64, 64));
        /* the reference snaps y as the rasteriser does (1/256 pixel) */
        double sy[3];
        for (int k = 0; k < 3; k++) sy[k] = floor((double)(float)y[k] * 256 + 0.5) / 256;
        double e = fabs(sum_cov(64, 64) - tri_area((float)x[0], sy[0], (float)x[1], sy[1], (float)x[2], sy[2]));
        if (e > worst) worst = e;
    }
    CHECK_NEAR(worst, 0, 5e-3); /* only per-cell rounding (1/65536) left */
    /* a circle */
    gfx_path_reset(&p);
    gfx_path_ellipse(&p, 50, 50, 30, 30);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 100, 100, full(100, 100));
    CHECK_NEAR(sum_cov(100, 100) / (3.14159265358979 * 900), 1, 0.002);
    /* mirror symmetric */
    int asym = 0;
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 50; x++)
            if (abs((int)covbuf[y * 100 + x] - (int)covbuf[y * 100 + 99 - x]) > 64) asym++;
    CHECK_EQ(asym, 0);
    gfx_path_free(&p);
}

static void square(gfx_path *p, float x, float y, float s, int ccw) {
    gfx_path_move_to(p, x, y);
    if (ccw) { gfx_path_line_to(p, x, y + s); gfx_path_line_to(p, x + s, y + s); gfx_path_line_to(p, x + s, y); }
    else { gfx_path_line_to(p, x + s, y); gfx_path_line_to(p, x + s, y + s); gfx_path_line_to(p, x, y + s); }
    gfx_path_close(p);
}

static void test_rules(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    square(&p, 2, 2, 10, 0);
    square(&p, 6, 6, 10, 0);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 20, 20, full(20, 20));
    CHECK_EQ(covbuf[8 * 20 + 8], 65535);  /* overlap: winding 2 */
    render(&p, gfx_matrix_identity(), GFX_EVENODD, 20, 20, full(20, 20));
    CHECK_EQ(covbuf[8 * 20 + 8], 0);
    CHECK_EQ(covbuf[3 * 20 + 3], 65535);
    /* a reversed inner square is a hole under nonzero */
    gfx_path_reset(&p);
    square(&p, 2, 2, 16, 0);
    square(&p, 6, 6, 8, 1);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 20, 20, full(20, 20));
    CHECK_EQ(covbuf[10 * 20 + 10], 0);
    CHECK_EQ(covbuf[3 * 20 + 3], 65535);
    /* a five-pointed star: centre filled (nonzero), empty (even-odd) */
    gfx_path_reset(&p);
    for (int k = 0; k < 5; k++) {
        double a = -1.5707963 + k * 4 * 3.14159265358979 / 5;
        float x = (float)(50 + 45 * cos(a)), y = (float)(50 + 45 * sin(a));
        if (k == 0) gfx_path_move_to(&p, x, y); else gfx_path_line_to(&p, x, y);
    }
    gfx_path_close(&p);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 100, 100, full(100, 100));
    CHECK_EQ(covbuf[50 * 100 + 50], 65535);
    render(&p, gfx_matrix_identity(), GFX_EVENODD, 100, 100, full(100, 100));
    CHECK_EQ(covbuf[50 * 100 + 50], 0);
    gfx_path_free(&p);
}

static void test_clip_and_extremes(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    /* only the clip is reported */
    gfx_path_ellipse(&p, 30, 30, 25, 25);
    gfx_irect clip = { 10, 12, 17, 9 };
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 64, 64, clip);
    CHECK_EQ(spans_outside, 0);
    int outside = 0;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            if (covbuf[y * 64 + x] && (x < 10 || x >= 27 || y < 12 || y >= 21)) outside++;
    CHECK_EQ(outside, 0);
    CHECK_EQ(covbuf[15 * 64 + 20], 65535);
    /* a huge triangle around the whole canvas */
    gfx_path_reset(&p);
    gfx_path_move_to(&p, -1e9f, -1e9f);
    gfx_path_line_to(&p, 3e9f, -1e9f);
    gfx_path_line_to(&p, -1e9f, 3e9f);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 32, 32, full(32, 32));
    int notfull = 0;
    for (int i = 0; i < 32 * 32; i++) if (covbuf[i] != 65535) notfull++;
    CHECK_EQ(notfull, 0);
    /* a thin sliver crossing from far left to far right */
    gfx_path_reset(&p);
    gfx_path_move_to(&p, -1e7f, 10);
    gfx_path_line_to(&p, 1e7f, 10);
    gfx_path_line_to(&p, 1e7f, 12);
    gfx_path_line_to(&p, -1e7f, 12);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 32, 32, full(32, 32));
    CHECK_EQ(covbuf[10 * 32 + 16], 65535);
    CHECK_EQ(covbuf[12 * 32 + 16], 0);
    /* lines with non-finite ends are dropped, nothing breaks */
    gfx_raster r;
    gfx_raster_init(&r, &t_al, full(16, 16));
    gfx_raster_line(&r, NAN, 0, 5, 5);
    gfx_raster_line(&r, 0, INFINITY, 5, 5);
    CHECK_EQ(r.n, 0);
    gfx_raster_free(&r);
    /* an empty path: no spans */
    gfx_path_reset(&p);
    CHECK_EQ(render(&p, gfx_matrix_identity(), GFX_NONZERO, 16, 16, full(16, 16)), GFX_OK);
    CHECK(sum_cov(16, 16) == 0);
    /* a scaled and rotated path */
    gfx_path_reset(&p);
    gfx_path_rect(&p, -1, -1, 2, 2);
    gfx_matrix m = gfx_matrix_mul(gfx_matrix_mul(gfx_matrix_rotate(0.785398f), gfx_matrix_scale(10, 10)), gfx_matrix_translate(32, 32));
    render(&p, m, GFX_NONZERO, 64, 64, full(64, 64));
    CHECK_NEAR(sum_cov(64, 64), 400, 0.05);
    gfx_path_free(&p);
}

static void test_shift_and_determinism(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, 4.3f, 5.7f, 30, 20, 8, 0.6f);
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 64, 64, full(64, 64));
    static uint16_t a[64 * 64];
    memcpy(a, covbuf, sizeof a);
    render(&p, gfx_matrix_translate(7, 11), GFX_NONZERO, 64, 64, full(64, 64));
    int bad = 0;
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 40; x++)
            if (covbuf[(y + 11) * 64 + x + 7] != a[y * 64 + x]) bad++;
    CHECK_EQ(bad, 0); /* an integer shift moves the pixels, nothing else */
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 64, 64, full(64, 64));
    CHECK(memcmp(a, covbuf, sizeof a) == 0);
    gfx_path_free(&p);
}

static void test_alloc_failure(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_ellipse(&p, 20, 20, 10, 10);
    gfx_raster r;
    t_budget = 0;
    gfx_raster_init(&r, &t_al_budget, full(32, 32));
    gfx_raster_add_path(&r, &p, gfx_matrix_identity());
    CHECK_EQ(r.error, GFX_ENOMEM);
    static int64_t acc[(MAXW + 2) * GFX_BAND];
    static uint16_t cov[MAXW];
    CHECK_EQ(gfx_raster_sweep(&r, GFX_NONZERO, acc, cov, collect, NULL), GFX_ENOMEM);
    gfx_raster_free(&r);
    gfx_path_free(&p);
}

/* A path written straight into the struct (no leading move, no close):
 * the rasteriser must still close every subpath, so no row leaks coverage. */
static void test_raw_path(void) {
    gfx_point pts[4] = { { 10, 2 }, { 10, 10 }, { 2, 10 }, { 2, 2 } };
    uint8_t verbs[4] = { GFX_LINE, GFX_LINE, GFX_LINE, GFX_LINE };
    gfx_path p = { 0 };
    p.pts = pts; p.verbs = verbs; p.npts = 4; p.nverbs = 4;
    p.al = t_al;
    render(&p, gfx_matrix_identity(), GFX_NONZERO, 16, 16, full(16, 16));
    CHECK_EQ(covbuf[5 * 16 + 14], 0); /* right of the shape: nothing */
    CHECK_EQ(covbuf[1 * 16 + 4], 65535); /* the wedge only the closing edge bounds is filled */
    CHECK_EQ(covbuf[5 * 16 + 5], 65535);
    /* inconsistent counts are refused */
    p.npts = 2;
    CHECK_EQ(render(&p, gfx_matrix_identity(), GFX_NONZERO, 16, 16, full(16, 16)), GFX_EINVAL);
    p.npts = 4; p.pts = NULL;
    CHECK_EQ(render(&p, gfx_matrix_identity(), GFX_NONZERO, 16, 16, full(16, 16)), GFX_EINVAL);
}

/* A draw too expensive to do is refused up front, quickly. */
static void test_work_limit(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    for (int i = 0; i < 100000; i++) {
        gfx_path_move_to(&p, 0, (float)(i % 200));
        gfx_path_line_to(&p, 4000, (float)((i * 7) % 200));
        gfx_path_line_to(&p, 0, (float)((i * 3) % 200 + 1));
    }
    static int64_t acc[(4096 + 2) * GFX_BAND];
    static uint16_t cov[4096];
    gfx_raster r;
    gfx_raster_init(&r, &t_al, (gfx_irect){ 0, 0, 4096, 200 });
    gfx_raster_add_path(&r, &p, gfx_matrix_identity());
    cw = 0;
    CHECK_EQ(gfx_raster_sweep(&r, GFX_NONZERO, acc, cov, collect, NULL), GFX_ELIMIT);
    gfx_raster_free(&r);
    gfx_path_free(&p);
}

/* 300,000 random paths: no crash, no read outside, coverage in range. */
static void test_fuzz(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    int bad = 0;
    for (int it = 0; it < 300000; it++) {
        gfx_path_reset(&p);
        int nv = (int)(t_rand64() % 12);
        double span = (t_rand64() & 15) == 0 ? 1e8 : 40;
        for (int v = 0; v < nv; v++) {
            float c[6];
            for (int k = 0; k < 6; k++) c[k] = (float)t_range(-span / 2, span);
            if ((t_rand64() & 255) == 0) c[t_rand64() % 6] = (t_rand64() & 1) ? NAN : INFINITY;
            switch (t_rand64() % 6) {
            case 0: gfx_path_move_to(&p, c[0], c[1]); break;
            case 1: case 2: gfx_path_line_to(&p, c[0], c[1]); break;
            case 3: gfx_path_quad_to(&p, c[0], c[1], c[2], c[3]); break;
            case 4: gfx_path_cubic_to(&p, c[0], c[1], c[2], c[3], c[4], c[5]); break;
            default: gfx_path_close(&p); break;
            }
        }
        gfx_matrix m = gfx_matrix_identity();
        if (t_rand64() & 1) {
            m.a = (float)t_range(-3, 3); m.b = (float)t_range(-3, 3);
            m.c = (float)t_range(-3, 3); m.d = (float)t_range(-3, 3);
            m.e = (float)t_range(-20, 40); m.f = (float)t_range(-20, 40);
        }
        int w = 1 + (int)(t_rand64() % 24), h = 1 + (int)(t_rand64() % 24);
        gfx_irect clip = { (int)(t_rand64() % 4), (int)(t_rand64() % 4), w, h };
        int e = render(&p, m, (t_rand64() & 1) ? GFX_EVENODD : GFX_NONZERO, 28, 28, clip);
        if (e != GFX_OK && e != GFX_EINVAL && e != GFX_ELIMIT && e != GFX_ENOMEM) bad++;
        if (spans_outside) bad++;
    }
    CHECK_EQ(bad, 0);
    gfx_path_free(&p);
}

int main(void) {
    test_aligned();
    test_areas();
    test_rules();
    test_clip_and_extremes();
    test_shift_and_determinism();
    test_alloc_failure();
    test_raw_path();
    test_work_limit();
    test_fuzz();
    CHECK_DONE("test_gfx_raster");
}
