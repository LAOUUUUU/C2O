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

static void *b_alloc(size_t n, void *u) { (void)u; return malloc(n); }
static void b_free(void *p, void *u) { (void)u; free(p); }
__attribute__((unused)) static const gfx_allocator b_al = { b_alloc, b_free, NULL };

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

/* Optional stages, added as the library grows: see bench_more(). */
#ifdef GFX_BENCH_MORE
#include "bench_gfx_more.h"
#endif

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
#ifdef GFX_BENCH_MORE
    bench_more(runs, px);
#endif
    return 0;
}
