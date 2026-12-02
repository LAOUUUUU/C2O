/* c2o-gfx: Twinlight's glass material (G10, host part). Our own code, from
 * the desktop plan (research/desktop, section 1.2) and plain optics.
 *
 * One region, in steps:
 * 1. Blur. The backdrop's RGB is brought to 1/4 resolution (two halvings)
 *    and through a small pyramid (2 levels for thin and lens glass, 3 for
 *    standard): down with the cubic B-spline kernel [1 3 3 1]/8, up with
 *    the quadratic one (each fine texel 3/4 of its coarse parent + 1/4 of
 *    the neighbour). Every level's grid is aligned in device coordinates
 *    (the backdrop must start on a multiple of GFX_GLASS_ALIGN), so a pixel
 *    gets the same value whatever the backdrop's extent.
 * 2. Lift: saturation x1.4 around each texel's luminance (luminance kept).
 * 3. The contrast floor. For each 1/4-resolution texel, the per-channel
 *    maximum (light foreground) or minimum (dark foreground) over a window
 *    around it bounds the luminance any pixel near it can show (also after
 *    the lens and dispersion mix channels from nearby texels); from that,
 *    the least tint alpha that keeps every used token at its ratio
 *    (with 2 % margin). The field is then max-filtered over a wider window
 *    and box-blurred: each blurred value averages neighbours whose windows
 *    contain this texel's, so it never drops below its own requirement, and
 *    the tint changes smoothly. The tint is never below the variant's
 *    minimum raised by the glass-strength setting.
 * 4. The foreground (light text on a dark tint, or dark on light) is the
 *    theme's, unless over this backdrop its text would need a heavy tint
 *    on average (> 0.6) and the other's at least 0.3 less (the accent
 *    token is left out of this choice: as text it barely passes even on
 *    the solid base, so it needs a near-solid tint either way); a change waits
 *    GFX_GLASS_HYSTERESIS_MS of that holding, while the floor holds through
 *    the tint at every frame.
 * 5. Per pixel: the lifted blur sampled bilinearly (in the lens band, from
 *    a point moved along the edge normal, R and B a pixel apart), mixed
 *    with the tint, a 1-pixel rim brighter where the edge faces up, and
 *    blended onto the frame through the region's continuous-curvature
 *    outline (the rasteriser's coverage).
 * Grain (the dither) is applied where the frame is stored to 8 bits.
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */
#include "gfx_glass.h"

#define GFX_GLASS_ALIGN 32   /* 4 (base) * 2^3 (most pyramid levels) */
#define FLOOR_BOX 3          /* box blur radius of the tint field, base texels */

static const uint32_t BASE_ARGB[2] = { 0xFF0B0D10u, 0xFFF5F7FAu };
static const uint32_t TOKEN_ARGB[2][GFX_TOKEN_COUNT] = {
    { 0xFFF2F4F7u, 0xFFA8B9CCu, 0xFF418AD1u }, /* light foreground: text, steel, accent-fg */
    { 0xFF0B0D10u, 0xFF3A4757u, 0xFF00599Cu }, /* dark foreground */
};
static const float MIN_TINT[3] = { 0.62f, 0.42f, 0.30f }; /* thin, standard, lens */
static const float LENS_PX[3] = { 0.0f, 2.0f, 6.0f };     /* largest lens offset, logical px */
static const int LEVELS[3] = { 2, 3, 2 };

static int levels_of(const gfx_glass *g) { return LEVELS[g->variant]; }
static double lens_px(const gfx_glass *g) {
    return g->level == GFX_GLASS_LENSED ? (double)LENS_PX[g->variant] * g->scale : 0.0;
}
/* Base-texel window the floor looks at around each texel: the bilinear
 * step (2), the lens offset and the dispersion (half a logical pixel). */
static int32_t floor_window(const gfx_glass *g) { return 2 + (int32_t)__builtin_ceil(lens_px(g) / 4.0 + g->scale / 8.0); }

/* Settings every entry point accepts (the maths below relies on them). */
static int glass_ok(const gfx_glass *g) {
    if (!g || (unsigned)g->variant > GFX_GLASS_LENS || (unsigned)g->level > GFX_GLASS_LENSED || (unsigned)g->prefer > GFX_FG_DARK)
        return 0;
    if (!gfx_isfinite(g->radius) || !gfx_isfinite(g->smoothing) || !gfx_isfinite(g->strength) || !gfx_isfinite(g->scale))
        return 0;
    return g->scale > 0 && g->scale <= 16 && g->tokens <= 7;
}

static double lum(double r, double g, double b) { return 0.2126 * r + 0.7152 * g + 0.0722 * b; }

double gfx_contrast(gfx_color16 a, gfx_color16 b) {
    double la = lum(a.r / 65535.0, a.g / 65535.0, a.b / 65535.0);
    double lb = lum(b.r / 65535.0, b.g / 65535.0, b.b / 65535.0);
    if (la < lb) { double t = la; la = lb; lb = t; }
    return (la + 0.05) / (lb + 0.05);
}

/* The blur's reach in device pixels: every halving or doubling widens what
 * one texel depends on by one source texel (down) or one coarse texel (up),
 * the final bilinear sample by one base texel. */
static int32_t blur_reach(int levels) {
    int32_t r = 1 + 2;                               /* full -> 1/2 -> 1/4 */
    for (int k = 0; k < levels; k++) r += 4 << k;    /* pyramid down */
    for (int k = levels; k >= 1; k--) r += 4 << k;   /* pyramid up */
    return r + 5;                                    /* the bilinear step, and the half texel it starts from */
}

int32_t gfx_glass_reach(const gfx_glass *g) {
    if (!glass_ok(g) || g->level == GFX_GLASS_SOLID || g->strength >= 1.0f) return 0;
    /* the colour at a pixel: blur + lens; its tint: one bilinear step, the
     * box blur, the max window and the requirement window, all on top of
     * the blur */
    int32_t floor_px = 4 * (1 + 2 * FLOOR_BOX + floor_window(g));
    double lens = lens_px(g) + 0.5 * g->scale + 2; /* + dispersion */
    return blur_reach(levels_of(g)) + floor_px + (int32_t)__builtin_ceil(lens);
}

static int32_t align_down(int32_t v) { return v >= 0 ? v / GFX_GLASS_ALIGN * GFX_GLASS_ALIGN : -((-v + GFX_GLASS_ALIGN - 1) / GFX_GLASS_ALIGN) * GFX_GLASS_ALIGN; }

gfx_irect gfx_glass_backdrop_rect(const gfx_glass *g, int32_t sw, int32_t sh) {
    if (!glass_ok(g) || sw <= 0 || sh <= 0) return (gfx_irect){ 0, 0, 0, 0 };
    int32_t r = gfx_glass_reach(g);
    int64_t x0 = (int64_t)g->rect.x - r, y0 = (int64_t)g->rect.y - r;
    int64_t x1 = (int64_t)g->rect.x + g->rect.w + r, y1 = (int64_t)g->rect.y + g->rect.h + r;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sw) x1 = sw;
    if (y1 > sh) y1 = sh;
    x0 = align_down((int32_t)x0);
    y0 = align_down((int32_t)y0);
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return (gfx_irect){ (int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0) };
}

/* ---- the blur ---- */

typedef struct { uint16_t *p; int32_t w, h; } plane; /* RGB, 3 x uint16 per texel */

static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Halve in x then y with [1 3 3 1]/8, edges clamped. */
static void down(const plane *in, plane *out, uint16_t *tmp) {
    int32_t w = in->w, h = in->h, ow = out->w, oh = out->h;
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < ow; x++)
            for (int k = 0; k < 3; k++) {
                const uint16_t *r = in->p + (size_t)y * (size_t)w * 3;
                uint32_t s = r[3 * clampi(2 * x - 1, 0, w - 1) + k] + 3u * r[3 * clampi(2 * x, 0, w - 1) + k] +
                             3u * r[3 * clampi(2 * x + 1, 0, w - 1) + k] + r[3 * clampi(2 * x + 2, 0, w - 1) + k];
                tmp[((size_t)y * (size_t)ow + (size_t)x) * 3 + (size_t)k] = (uint16_t)((s + 4) >> 3);
            }
    for (int32_t y = 0; y < oh; y++)
        for (int32_t x = 0; x < ow; x++)
            for (int k = 0; k < 3; k++) {
#define T(yy) tmp[((size_t)clampi(yy, 0, h - 1) * (size_t)ow + (size_t)x) * 3 + (size_t)k]
                uint32_t s = T(2 * y - 1) + 3u * T(2 * y) + 3u * T(2 * y + 1) + T(2 * y + 2);
#undef T
                out->p[((size_t)y * (size_t)ow + (size_t)x) * 3 + (size_t)k] = (uint16_t)((s + 4) >> 3);
            }
}

/* Double in x then y: fine 2i = (c[i-1] + 3 c[i]) / 4, 2i+1 = (3 c[i] + c[i+1]) / 4. */
static void up(const plane *in, plane *out, uint16_t *tmp) {
    int32_t cw = in->w, ch = in->h, fw = out->w, fh = out->h;
    for (int32_t y = 0; y < ch; y++)
        for (int32_t x = 0; x < fw; x++) {
            int32_t i = x >> 1, j = (x & 1) ? i + 1 : i - 1;
            const uint16_t *r = in->p + (size_t)y * (size_t)cw * 3;
            for (int k = 0; k < 3; k++) {
                uint32_t s = 3u * r[3 * clampi(i, 0, cw - 1) + k] + r[3 * clampi(j, 0, cw - 1) + k];
                tmp[((size_t)y * (size_t)fw + (size_t)x) * 3 + (size_t)k] = (uint16_t)((s + 2) >> 2);
            }
        }
    for (int32_t y = 0; y < fh; y++) {
        int32_t i = y >> 1, j = (y & 1) ? i + 1 : i - 1;
        for (int32_t x = 0; x < fw; x++)
            for (int k = 0; k < 3; k++) {
                uint32_t s = 3u * tmp[((size_t)clampi(i, 0, ch - 1) * (size_t)fw + (size_t)x) * 3 + (size_t)k] +
                             tmp[((size_t)clampi(j, 0, ch - 1) * (size_t)fw + (size_t)x) * 3 + (size_t)k];
                out->p[((size_t)y * (size_t)fw + (size_t)x) * 3 + (size_t)k] = (uint16_t)((s + 2) >> 2);
            }
    }
}

/* ---- scratch ---- */

typedef struct {
    const gfx_allocator *al;
    void *blocks[32];
    int n, failed;
} arena;

static void *take(arena *a, size_t n) {
    if (a->failed || a->n >= 32) { a->failed = 1; return 0; }
    void *p = a->al->alloc(n ? n : 1, a->al->user);
    if (!p) { a->failed = 1; return 0; }
    a->blocks[a->n++] = p;
    return p;
}
static void release(arena *a) {
    for (int i = 0; i < a->n; i++) a->al->free(a->blocks[i], a->al->user);
    a->n = 0;
}

static size_t half(int32_t v) { return (size_t)((v + 1) / 2); }

/* The lifted blur of the whole backdrop at 1/4 resolution, into `base`
 * (already allocated, half(half(w)) x half(half(h)) texels). */
static int blur_backdrop(const gfx_image *bd, int levels, plane *base, arena *a) {
    int32_t w = bd->width, h = bd->height;
    plane full = { take(a, (size_t)w * (size_t)h * 6), w, h };
    size_t tmpsz = (size_t)w * (size_t)h * 6;
    uint16_t *tmp = take(a, tmpsz);
    plane l1 = { take(a, half(w) * half(h) * 6), (int32_t)half(w), (int32_t)half(h) };
    plane lv[4];
    lv[0] = *base;
    for (int k = 1; k <= levels; k++) {
        lv[k].w = (int32_t)half(lv[k - 1].w);
        lv[k].h = (int32_t)half(lv[k - 1].h);
        lv[k].p = take(a, (size_t)lv[k].w * (size_t)lv[k].h * 6);
    }
    if (a->failed) return GFX_ENOMEM;
    for (int32_t y = 0; y < h; y++) {
        const uint16_t *s = (const uint16_t *)(bd->data + (size_t)y * (size_t)bd->stride);
        uint16_t *d = full.p + (size_t)y * (size_t)w * 3;
        for (int32_t x = 0; x < w; x++) { d[3 * x] = s[4 * x]; d[3 * x + 1] = s[4 * x + 1]; d[3 * x + 2] = s[4 * x + 2]; }
    }
    down(&full, &l1, tmp);
    down(&l1, &lv[0], tmp);
    for (int k = 1; k <= levels; k++) down(&lv[k - 1], &lv[k], tmp);
    for (int k = levels; k >= 1; k--) up(&lv[k], &lv[k - 1], tmp);
    /* lift: saturation x1.4 around the luminance */
    for (size_t i = 0; i < (size_t)base->w * (size_t)base->h; i++) {
        uint16_t *p = base->p + 3 * i;
        double r = p[0], g = p[1], b = p[2], L = lum(r, g, b);
        double v[3] = { L + 1.4 * (r - L), L + 1.4 * (g - L), L + 1.4 * (b - L) };
        for (int k = 0; k < 3; k++) {
            double c = v[k] < 0 ? 0 : v[k] > 65535 ? 65535 : v[k];
            p[k] = (uint16_t)(c + 0.5);
        }
    }
    return GFX_OK;
}

/* ---- the floor ---- */

static void token_colours(enum gfx_glass_fg fg, gfx_color16 *t, gfx_color16 *base) {
    for (int k = 0; k < GFX_TOKEN_COUNT; k++) t[k] = gfx_color_from_argb(TOKEN_ARGB[fg][k]);
    *base = gfx_color_from_argb(BASE_ARGB[fg]);
}

/* What the floor needs for one foreground and a set of tokens, worked out
 * once per call (not per texel). */
typedef struct {
    enum gfx_glass_fg fg;
    int n;
    double lt[GFX_TOKEN_COUNT], ratio[GFX_TOKEN_COUNT], lbase;
} floorc;

static void floor_init(floorc *f, const gfx_glass *g, uint32_t tokens, enum gfx_glass_fg fg) {
    gfx_color16 tok[GFX_TOKEN_COUNT], base;
    token_colours(fg, tok, &base);
    f->fg = fg;
    f->lbase = lum(base.r / 65535.0, base.g / 65535.0, base.b / 65535.0);
    f->n = 0;
    if (!tokens) tokens = GFX_TOKEN_TEXT;
    for (int k = 0; k < GFX_TOKEN_COUNT; k++) {
        if (!(tokens & (1u << k))) continue;
        f->lt[f->n] = lum(tok[k].r / 65535.0, tok[k].g / 65535.0, tok[k].b / 65535.0);
        f->ratio[f->n] = (k == 0 && g->variant == GFX_GLASS_THIN ? 7.0 : 4.5) * 1.02;
        f->n++;
    }
}

/* Least tint alpha (0..1) so every token keeps its ratio over a backdrop
 * whose luminance is at most (light fg) / at least (dark fg) lb. */
static double need_tint(const floorc *f, double lb) {
    double need = 0;
    for (int k = 0; k < f->n; k++) {
        double lt = f->lt[k], ratio = f->ratio[k], a;
        if (f->fg == GFX_FG_LIGHT) {
            double lmax = (lt + 0.05) / ratio - 0.05;
            a = lb <= lmax ? 0 : (lb - lmax) / (lb - f->lbase);
        } else {
            double lmin = ratio * (lt + 0.05) - 0.05;
            a = lb >= lmin ? 0 : (lmin - lb) / (f->lbase - lb);
        }
        if (a > need) need = a;
    }
    return need > 1 ? 1 : need;
}

/* Max over a (2r+1)^2 window, separable, edges clamped. */
static void max_window(const float *in, float *out, float *tmp, int32_t w, int32_t h, int32_t r) {
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) {
            float m = 0;
            for (int32_t d = -r; d <= r; d++) { float v = in[(size_t)y * (size_t)w + (size_t)clampi(x + d, 0, w - 1)]; if (v > m) m = v; }
            tmp[(size_t)y * (size_t)w + (size_t)x] = m;
        }
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) {
            float m = 0;
            for (int32_t d = -r; d <= r; d++) { float v = tmp[(size_t)clampi(y + d, 0, h - 1) * (size_t)w + (size_t)x]; if (v > m) m = v; }
            out[(size_t)y * (size_t)w + (size_t)x] = m;
        }
}

/* Box mean over a (2r+1)^2 window, separable, edges clamped. */
static void box(const float *in, float *out, float *tmp, int32_t w, int32_t h, int32_t r) {
    float n = (float)(2 * r + 1);
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) {
            float s = 0;
            for (int32_t d = -r; d <= r; d++) s += in[(size_t)y * (size_t)w + (size_t)clampi(x + d, 0, w - 1)];
            tmp[(size_t)y * (size_t)w + (size_t)x] = s / n;
        }
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) {
            float s = 0;
            for (int32_t d = -r; d <= r; d++) s += tmp[(size_t)clampi(y + d, 0, h - 1) * (size_t)w + (size_t)x];
            out[(size_t)y * (size_t)w + (size_t)x] = s / n;
        }
}

/* The floor works on a sub-rectangle of the base plane: the texels the
 * region's pixels sample, grown by the reach of the max window and the box
 * blur (so the field there is exactly what the whole plane would give). */
typedef struct { int32_t x, y, w, h; } subr;

/* Per-channel max and min over a (2r+1)^2 window around each texel of s
 * (reading the whole base plane, edges clamped), separable. */
static void extremes(const plane *b, subr s, int32_t r, uint16_t *emax, uint16_t *emin, uint16_t *tmax, uint16_t *tmin) {
    int32_t w = b->w, h = b->h;
    int32_t ty0 = clampi(s.y - r, 0, h - 1), ty1 = clampi(s.y + s.h - 1 + r, 0, h - 1), th = ty1 - ty0 + 1;
    for (int32_t y = ty0; y <= ty1; y++)
        for (int32_t i = 0; i < s.w; i++)
            for (int k = 0; k < 3; k++) {
                uint16_t hi = 0, lo = 65535;
                for (int32_t d = -r; d <= r; d++) {
                    uint16_t v = b->p[((size_t)y * (size_t)w + (size_t)clampi(s.x + i + d, 0, w - 1)) * 3 + (size_t)k];
                    if (v > hi) hi = v;
                    if (v < lo) lo = v;
                }
                tmax[((size_t)(y - ty0) * (size_t)s.w + (size_t)i) * 3 + (size_t)k] = hi;
                tmin[((size_t)(y - ty0) * (size_t)s.w + (size_t)i) * 3 + (size_t)k] = lo;
            }
    for (int32_t j = 0; j < s.h; j++)
        for (int32_t i = 0; i < s.w; i++)
            for (int k = 0; k < 3; k++) {
                uint16_t hi = 0, lo = 65535;
                for (int32_t d = -r; d <= r; d++) {
                    int32_t yy = clampi(s.y + j + d, 0, h - 1) - ty0;
                    if (yy < 0) yy = 0;
                    if (yy >= th) yy = th - 1;
                    size_t at = ((size_t)yy * (size_t)s.w + (size_t)i) * 3 + (size_t)k;
                    if (tmax[at] > hi) hi = tmax[at];
                    if (tmin[at] < lo) lo = tmin[at];
                }
                emax[((size_t)j * (size_t)s.w + (size_t)i) * 3 + (size_t)k] = hi;
                emin[((size_t)j * (size_t)s.w + (size_t)i) * 3 + (size_t)k] = lo;
            }
}

typedef struct {
    float *t1, *t2;          /* float planes, sub-rectangle size */
    uint16_t *emax, *emin;   /* RGB planes, sub-rectangle size */
    uint16_t *tmax, *tmin;   /* RGB scratch, sub-rectangle width x (height + window) */
} floorbuf;

/* Each texel's requirement (into fb->t1) from the per-channel bound;
 * returns the mean over the texels the region samples (ox, oy, rw, rh in
 * sub-rectangle coordinates). */
static double requirement(const floorc *f, subr s, floorbuf *fb, int32_t ox, int32_t oy, int32_t rw, int32_t rh) {
    const uint16_t *e = f->fg == GFX_FG_LIGHT ? fb->emax : fb->emin;
    for (size_t i = 0; i < (size_t)s.w * (size_t)s.h; i++) {
        const uint16_t *p = e + 3 * i;
        fb->t1[i] = (float)need_tint(f, lum(p[0] / 65535.0, p[1] / 65535.0, p[2] / 65535.0));
    }
    /* the region's mean requirement (what the choice of foreground goes by;
     * the field itself keeps the floor everywhere) */
    double sum = 0;
    for (int32_t y = oy; y < oy + rh; y++)
        for (int32_t x = ox; x < ox + rw; x++) sum += fb->t1[(size_t)clampi(y, 0, s.h - 1) * (size_t)s.w + (size_t)clampi(x, 0, s.w - 1)];
    return sum / ((double)rw * rh);
}

/* The tint field from the requirement in fb->t1: max-filtered (wider by
 * the box radius), box-blurred, raised to the variant's minimum. */
static void finish_field(const gfx_glass *g, subr s, floorbuf *fb, float *alpha) {
    max_window(fb->t1, alpha, fb->t2, s.w, s.h, FLOOR_BOX);
    box(alpha, fb->t1, fb->t2, s.w, s.h, FLOOR_BOX);
    double vmin = g->level == GFX_GLASS_SOLID || g->strength >= 1.0f ? 1.0
                  : MIN_TINT[g->variant] + (g->strength > 0 ? g->strength : 0) * (1.0 - MIN_TINT[g->variant]);
    for (size_t i = 0; i < (size_t)s.w * (size_t)s.h; i++) {
        double a = fb->t1[i] < vmin ? vmin : fb->t1[i];
        alpha[i] = (float)(a > 1 ? 1 : a);
    }
}

/* ---- per-pixel geometry: distance to the outline, its normal ---- */

/* Signed distance to a rounded rectangle (plain arcs; inside < 0). */
static double rrect_sdf(double px, double py, double cx, double cy, double hw, double hh, double r) {
    double qx = (px < cx ? cx - px : px - cx) - (hw - r), qy = (py < cy ? cy - py : py - cy) - (hh - r);
    double mx = qx > 0 ? qx : 0, my = qy > 0 ? qy : 0;
    double in = qx > qy ? qx : qy;
    return __builtin_sqrt(mx * mx + my * my) + (in < 0 ? in : 0) - r;
}

/* ---- render ---- */

typedef struct { uint16_t *cov; int32_t x0, y0, w; } covctx;
static void cov_cb(void *ctx, int32_t y, int32_t x, int32_t n, const uint16_t *cov) {
    covctx *c = ctx;
    __builtin_memcpy(c->cov + (size_t)(y - c->y0) * (size_t)c->w + (size_t)(x - c->x0), cov, (size_t)n * 2);
}


static double sample(const plane *b, double u, double v, int k) {
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    if (u > b->w - 1) u = b->w - 1;
    if (v > b->h - 1) v = b->h - 1;
    int32_t x0 = (int32_t)u, y0 = (int32_t)v, x1 = x0 + 1 < b->w ? x0 + 1 : x0, y1 = y0 + 1 < b->h ? y0 + 1 : y0;
    double fx = u - x0, fy = v - y0;
    const uint16_t *p = b->p;
    double a = p[((size_t)y0 * (size_t)b->w + (size_t)x0) * 3 + (size_t)k], c = p[((size_t)y0 * (size_t)b->w + (size_t)x1) * 3 + (size_t)k];
    double d = p[((size_t)y1 * (size_t)b->w + (size_t)x0) * 3 + (size_t)k], e = p[((size_t)y1 * (size_t)b->w + (size_t)x1) * 3 + (size_t)k];
    return (a + (c - a) * fx) + ((d + (e - d) * fx) - (a + (c - a) * fx)) * fy;
}

/* All three channels at one position: the same arithmetic as sample(). */
static void sample3(const plane *b, double u, double v, double *out) {
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    if (u > b->w - 1) u = b->w - 1;
    if (v > b->h - 1) v = b->h - 1;
    int32_t x0 = (int32_t)u, y0 = (int32_t)v, x1 = x0 + 1 < b->w ? x0 + 1 : x0, y1 = y0 + 1 < b->h ? y0 + 1 : y0;
    double fx = u - x0, fy = v - y0;
    const uint16_t *p00 = b->p + ((size_t)y0 * (size_t)b->w + (size_t)x0) * 3, *p01 = b->p + ((size_t)y0 * (size_t)b->w + (size_t)x1) * 3;
    const uint16_t *p10 = b->p + ((size_t)y1 * (size_t)b->w + (size_t)x0) * 3, *p11 = b->p + ((size_t)y1 * (size_t)b->w + (size_t)x1) * 3;
    for (int k = 0; k < 3; k++) {
        double a = p00[k], c = p01[k], d = p10[k], e = p11[k];
        out[k] = (a + (c - a) * fx) + ((d + (e - d) * fx) - (a + (c - a) * fx)) * fy;
    }
}

static double samplef(const float *f, int32_t w, int32_t h, double u, double v) {
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    if (u > w - 1) u = w - 1;
    if (v > h - 1) v = h - 1;
    int32_t x0 = (int32_t)u, y0 = (int32_t)v, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    double fx = u - x0, fy = v - y0;
    double a = f[(size_t)y0 * (size_t)w + (size_t)x0], c = f[(size_t)y0 * (size_t)w + (size_t)x1];
    double d = f[(size_t)y1 * (size_t)w + (size_t)x0], e = f[(size_t)y1 * (size_t)w + (size_t)x1];
    /* bilinear of values that are each >= the requirement stays >= the smallest */
    return (a + (c - a) * fx) + ((d + (e - d) * fx) - (a + (c - a) * fx)) * fy;
}

/* An RGBA16 image whose pixels can be read as uint16. */
static int rgba16_ok(const gfx_image *im) {
    return !gfx_image_check(im) && im->format == GFX_RGBA16 && !(((uintptr_t)im->data | (uintptr_t)im->stride) & 1);
}

/* The union of a and b (either may be empty), in int64 then clamped to k. */
static gfx_irect rect_union_in(gfx_irect a, gfx_irect b, gfx_irect k) {
    int64_t x0, y0, x1, y1;
    int ea = a.w <= 0 || a.h <= 0, eb = b.w <= 0 || b.h <= 0;
    if (ea && eb) return (gfx_irect){ 0, 0, 0, 0 };
    if (ea) a = b;
    if (eb) b = a;
    x0 = a.x < b.x ? a.x : b.x;
    y0 = a.y < b.y ? a.y : b.y;
    x1 = (int64_t)a.x + a.w > (int64_t)b.x + b.w ? (int64_t)a.x + a.w : (int64_t)b.x + b.w;
    y1 = (int64_t)a.y + a.h > (int64_t)b.y + b.h ? (int64_t)a.y + a.h : (int64_t)b.y + b.h;
    if (x0 < k.x) x0 = k.x;
    if (y0 < k.y) y0 = k.y;
    if (x1 > (int64_t)k.x + k.w) x1 = (int64_t)k.x + k.w;
    if (y1 > (int64_t)k.y + k.h) y1 = (int64_t)k.y + k.h;
    if (x1 <= x0 || y1 <= y0) return (gfx_irect){ 0, 0, 0, 0 };
    return (gfx_irect){ (int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0) };
}

static int render(const gfx_glass *g, const gfx_image *bd, gfx_irect br, int32_t sw, int32_t sh,
                  const gfx_image *dst, const gfx_irect *changed, gfx_glass_cache *cache, gfx_glass_state *st,
                  uint32_t now_ms, const gfx_allocator *al, gfx_glass_out *out) {
    if (!glass_ok(g) || !dst || !al || !out) return GFX_EINVAL;
    int solid = g->level == GFX_GLASS_SOLID || g->strength >= 1.0f;
    if (!rgba16_ok(dst) || (!solid && !bd) || (bd && !rgba16_ok(bd))) return GFX_EINVAL;
    if (sw <= 0 || sh <= 0 || sw > dst->width || sh > dst->height) return GFX_EINVAL;
    const gfx_irect R = g->rect;
    if (R.w <= 0 || R.h <= 0 || R.x < 0 || R.y < 0 || (int64_t)R.x + R.w > sw || (int64_t)R.y + R.h > sh) return GFX_EINVAL;
    /* the backdrop: aligned, the image's size, covering what the reach needs
     * (solid glass needs none) */
    if (bd) {
        gfx_irect need = gfx_glass_backdrop_rect(g, sw, sh);
        if (br.x % GFX_GLASS_ALIGN || br.y % GFX_GLASS_ALIGN || br.w != bd->width || br.h != bd->height) return GFX_EINVAL;
        if (br.x > need.x || br.y > need.y || (int64_t)br.x + br.w < (int64_t)need.x + need.w ||
            (int64_t)br.y + br.h < (int64_t)need.y + need.h || br.x < 0 || br.y < 0 ||
            (int64_t)br.x + br.w > sw || (int64_t)br.y + br.h > sh) return GFX_EINVAL;
    } else br = (gfx_irect){ 0, 0, 0, 0 };

    gfx_init();
    arena a = { al, { 0 }, 0, 0 };
    int levels = levels_of(g);
    plane base = { 0, (int32_t)half((int32_t)half(br.w)), (int32_t)half((int32_t)half(br.h)) };
    /* the shape's coverage */
    uint16_t *cov = take(&a, (size_t)R.w * (size_t)R.h * 2);
    int64_t *acc = take(&a, ((size_t)R.w + 2) * GFX_BAND * sizeof(int64_t));
    uint16_t *covrow = take(&a, (size_t)R.w * 2);
    float *alpha = 0;
    floorbuf fb = { 0, 0, 0, 0, 0, 0 };
    /* the base texels the region samples, and the floor's sub-rectangle */
    int32_t ox = (R.x - br.x) / 4 - 1, oy = (R.y - br.y) / 4 - 1, rw = R.w / 4 + 3, rh = R.h / 4 + 3;
    subr S;
    {
        int32_t m = 2 * FLOOR_BOX + 2;
        int32_t x0 = clampi(ox - m, 0, base.w - 1), y0 = clampi(oy - m, 0, base.h - 1);
        int32_t x1 = clampi(ox + rw + m, 0, base.w - 1), y1 = clampi(oy + rh + m, 0, base.h - 1);
        S = (subr){ x0, y0, x1 - x0 + 1, y1 - y0 + 1 };
    }
    int32_t win = floor_window(g);
    int cached = 0;
    if (solid && cache) cache->valid = 0; /* this call's changes never reach it */
    if (!solid) {
        if (cache && cache->valid && changed && cache->levels == levels && cache->key.x == br.x && cache->key.y == br.y &&
            cache->key.w == br.w && cache->key.h == br.h) {
            /* reusable unless something changed within the reach since it
             * was built: this call's change and those skipped before */
            cache->dirty = rect_union_in(cache->dirty, *changed, cache->key);
            const gfx_irect c = cache->dirty;
            int32_t r = gfx_glass_reach(g);
            int64_t zx0 = (int64_t)R.x - r, zy0 = (int64_t)R.y - r, zx1 = (int64_t)R.x + R.w + r, zy1 = (int64_t)R.y + R.h + r;
            int hit = c.w > 0 && c.h > 0 && c.x < zx1 && (int64_t)c.x + c.w > zx0 && c.y < zy1 && (int64_t)c.y + c.h > zy0;
            cached = !hit;
        }
        if (cache && !cached) cache->valid = 0; /* until the new blur is in it */
        base.p = cached ? cache->base : take(&a, (size_t)base.w * (size_t)base.h * 6);
        size_t sn = (size_t)S.w * (size_t)S.h, tn = (size_t)S.w * (size_t)(S.h + 2 * win);
        alpha = take(&a, sn * sizeof(float));
        fb.t1 = take(&a, sn * sizeof(float));
        fb.t2 = take(&a, sn * sizeof(float));
        fb.emax = take(&a, sn * 6);
        fb.emin = take(&a, sn * 6);
        fb.tmax = take(&a, tn * 6);
        fb.tmin = take(&a, tn * 6);
    }
    gfx_path path;
    gfx_path_init(&path, al);
    gfx_path_round_rect(&path, (float)R.x, (float)R.y, (float)R.w, (float)R.h, g->radius, g->smoothing);
    gfx_raster ras;
    gfx_raster_init(&ras, al, R);
    int e = a.failed ? GFX_ENOMEM : path.error;
    if (!e) {
        gfx_raster_add_path(&ras, &path, gfx_matrix_identity());
        __builtin_memset(cov, 0, (size_t)R.w * (size_t)R.h * 2);
        __builtin_memset(acc, 0, ((size_t)R.w + 2) * GFX_BAND * sizeof(int64_t));
        covctx cc = { cov, R.x, R.y, R.w };
        e = gfx_raster_sweep(&ras, GFX_NONZERO, acc, covrow, cov_cb, &cc);
    }
    if (!e && !solid && !cached) e = blur_backdrop(bd, levels, &base, &a);
    gfx_raster_free(&ras);
    gfx_path_free(&path);
    if (e) { release(&a); return e; }
    if (!solid && cache && !cached) {
        /* keep the new blur for next time */
        size_t sz = (size_t)base.w * (size_t)base.h * 6;
        if (cache->base && (cache->w != base.w || cache->h != base.h)) { cache->al.free(cache->base, cache->al.user); cache->base = 0; }
        if (!cache->base) { cache->al = *al; cache->base = al->alloc(sz, al->user); }
        if (cache->base) {
            __builtin_memcpy(cache->base, base.p, sz);
            cache->w = base.w; cache->h = base.h; cache->key = br; cache->levels = levels;
            cache->dirty = (gfx_irect){ 0, 0, 0, 0 };
            cache->valid = 1;
        }
    }

    /* the foreground, and the tint field for it */
    enum gfx_glass_fg fg = g->prefer;
    if (!solid) {
        extremes(&base, S, win, fb.emax, fb.emin, fb.tmax, fb.tmin);
        int32_t sox = ox - S.x, soy = oy - S.y;
        /* the choice goes by the text tokens only: accent text barely passes
         * even on the solid base, so it needs a near-solid tint either way
         * (the field below still keeps its floor) */
        uint32_t text = (g->tokens & (GFX_TOKEN_TEXT | GFX_TOKEN_TEXT2)) ? (g->tokens & (GFX_TOKEN_TEXT | GFX_TOKEN_TEXT2)) : GFX_TOKEN_TEXT;
        floorc fp, fo;
        floor_init(&fp, g, text, g->prefer);
        floor_init(&fo, g, text, (enum gfx_glass_fg)!g->prefer);
        double need_pref = requirement(&fp, S, &fb, sox, soy, rw, rh);
        double need_other = requirement(&fo, S, &fb, sox, soy, rw, rh);
        /* the theme's foreground stays unless, on average over the region,
         * it would need a heavy tint (> 0.6) and the other clearly less */
        int other_better = need_pref > 0.6 && need_other + 0.3 < need_pref;
        enum gfx_glass_fg want = other_better ? (enum gfx_glass_fg)!g->prefer : g->prefer;
        if (st) {
            if (!st->valid) { st->valid = 1; st->fg = want; st->pending = 0; }
            else if (want != st->fg) {
                if (!st->pending) { st->pending = 1; st->pending_since_ms = now_ms; }
                else if ((int32_t)(now_ms - st->pending_since_ms) < 0) st->pending_since_ms = now_ms; /* clock went back */
                else if (now_ms - st->pending_since_ms >= GFX_GLASS_HYSTERESIS_MS) { st->fg = want; st->pending = 0; }
            } else st->pending = 0;
            fg = st->fg;
        } else fg = want;
        floorc ff;
        floor_init(&ff, g, g->tokens, fg);
        requirement(&ff, S, &fb, sox, soy, rw, rh);
        finish_field(g, S, &fb, alpha);
    } else if (st) {
        st->valid = 1; st->fg = g->prefer; st->pending = 0;
    }
    gfx_color16 tok[GFX_TOKEN_COUNT], bcol;
    token_colours(fg, tok, &bcol);
    out->fg = fg;
    for (int k = 0; k < GFX_TOKEN_COUNT; k++) out->token[k] = tok[k];
    out->cached = cached;
    out->tokens = g->tokens ? g->tokens : GFX_TOKEN_TEXT;
    out->tint_min = 65535;
    out->tint_max = 0;
    uint16_t all_min = 65535, all_max = 0; /* over every covered pixel, for tiny regions */

    /* per pixel */
    double cx = R.x + R.w * 0.5, cy = R.y + R.h * 0.5, hw = R.w * 0.5, hh = R.h * 0.5;
    double rad = g->radius < 0 ? 0 : g->radius;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    double band = rad * 0.5 > 3.0 * g->scale ? rad * 0.5 : 3.0 * g->scale;
    double lens = lens_px(g);
    int32_t rim = (int32_t)(g->scale + 0.5) < 1 ? 1 : (int32_t)(g->scale + 0.5);
    /* pixels this far from every side are more than band, rim and 3 px inside
     * the outline (its corners reach at most 2.2 radii along an edge) */
    int32_t edge = (int32_t)__builtin_ceil(band + 2.2 * rad) + rim + 4;
    for (int32_t y = R.y; y < R.y + R.h; y++) {
        uint16_t *drow = (uint16_t *)(dst->data + (size_t)y * (size_t)dst->stride);
        for (int32_t x = R.x; x < R.x + R.w; x++) {
            uint32_t cv = cov[(size_t)(y - R.y) * (size_t)R.w + (size_t)(x - R.x)];
            if (!cv) continue;
            double px = x + 0.5, py = y + 0.5;
            /* well inside: no lens, no rim, so no need for the distance */
            int inner = x - R.x >= edge && R.x + R.w - 1 - x >= edge && y - R.y >= edge && R.y + R.h - 1 - y >= edge;
            double d = inner ? -edge : rrect_sdf(px, py, cx, cy, hw, hh, rad); /* < 0 inside */
            double col[3], a;
            if (solid) {
                a = 1.0;
                col[0] = col[1] = col[2] = 0;
            } else {
                double u = (px - br.x) / 4.0 - 0.5, v = (py - br.y) / 4.0 - 0.5;
                a = samplef(alpha, S.w, S.h, u - S.x, v - S.y);
                double off[3] = { 0, 0, 0 }, nx = 0, ny = 0;
                if (lens > 0 && -d < band) {
                    /* along the outline's normal, strongest at the rim */
                    double ex = rrect_sdf(px + 0.5, py, cx, cy, hw, hh, rad) - rrect_sdf(px - 0.5, py, cx, cy, hw, hh, rad);
                    double ey = rrect_sdf(px, py + 0.5, cx, cy, hw, hh, rad) - rrect_sdf(px, py - 0.5, cx, cy, hw, hh, rad);
                    double l = __builtin_sqrt(ex * ex + ey * ey);
                    if (l > 0) { nx = ex / l; ny = ey / l; }
                    double t = -d / band;            /* 0 at the rim .. 1 inside */
                    if (t < 0) t = 0;
                    double m = lens * (1 - t) * (1 - t), disp = 0.5 * g->scale * (1 - t);
                    off[0] = m + disp; /* dispersion fades with the lens: no step at the band's inner edge */
                    off[1] = m;
                    off[2] = m > disp ? m - disp : 0;
                }
                if (off[0] == 0 && off[1] == 0 && off[2] == 0) sample3(&base, u + nx * 0.0 / 4.0, v + ny * 0.0 / 4.0, col);
                else
                    for (int k = 0; k < 3; k++) {
                        /* sample from outwards: the edge pulls the outside in */
                        double su = u + nx * off[k] / 4.0, sv = v + ny * off[k] / 4.0;
                        col[k] = sample(&base, su, sv, k);
                    }
            }
            double bc[3] = { bcol.r, bcol.g, bcol.b }, gl[3];
            for (int k = 0; k < 3; k++) gl[k] = col[k] + (bc[k] - col[k]) * a;
            uint16_t ta = (uint16_t)(a * 65535.0 + 0.5);
            if (-d >= 3) { if (ta < out->tint_min) out->tint_min = ta; if (ta > out->tint_max) out->tint_max = ta; }
            if (ta < all_min) all_min = ta;
            if (ta > all_max) all_max = ta;
            if (-d < rim) {
                /* the rim: brighter where the edge faces up (the light) */
                double ey = rrect_sdf(px, py + 0.5, cx, cy, hw, hh, rad) - rrect_sdf(px, py - 0.5, cx, cy, hw, hh, rad);
                double ex = rrect_sdf(px + 0.5, py, cx, cy, hw, hh, rad) - rrect_sdf(px - 0.5, py, cx, cy, hw, hh, rad);
                double l = __builtin_sqrt(ex * ex + ey * ey);
                double up = l > 0 ? -ey / l : 0;
                double ra = 0.06 + 0.16 * (up > 0 ? up : 0);
                for (int k = 0; k < 3; k++) gl[k] = gl[k] + (65535.0 - gl[k]) * ra;
            }
            uint16_t *p = drow + 4 * x;
            for (int k = 0; k < 3; k++) {
                uint32_t gv = (uint32_t)(gl[k] < 0 ? 0 : gl[k] > 65535 ? 65535 : gl[k] + 0.5);
                p[k] = (uint16_t)(gfx_mul16(gv, cv) + gfx_mul16(p[k], 65535u - cv));
            }
            p[3] = (uint16_t)(cv + gfx_mul16(p[3], 65535u - cv));
        }
    }
    if (out->tint_max < out->tint_min) { out->tint_min = all_min; out->tint_max = all_max; }
    if (out->tint_max < out->tint_min) out->tint_min = out->tint_max = 0; /* nothing covered */
    release(&a);
    return GFX_OK;
}

int gfx_glass_render(const gfx_glass *g, const gfx_image *bd, gfx_irect br, int32_t sw, int32_t sh,
                     const gfx_image *dst, const gfx_irect *changed, gfx_glass_cache *cache, gfx_glass_state *st,
                     uint32_t now_ms, const gfx_allocator *al, gfx_glass_out *out) {
    if (out) __builtin_memset(out, 0, sizeof *out);
    int e = render(g, bd, br, sw, sh, dst, changed, cache, st, now_ms, al, out);
    /* a failed call may have skipped a change the cache needed to see */
    if (e && cache) cache->valid = 0;
    return e;
}

int gfx_glass_draw_fg(const gfx_image *dst, const gfx_glass_out *o, uint32_t token, const gfx_image *mask, int32_t x, int32_t y) {
    if (!dst || !o || !mask || gfx_image_check(dst) || dst->format != GFX_RGBA16 || gfx_image_check(mask) || mask->format != GFX_A8)
        return GFX_EINVAL;
    int k = token == GFX_TOKEN_TEXT ? 0 : token == GFX_TOKEN_TEXT2 ? 1 : token == GFX_TOKEN_ACCENT ? 2 : -1;
    if (k < 0 || !(o->tokens & token)) return GFX_EINVAL; /* the floor never checked it */
    gfx_color16 c = o->token[k];
    for (int32_t j = 0; j < mask->height; j++) {
        int64_t yy = (int64_t)y + j;
        if (yy < 0 || yy >= dst->height) continue;
        const uint8_t *m = mask->data + (size_t)j * (size_t)mask->stride;
        uint16_t *d = (uint16_t *)(dst->data + (size_t)yy * (size_t)dst->stride);
        for (int32_t i = 0; i < mask->width; i++) {
            int64_t xx = (int64_t)x + i;
            if (xx < 0 || xx >= dst->width || !m[i]) continue;
            uint32_t cv = m[i] * 257u, ic = 65535u - cv;
            uint16_t *p = d + 4 * xx;
            p[0] = (uint16_t)(gfx_mul16(c.r, cv) + gfx_mul16(p[0], ic));
            p[1] = (uint16_t)(gfx_mul16(c.g, cv) + gfx_mul16(p[1], ic));
            p[2] = (uint16_t)(gfx_mul16(c.b, cv) + gfx_mul16(p[2], ic));
            p[3] = (uint16_t)(gfx_mul16(c.a, cv) + gfx_mul16(p[3], ic));
        }
    }
    return GFX_OK;
}

void gfx_glass_cache_free(gfx_glass_cache *c) {
    if (c->base) c->al.free(c->base, c->al.user);
    c->base = 0;
    c->valid = 0;
    c->w = c->h = 0;
}
