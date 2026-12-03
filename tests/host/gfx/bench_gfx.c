/* c2o-gfx single-thread speed table (G6's first deliverable). Our own code.
 * Built with -O2 and no sanitizers by `make -f mk/gfx.mk bench-gfx`.
 * Prints megapixels per second for each stage on one core, best of
 * several runs, as a Markdown table. Run it on a quiet machine. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "gfx.h"
#include "gfx_internal.h"
#include "gfx_glass.h"

static void *b_alloc(size_t n, void *u) { (void)u; return malloc(n); }
static void b_free(void *p, void *u) { (void)u; free(p); }
static const gfx_allocator b_al = { b_alloc, b_free, NULL };

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static gfx_image image(int w, int h, enum gfx_format f) {
    gfx_image im = { 0, w, h, w * gfx_bytes_per_pixel(f), f };
    im.data = calloc((size_t)im.stride * (size_t)h, 1);
    return im;
}

static volatile uint32_t sink;

typedef void (*bench_fn)(void *ctx);
/* Best time of `runs` calls of fn, each covering `px` pixels. */
static double mpx(bench_fn fn, void *ctx, double px, int runs) {
    fn(ctx); /* warm up */
    double best = 1e9;
    for (int r = 0; r < runs; r++) {
        double t0 = now();
        fn(ctx);
        double t = now() - t0;
        if (t < best) best = t;
    }
    return px / best / 1e6;
}

enum { W = 1920, H = 1080 };
static gfx_image argb, rgba16;
static uint16_t *row_a, *row_b, *cov;

static void b_load(void *c) { (void)c; for (int y = 0; y < H; y++) gfx_load_row(row_a, &argb, 0, y, W); sink = row_a[7]; }
static void b_store(void *c) { (void)c; for (int y = 0; y < H; y++) gfx_store_row(&argb, 0, y, W, row_a, 0); sink = argb.data[5]; }
static void b_store_d(void *c) { (void)c; for (int y = 0; y < H; y++) gfx_store_row(&argb, 0, y, W, row_a, 1); sink = argb.data[5]; }
static int mode;
static void b_blend(void *c) { (void)c; for (int y = 0; y < H; y++) gfx_blend_row(row_b, row_a, cov, W, (enum gfx_blend)mode); sink = row_b[3]; }
static void b_blend_s(void *c) { (void)c; for (int y = 0; y < H; y++) gfx_blend_row_scalar(row_b, row_a, cov, W, (enum gfx_blend)mode); sink = row_b[3]; }
static void b_pipeline(void *c) {
    (void)c;
    for (int y = 0; y < H; y++) {
        gfx_load_row(row_b, &argb, 0, y, W);
        gfx_blend_row(row_b, row_a, cov, W, GFX_BLEND_SRC_OVER);
        gfx_store_row(&argb, 0, y, W, row_b, 0);
    }
    sink = argb.data[9];
}
static void b_convert(void *c) { (void)c; gfx_convert(&argb, &rgba16, 1); sink = argb.data[1]; }

/* ---- canvas-level stages ---- */
static gfx_canvas cv8, cv16;
static gfx_path path;
static gfx_paint p_opaque, p_trans, p_grad;
static gfx_stop stops[3] = { { 0, 0xFF00599C }, { 0.5f, 0xFFA8B9CC }, { 1, 0xFF000000 } };
static gfx_image img720;
static double area;

static void c_fill_opaque(void *c) { (void)c; gfx_fill_rect(&cv8, 0, 0, W, H, &p_opaque, GFX_BLEND_SRC_OVER); }
static void c_fill_trans(void *c) { (void)c; gfx_fill_rect(&cv8, 0, 0, W, H, &p_trans, GFX_BLEND_SRC_OVER); }
static void c_fill_trans16(void *c) { (void)c; gfx_fill_rect(&cv16, 0, 0, W, H, &p_trans, GFX_BLEND_SRC_OVER); }
static void c_circle(void *c) { (void)c; gfx_fill_path(&cv8, &path, GFX_NONZERO, &p_trans, GFX_BLEND_SRC_OVER); }
static void c_small(void *c) {
    (void)c;
    gfx_path pp;
    gfx_path_init(&pp, &b_al);
    for (int i = 0; i < 2000; i++) {
        gfx_path_reset(&pp);
        gfx_path_round_rect(&pp, (float)(i * 37 % (W - 40)), (float)(i * 53 % (H - 40)), 24, 24, 6, 0.6f);
        gfx_fill_path(&cv8, &pp, GFX_NONZERO, &p_trans, GFX_BLEND_SRC_OVER);
    }
    gfx_path_free(&pp);
}
static void c_stroke(void *c) {
    (void)c;
    gfx_stroke st = { 4, GFX_CAP_ROUND, GFX_JOIN_ROUND, 4 };
    gfx_stroke_path(&cv8, &path, &st, &p_trans, GFX_BLEND_SRC_OVER);
}
static void c_grad(void *c) { (void)c; gfx_fill_rect(&cv8, 0, 0, W, H, &p_grad, GFX_BLEND_SRC_OVER); }
static void c_image(void *c) { (void)c; gfx_draw_image(&cv8, &img720, gfx_matrix_scale(1.5f, 1.5f), GFX_BILINEAR, 65535, GFX_BLEND_SRC_OVER); }
static void c_image_n(void *c) { (void)c; gfx_draw_image(&cv8, &img720, gfx_matrix_scale(1.5f, 1.5f), GFX_NEAREST, 65535, GFX_BLEND_SRC_OVER); }
static gfx_image frame;
static void c_composite(void *c) { (void)c; gfx_draw_image(&cv8, &frame, gfx_matrix_identity(), GFX_NEAREST, 65535, GFX_BLEND_SRC_OVER); }
static void c_composite16(void *c) { (void)c; gfx_draw_image(&cv16, &frame, gfx_matrix_identity(), GFX_NEAREST, 65535, GFX_BLEND_SRC_OVER); }
static void c_clip(void *c) {
    (void)c;
    gfx_save(&cv8);
    gfx_clip_path(&cv8, &path, GFX_NONZERO);
    gfx_restore(&cv8);
}

/* ---- glass (G10) ---- */
static gfx_glass gl;
static gfx_image gscreen, gframe, gback;
static gfx_irect gbr;
static gfx_glass_cache gcache;
static gfx_irect gnone = { 0, 0, 0, 0 };
static void g_prep(gfx_irect r, enum gfx_glass_variant v, enum gfx_glass_level l) {
    memset(&gl, 0, sizeof gl);
    gl.rect = r; gl.radius = 18; gl.smoothing = 0.6f; gl.variant = v; gl.level = l; gl.scale = 1;
    gl.tokens = GFX_TOKEN_TEXT | GFX_TOKEN_TEXT2; gl.prefer = GFX_FG_LIGHT;
    gbr = gfx_glass_backdrop_rect(&gl, W, H);
    free(gback.data);
    gback = image(gbr.w, gbr.h, GFX_RGBA16);
    for (int y = 0; y < gbr.h; y++)
        memcpy(gback.data + (size_t)y * (size_t)gback.stride, gscreen.data + (size_t)(y + gbr.y) * (size_t)gscreen.stride + (size_t)gbr.x * 8,
               (size_t)gbr.w * 8);
    gfx_glass_cache_free(&gcache);
}
static void g_render(void *c) {
    (void)c;
    gfx_glass_out o;
    gfx_glass_render(&gl, &gback, gbr, W, H, &gframe, NULL, NULL, NULL, 0, &b_al, &o);
}
static void g_cached(void *c) {
    (void)c;
    gfx_glass_out o;
    gfx_glass_render(&gl, &gback, gbr, W, H, &gframe, &gnone, &gcache, NULL, 0, &b_al, &o);
}

static void bench_glass(int runs) {
    gscreen = image(W, H, GFX_RGBA16);
    gframe = image(W, H, GFX_RGBA16);
    gfx_convert(&gscreen, &argb, 0);
    struct { const char *name; gfx_irect r; enum gfx_glass_variant v; enum gfx_glass_level l; } cases[] = {
        { "glass: sidebar 300x900, standard, lensed", { 40, 100, 300, 900 }, GFX_GLASS_STANDARD, GFX_GLASS_LENSED },
        { "glass: sidebar 300x900, standard, frosted", { 40, 100, 300, 900 }, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED },
        { "glass: top bar 1920x36, thin, frosted", { 0, 0, 1920, 36 }, GFX_GLASS_THIN, GFX_GLASS_FROSTED },
        { "glass: button 120x44, lens, lensed", { 900, 600, 120, 44 }, GFX_GLASS_LENS, GFX_GLASS_LENSED },
        { "glass: sidebar 300x900, solid (reduce transparency)", { 40, 100, 300, 900 }, GFX_GLASS_STANDARD, GFX_GLASS_SOLID },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        g_prep(cases[i].r, cases[i].v, cases[i].l);
        double area = (double)cases[i].r.w * cases[i].r.h;
        double m = mpx(g_render, NULL, area, runs);
        printf("| %s (backdrop %dx%d) | %.0f | %.2f |\n", cases[i].name, gbr.w, gbr.h, m, area / m / 1e3);
        if (i == 0) {
            g_cached(NULL); /* fill the cache */
            m = mpx(g_cached, NULL, area, runs);
            printf("| %s, blur from the cache | %.0f | %.2f |\n", cases[i].name, m, area / m / 1e3);
        }
    }
}

static void bench_more(int runs, double px) {
    gfx_canvas_init(&cv8, &argb, &b_al);
    gfx_canvas_init(&cv16, &rgba16, &b_al);
    p_opaque = gfx_paint_solid(gfx_color_from_argb(0xFF00599C));
    p_trans = gfx_paint_solid(gfx_color_from_argb(0x80A8B9CC));
    p_grad = gfx_paint_solid(gfx_color_from_argb(0));
    p_grad.kind = GFX_PAINT_LINEAR; p_grad.p0 = (gfx_point){ 0, 0 }; p_grad.p1 = (gfx_point){ W, H };
    p_grad.stops = stops; p_grad.nstops = 3;
    img720 = image(1280, 720, GFX_ARGB8888);
    for (int y = 0; y < 720; y++)
        for (int x = 0; x < 1280; x++) {
            uint32_t v = 0xFF000000u | (uint32_t)(x & 255) << 16 | (uint32_t)(y & 255) << 8 | 0x40;
            memcpy(img720.data + (size_t)y * (size_t)img720.stride + (size_t)x * 4, &v, 4);
        }
    gfx_path_init(&path, &b_al);
    gfx_path_ellipse(&path, W / 2.0f, H / 2.0f, 500, 500);
    area = 3.14159265 * 500 * 500;
#define ROW2(name, fn, pxs) do { double m = mpx(fn, NULL, pxs, runs); printf("| %s | %.0f | %.2f |\n", name, m, (pxs) / m / 1e3); } while (0)
    ROW2("fill rect, opaque solid, 8-bit target", c_fill_opaque, px);
    ROW2("fill rect, translucent solid, 8-bit target", c_fill_trans, px);
    ROW2("fill rect, translucent solid, RGBA16 target", c_fill_trans16, px);
    ROW2("fill circle r=500 (path, raster + blend)", c_circle, area);
    ROW2("2000 rounded rects 24x24 (per covered px)", c_small, 2000.0 * 24 * 24);
    ROW2("stroke circle r=500 w=4 (per stroked px)", c_stroke, 2 * 3.14159265 * 500 * 4);
    ROW2("linear gradient, full frame", c_grad, px);
    ROW2("image 1280x720 -> 1920x1080, bilinear", c_image, px);
    ROW2("image 1280x720 -> 1920x1080, nearest", c_image_n, px);
    ROW2("clip mask from circle r=500 (per frame px)", c_clip, px);
    frame = image(W, H, GFX_ARGB8888);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t v = (uint32_t)(((x / 64 + y / 64) & 1) ? 0xC0A8B9CCu : 0xFF00599Cu);
            memcpy(frame.data + (size_t)y * (size_t)frame.stride + (size_t)x * 4, &v, 4);
        }
    ROW2("composite a 1080p client buffer (half translucent), 8-bit target", c_composite, px);
    ROW2("composite a 1080p client buffer (half translucent), RGBA16 target", c_composite16, px);
}

int main(int argc, char **argv) {
    (void)argv;
    int runs = argc > 1 ? 3 : 15;
    gfx_init();
    argb = image(W, H, GFX_ARGB8888);
    rgba16 = image(W, H, GFX_RGBA16);
    row_a = malloc((size_t)W * 8); row_b = malloc((size_t)W * 8); cov = malloc((size_t)W * 2);
    for (int x = 0; x < W; x++) {
        /* a translucent source over an opaque, varied destination */
        row_a[4 * x + 3] = (uint16_t)(20000 + x * 17);
        for (int k = 0; k < 3; k++) row_a[4 * x + k] = (uint16_t)((row_a[4 * x + 3] / 3) * (unsigned)(k + 1) / 3);
        cov[x] = (uint16_t)(x % 7 ? 65535 : 30000);
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t v = 0xFF000000u | (uint32_t)((x + y) & 255) << 16 | (uint32_t)(x & 255) << 8 | (uint32_t)(y & 255);
            memcpy(argb.data + (size_t)y * (size_t)argb.stride + (size_t)x * 4, &v, 4);
        }
    gfx_convert(&rgba16, &argb, 0);
    double px = (double)W * H;
    printf("| Stage (1920x1080, one core) | Mpx/s | ms per frame |\n|---|---|---|\n");
#define ROW(name, fn) do { double m = mpx(fn, NULL, px, runs); printf("| %s | %.0f | %.2f |\n", name, m, px / m / 1e3); } while (0)
    ROW("load ARGB8888 row -> RGBA16 linear", b_load);
    ROW("store RGBA16 -> ARGB8888 (rounded)", b_store);
    ROW("store RGBA16 -> ARGB8888 (dithered)", b_store_d);
    mode = GFX_BLEND_SRC_OVER; ROW("blend src-over, NEON", b_blend);
    ROW("blend src-over, scalar", b_blend_s);
    mode = GFX_BLEND_SCREEN; ROW("blend screen, scalar", b_blend);
    mode = GFX_BLEND_MULTIPLY; ROW("blend multiply, scalar", b_blend);
    ROW("load + src-over + store (8-bit target)", b_pipeline);
    ROW("convert RGBA16 -> ARGB8888 dithered (whole frame)", b_convert);
    bench_more(runs, px);
    bench_glass(runs);
    return 0;
}
