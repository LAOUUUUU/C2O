/* c2o-gfx internals shared by the library's files and its host tests.
 * Not part of the public API. Our own code. */
#ifndef C2O_GFX_INTERNAL_H
#define C2O_GFX_INTERNAL_H
#include "gfx.h"

/* round(a * b / 65535), ties up, for a, b <= 65535: exact. */
static inline uint16_t gfx_mul16(uint32_t a, uint32_t b) {
    uint32_t x = a * b + 32768u;
    return (uint16_t)((x + (x >> 16)) >> 16);
}

/* atan2 in double (gfx_math.c), deterministic, within 1e-14 of libm. */
double gfx_atan2d(double y, double x);

/* Largest image side and pixel count the library accepts. */
#define GFX_MAX_SIDE 32768
#define GFX_MAX_BYTES (1ull << 31)

/* Colour tables (gfx_color.c), valid after gfx_init(). */
extern uint16_t gfx_dec8[256];     /* sRGB code -> linear 0..65535 */
extern uint16_t gfx_enc16[65536];  /* linear -> sRGB code in 8.8 fixed point */
extern int gfx_ready;

/* Rows of RGBA16 (premultiplied linear) pixels: 4 x uint16 per pixel. */
void gfx_load_row(uint16_t *out, const gfx_image *im, int32_t x, int32_t y, int32_t n);
void gfx_store_row(const gfx_image *im, int32_t x, int32_t y, int32_t n, const uint16_t *in, int dither);

/* dst = blend(src scaled by coverage, dst), n pixels. The two versions
 * give the same bits; gfx_blend_row uses NEON where it can. */
void gfx_blend_row_scalar(uint16_t *dst, const uint16_t *src, const uint16_t *cov, int32_t n, enum gfx_blend mode);
void gfx_blend_row(uint16_t *dst, const uint16_t *src, const uint16_t *cov, int32_t n, enum gfx_blend mode);

/* The dither threshold pair for a pixel and channel: two uniform values
 * 0..255 from a fixed hash of the position. */
uint32_t gfx_dither_hash(int32_t x, int32_t y, uint32_t k);

/* ---- the rasteriser (gfx_raster.c) ----
 * Lines are kept in device space relative to the clip's corner: y in 24.8
 * fixed point (clipped to one pixel around the clip), x as a double. */
typedef struct gfx_edge { double x0, x1; int32_t y0, y1; } gfx_edge;

#define GFX_MAX_EDGES (1u << 20)
/* Most work one sweep may do (pixel steps); about 0.3 s on the M3. */
#define GFX_MAX_WORK 6.4e7
#define GFX_FLATTEN_TOL 0.05f /* device pixels */
#define GFX_MAX_CURVE_STEPS 1024

typedef struct gfx_raster {
    gfx_edge *e;
    uint32_t n, cap;
    gfx_allocator al;
    int error;
    gfx_irect clip;          /* device pixels */
    int32_t ymin, ymax;      /* fixed, over all edges */
} gfx_raster;

void gfx_raster_init(gfx_raster *r, const gfx_allocator *al, gfx_irect clip);
void gfx_raster_reset(gfx_raster *r, gfx_irect clip);
void gfx_raster_free(gfx_raster *r);
/* One line in device pixels (non-finite lines are dropped). */
void gfx_raster_line(gfx_raster *r, float x0, float y0, float x1, float y1);
/* The same in doubles (used by the stroker). */
void gfx_raster_line_d(gfx_raster *r, double x0, double y0, double x1, double y1);
/* Every subpath of p through m, flattened and closed. */
void gfx_raster_add_path(gfx_raster *r, const gfx_path *p, gfx_matrix m);
/* The outline of p stroked with s (in user space), through m (gfx_stroke.c).
 * Every piece is added with the same orientation, so fill it NONZERO. */
void gfx_raster_add_stroke(gfx_raster *r, const gfx_path *p, gfx_matrix m, const gfx_stroke *s);

/* Called once per row that may have coverage: cov[0..n) for device
 * pixels x..x+n-1 of row y (some may be 0). */
typedef void (*gfx_span_fn)(void *ctx, int32_t y, int32_t x, int32_t n, const uint16_t *cov);
/* acc: (clip.w + 2) * GFX_BAND int64, all zero on entry and left all zero
 * (so it is cleared once, when allocated); cov: clip.w uint16. */
int gfx_raster_sweep(gfx_raster *r, enum gfx_fill_rule rule, int64_t *acc, uint16_t *cov,
                     gfx_span_fn fn, void *ctx);

#endif
