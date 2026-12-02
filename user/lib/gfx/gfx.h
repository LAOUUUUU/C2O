/* c2o-gfx: C2O's CPU 2D drawing library (milestone G6). Our own code,
 * written from the desktop plan (research/desktop/RESEARCH.md, sections
 * 1.3, 1.5 and 2.4) and from textbook geometry; no code from other
 * graphics libraries.
 *
 * Shape of the library:
 * - Images hold pixels in one of four formats. Client buffers are 8-bit,
 *   premultiplied, sRGB-encoded (GFX_ARGB8888, GFX_XRGB8888) or 8-bit
 *   coverage (GFX_A8). GFX_RGBA16 is 16-bit, premultiplied, LINEAR light:
 *   the format the window server and the material work in.
 * - All blending happens in 16-bit linear light, whatever the target's
 *   format: 8-bit pixels are decoded through a table, blended, and encoded
 *   back (rounded, or dithered by gfx_convert).
 * - Paths are flattened to lines and filled by an exact-area coverage
 *   rasteriser working in 24.8 fixed point, so the same inputs give the
 *   same pixels on every run.
 * - Everything is deterministic: integer pixel maths, float geometry with
 *   no fused multiply-add, and our own maths functions (gfx_math.c).
 * - Freestanding: the only outside calls are memset and memcpy. Memory
 *   comes from a caller-supplied allocator.
 */
#ifndef C2O_GFX_H
#define C2O_GFX_H
#include <stddef.h>
#include <stdint.h>

#define GFX_VERSION 1

/* Errors (negative); 0 is success. */
enum {
    GFX_OK = 0,
    GFX_ENOMEM = -1,  /* the allocator refused */
    GFX_EINVAL = -2,  /* a bad argument: non-finite number, bad size, ... */
    GFX_ELIMIT = -3,  /* over a fixed limit (path size, save depth) */
};

typedef struct gfx_allocator {
    void *(*alloc)(size_t size, void *user); /* NULL = refused */
    void (*free)(void *ptr, void *user);
    void *user;
} gfx_allocator;

/* ---- geometry ---- */
typedef struct { float x, y; } gfx_point;
/* x' = a*x + c*y + e ;  y' = b*x + d*y + f */
typedef struct { float a, b, c, d, e, f; } gfx_matrix;
typedef struct { int32_t x, y, w, h; } gfx_irect;

gfx_matrix gfx_matrix_identity(void);
gfx_matrix gfx_matrix_translate(float tx, float ty);
gfx_matrix gfx_matrix_scale(float sx, float sy);
gfx_matrix gfx_matrix_rotate(float radians);
gfx_matrix gfx_matrix_mul(gfx_matrix first, gfx_matrix then); /* apply first, then then */
int gfx_matrix_invert(gfx_matrix m, gfx_matrix *out);         /* GFX_EINVAL if singular */
gfx_point gfx_matrix_apply(gfx_matrix m, gfx_point p);

/* ---- maths (deterministic, our own) ---- */
float gfx_sqrtf(float x);
float gfx_sinf(float x);
float gfx_cosf(float x);
float gfx_floorf(float x);
float gfx_ceilf(float x);
double gfx_exp2(double x);
double gfx_log2(double x);
double gfx_pow(double x, double y); /* x >= 0 */
int gfx_isfinite(float x);

/* ---- pixels and colour ---- */
enum gfx_format {
    GFX_ARGB8888 = 1, /* uint32: A<<24 | R<<16 | G<<8 | B; premultiplied sRGB */
    GFX_XRGB8888 = 2, /* same, alpha ignored and written as 0xFF */
    GFX_A8 = 3,       /* uint8 coverage */
    GFX_RGBA16 = 4,   /* uint16 R, G, B, A; premultiplied linear light */
};

typedef struct gfx_image {
    uint8_t *data;
    int32_t width, height;
    int32_t stride; /* bytes per row */
    enum gfx_format format;
} gfx_image;

int gfx_bytes_per_pixel(enum gfx_format f);
/* Checks the image's fields (sizes, stride, no overflow); GFX_OK or GFX_EINVAL. */
int gfx_image_check(const gfx_image *img);

/* A colour in premultiplied linear light, 0..65535 per channel. */
typedef struct { uint16_t r, g, b, a; } gfx_color16;

/* From a non-premultiplied sRGB colour 0xAARRGGBB. */
gfx_color16 gfx_color_from_argb(uint32_t argb);
/* Back to non-premultiplied sRGB 0xAARRGGBB (rounded). */
uint32_t gfx_color_to_argb(gfx_color16 c);

/* The shared colour tables; built on first use, or here. Idempotent, but
 * not thread-safe: call it once before more than one thread draws. */
void gfx_init(void);
uint16_t gfx_srgb8_to_linear16(uint8_t v);
uint8_t gfx_linear16_to_srgb8(uint16_t v);

/* Copy and convert pixels between images of the same size. With dither,
 * 16-bit -> 8-bit conversion adds a fixed triangular dither (from the pixel
 * position) of about one code value. */
int gfx_convert(const gfx_image *dst, const gfx_image *src, int dither);

/* ---- paths ---- */
enum { GFX_MOVE = 0, GFX_LINE = 1, GFX_QUAD = 2, GFX_CUBIC = 3, GFX_CLOSE = 4 };

typedef struct gfx_path {
    gfx_point *pts;
    uint8_t *verbs;
    uint32_t npts, nverbs, cap_pts, cap_verbs;
    gfx_allocator al;
    int error; /* sticky: the first failure; drawing a failed path does nothing */
} gfx_path;

#define GFX_PATH_MAX_POINTS (1u << 22)

void gfx_path_init(gfx_path *p, const gfx_allocator *al);
void gfx_path_free(gfx_path *p);
void gfx_path_reset(gfx_path *p); /* empty, keeps memory */
void gfx_path_move_to(gfx_path *p, float x, float y);
void gfx_path_line_to(gfx_path *p, float x, float y);
void gfx_path_quad_to(gfx_path *p, float cx, float cy, float x, float y);
void gfx_path_cubic_to(gfx_path *p, float c1x, float c1y, float c2x, float c2y, float x, float y);
void gfx_path_close(gfx_path *p);
void gfx_path_rect(gfx_path *p, float x, float y, float w, float h);
void gfx_path_ellipse(gfx_path *p, float cx, float cy, float rx, float ry);
/* An arc of a circle from angle a0 to a1 (radians, a1 may be < a0),
 * joined to the current point by a line (or started with a move). */
void gfx_path_arc(gfx_path *p, float cx, float cy, float r, float a0, float a1);
/* A rectangle with continuous-curvature corners: each corner is a circular
 * arc of the given radius eased into the edges by curvature ramps.
 * smoothing 0 = plain circular corners; 1 = all ramp, no arc. Radius and
 * smoothing are reduced to fit when the rectangle is too small. */
void gfx_path_round_rect(gfx_path *p, float x, float y, float w, float h, float radius, float smoothing);

/* ---- paint ---- */
enum gfx_paint_kind { GFX_PAINT_SOLID = 0, GFX_PAINT_IMAGE, GFX_PAINT_LINEAR, GFX_PAINT_RADIAL };
enum gfx_filter { GFX_NEAREST = 0, GFX_BILINEAR = 1 };
typedef struct { float offset; uint32_t argb; } gfx_stop; /* non-premultiplied sRGB */

#define GFX_MAX_STOPS 16

typedef struct gfx_paint {
    enum gfx_paint_kind kind;
    gfx_color16 color;           /* SOLID */
    const gfx_image *image;      /* IMAGE: any format */
    enum gfx_filter filter;      /* IMAGE */
    gfx_point p0, p1;            /* LINEAR: from p0 to p1; RADIAL: centre p0 */
    float radius;                /* RADIAL */
    const gfx_stop *stops;       /* LINEAR, RADIAL: offsets ascending in 0..1 */
    int nstops;
    gfx_matrix matrix;           /* paint space -> user space (IMAGE, gradients) */
    uint16_t opacity;            /* 0..65535, multiplies the paint */
} gfx_paint;

gfx_paint gfx_paint_solid(gfx_color16 c);
gfx_paint gfx_paint_image(const gfx_image *img, enum gfx_filter filter, gfx_matrix m);

enum gfx_blend {
    GFX_BLEND_SRC_OVER = 0,
    GFX_BLEND_SRC,
    GFX_BLEND_CLEAR,
    GFX_BLEND_MULTIPLY,
    GFX_BLEND_SCREEN,
    GFX_BLEND_PLUS,
};

enum gfx_fill_rule { GFX_NONZERO = 0, GFX_EVENODD = 1 };

/* ---- strokes ---- */
enum gfx_cap { GFX_CAP_BUTT = 0, GFX_CAP_SQUARE, GFX_CAP_ROUND };
enum gfx_join { GFX_JOIN_MITER = 0, GFX_JOIN_BEVEL, GFX_JOIN_ROUND };
typedef struct gfx_stroke {
    float width;
    enum gfx_cap cap;
    enum gfx_join join;
    float miter_limit; /* ratio; below 1 counts as 1 */
} gfx_stroke;

/* ---- the canvas ---- */
#define GFX_SAVE_DEPTH 16

typedef struct gfx_state {
    gfx_matrix matrix;
    gfx_irect clip;     /* device pixels, inside the target */
    uint8_t *mask;      /* NULL, or an A8 mask the size of the target */
    int mask_owned;     /* this level allocated the mask */
} gfx_state;

typedef struct gfx_canvas {
    gfx_image target;
    gfx_allocator al;
    gfx_state st;
    gfx_state saved[GFX_SAVE_DEPTH];
    int depth;
    /* scratch, owned by the canvas */
    int64_t *acc;      /* coverage accumulation: (width + 2) * GFX_BAND rows */
    uint16_t *cov;     /* one row of coverage */
    uint16_t *row;     /* one row of RGBA16 destination */
    uint16_t *src;     /* one row of RGBA16 source */
    void *raster;      /* the rasteriser and its edge list (internal) */
    /* The first failure since init (a bad path or paint, a refused
     * allocation, a save too deep), for the caller to report. A failed call
     * draws nothing; later calls still draw. */
    int error;
} gfx_canvas;

#define GFX_BAND 32

int gfx_canvas_init(gfx_canvas *c, const gfx_image *target, const gfx_allocator *al);
void gfx_canvas_free(gfx_canvas *c);

/* Saves beyond GFX_SAVE_DEPTH set GFX_ELIMIT and are only counted: their
 * restores restore nothing, so state changed at that depth leaks outwards.
 * gfx_canvas_free is safe at any depth. */
void gfx_save(gfx_canvas *c);
void gfx_restore(gfx_canvas *c);
void gfx_set_matrix(gfx_canvas *c, gfx_matrix m);
void gfx_concat(gfx_canvas *c, gfx_matrix m); /* m first, then the current matrix */
void gfx_clip_rect(gfx_canvas *c, gfx_irect r); /* device pixels; intersects */
/* Intersects with a path's coverage (an A8 mask the size of the target).
 * If it fails (a bad path, no memory, too much work) the clip becomes
 * empty: it fails closed. */
void gfx_clip_path(gfx_canvas *c, const gfx_path *p, enum gfx_fill_rule rule);

void gfx_fill_path(gfx_canvas *c, const gfx_path *p, enum gfx_fill_rule rule,
                   const gfx_paint *paint, enum gfx_blend blend);
void gfx_stroke_path(gfx_canvas *c, const gfx_path *p, const gfx_stroke *s,
                     const gfx_paint *paint, enum gfx_blend blend);
void gfx_fill_rect(gfx_canvas *c, float x, float y, float w, float h,
                   const gfx_paint *paint, enum gfx_blend blend);
/* Fill through an A8 coverage mask placed at device (x, y): glyphs, icons. */
void gfx_fill_mask(gfx_canvas *c, const gfx_image *mask, int32_t x, int32_t y,
                   const gfx_paint *paint, enum gfx_blend blend);
/* Draw an image through the current matrix and m (image pixels -> user space). */
void gfx_draw_image(gfx_canvas *c, const gfx_image *img, gfx_matrix m,
                    enum gfx_filter filter, uint16_t opacity, enum gfx_blend blend);
void gfx_clear(gfx_canvas *c, gfx_color16 color); /* whole clip, ignores mask */

#endif
