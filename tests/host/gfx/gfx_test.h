/* Shared helpers for the c2o-gfx host tests. Our own code. */
#ifndef C2O_GFX_TEST_H
#define C2O_GFX_TEST_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "gfx.h"

#define CHECK_NEAR(got, want, tol) do { check_count++; double g_ = (got), w_ = (want); \
    if (!(fabs(g_ - w_) <= (tol))) { check_failures++; \
    fprintf(stderr, "%s:%d: got %.17g, want %.17g (tol %g)\n", __FILE__, __LINE__, g_, w_, (double)(tol)); } } while (0)

#define CHECK_EQ(got, want) do { check_count++; long long g_ = (long long)(got), w_ = (long long)(want); \
    if (g_ != w_) { check_failures++; \
    fprintf(stderr, "%s:%d: got %lld, want %lld\n", __FILE__, __LINE__, g_, w_); } } while (0)

static inline void *t_alloc(size_t n, void *u) { (void)u; return malloc(n); }
static inline void t_free(void *p, void *u) { (void)u; free(p); }
static const gfx_allocator t_al = { t_alloc, t_free, NULL };

/* An allocator that refuses after `budget` successful calls. */
static int t_budget;
static inline void *t_alloc_budget(size_t n, void *u) { (void)u; if (t_budget <= 0) return NULL; t_budget--; return malloc(n); }
static const gfx_allocator t_al_budget = { t_alloc_budget, t_free, NULL };

/* A counting allocator: t_live is the number of blocks not yet freed. */
static int t_live;
static inline void *t_alloc_count(size_t n, void *u) { (void)u; void *p = malloc(n); if (p) t_live++; return p; }
static inline void t_free_count(void *p, void *u) { (void)u; if (p) t_live--; free(p); }
static const gfx_allocator t_al_count = { t_alloc_count, t_free_count, NULL };

/* Deterministic random numbers (xorshift64*). */
static uint64_t t_rng = 0x9E3779B97F4A7C15ull;
static inline uint64_t t_rand64(void) {
    t_rng ^= t_rng >> 12; t_rng ^= t_rng << 25; t_rng ^= t_rng >> 27;
    return t_rng * 0x2545F4914F6CDD1Dull;
}
static inline double t_unit(void) { return (double)(t_rand64() >> 11) / 9007199254740992.0; } /* [0,1) */
static inline double t_range(double lo, double hi) { return lo + (hi - lo) * t_unit(); }

static inline gfx_image t_image(int w, int h, enum gfx_format f) {
    gfx_image im;
    im.width = w; im.height = h; im.format = f;
    im.stride = w * gfx_bytes_per_pixel(f);
    im.data = calloc((size_t)im.stride * (size_t)h + 1, 1);
    return im;
}

static inline uint32_t t_px32(const gfx_image *im, int x, int y) {
    uint32_t v; memcpy(&v, im->data + (size_t)y * (size_t)im->stride + (size_t)x * 4, 4); return v;
}
static inline void t_set32(const gfx_image *im, int x, int y, uint32_t v) {
    memcpy(im->data + (size_t)y * (size_t)im->stride + (size_t)x * 4, &v, 4);
}
static inline const uint16_t *t_px16(const gfx_image *im, int x, int y) {
    return (const uint16_t *)(im->data + (size_t)y * (size_t)im->stride + (size_t)x * 8);
}

/* FNV-1a over the visible pixels of an image. */
static inline uint64_t t_hash(const gfx_image *im) {
    uint64_t h = 0xcbf29ce484222325ull;
    int bpp = gfx_bytes_per_pixel(im->format);
    for (int y = 0; y < im->height; y++) {
        const uint8_t *r = im->data + (size_t)y * (size_t)im->stride;
        for (int i = 0; i < im->width * bpp; i++) { h ^= r[i]; h *= 0x100000001b3ull; }
    }
    return h;
}

/* Write an image as a binary PPM (alpha dropped, linear converted to sRGB). */
static inline void t_write_ppm(const gfx_image *im, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", im->width, im->height);
    for (int y = 0; y < im->height; y++)
        for (int x = 0; x < im->width; x++) {
            uint8_t rgb[3];
            if (im->format == GFX_A8) {
                uint8_t a = im->data[(size_t)y * (size_t)im->stride + (size_t)x];
                rgb[0] = rgb[1] = rgb[2] = a;
            } else if (im->format == GFX_RGBA16) {
                const uint16_t *p = t_px16(im, x, y);
                for (int k = 0; k < 3; k++) rgb[k] = gfx_linear16_to_srgb8(p[k]);
            } else {
                uint32_t v = t_px32(im, x, y);
                rgb[0] = (uint8_t)(v >> 16); rgb[1] = (uint8_t)(v >> 8); rgb[2] = (uint8_t)v;
            }
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
}

#endif
