/* c2o-gfx: the canvas: state, clips, paints and the draw calls. Our own
 * code.
 *
 * Every draw turns into coverage spans (the rasteriser, or a mask), then
 * per run of covered pixels: load the destination as RGBA16 linear,
 * shade the source (solid, image or gradient), blend, store. Pixels with
 * no coverage are never loaded or stored, so a draw changes nothing
 * outside its shape (even for 8-bit translucent pixels, whose round trip
 * through linear light may move by one code).
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

static void note(gfx_canvas *c, int e) {
    if (e && !c->error) c->error = e;
}

static int mfin(gfx_matrix m) {
    return gfx_isfinite(m.a) && gfx_isfinite(m.b) && gfx_isfinite(m.c) && gfx_isfinite(m.d) &&
           gfx_isfinite(m.e) && gfx_isfinite(m.f);
}

gfx_paint gfx_paint_solid(gfx_color16 col) {
    gfx_paint p;
    __builtin_memset(&p, 0, sizeof p);
    p.kind = GFX_PAINT_SOLID;
    p.color = col;
    p.matrix = gfx_matrix_identity();
    p.opacity = 65535;
    return p;
}

gfx_paint gfx_paint_image(const gfx_image *img, enum gfx_filter filter, gfx_matrix m) {
    gfx_paint p = gfx_paint_solid((gfx_color16){ 0, 0, 0, 0 });
    p.kind = GFX_PAINT_IMAGE;
    p.image = img;
    p.filter = filter;
    p.matrix = m;
    return p;
}

/* ---- init and state ---- */

static void release(gfx_canvas *c) {
    if (c->acc) c->al.free(c->acc, c->al.user);
    if (c->cov) c->al.free(c->cov, c->al.user);
    if (c->row) c->al.free(c->row, c->al.user);
    if (c->src) c->al.free(c->src, c->al.user);
    if (c->raster) {
        gfx_raster_free(c->raster);
        c->al.free(c->raster, c->al.user);
    }
    c->acc = 0; c->cov = c->row = c->src = 0; c->raster = 0;
}

int gfx_canvas_init(gfx_canvas *c, const gfx_image *target, const gfx_allocator *al) {
    __builtin_memset(c, 0, sizeof *c);
    if (!al || gfx_image_check(target)) return GFX_EINVAL;
    gfx_init();
    c->target = *target;
    c->al = *al;
    c->st.matrix = gfx_matrix_identity();
    c->st.clip = (gfx_irect){ 0, 0, target->width, target->height };
    size_t w = (size_t)(target->width > 0 ? target->width : 1);
    c->acc = al->alloc((w + 2) * GFX_BAND * sizeof *c->acc, al->user);
    if (c->acc) __builtin_memset(c->acc, 0, (w + 2) * GFX_BAND * sizeof *c->acc);
    c->cov = c->acc ? al->alloc(w * sizeof *c->cov, al->user) : 0;
    c->row = c->cov ? al->alloc(w * 8, al->user) : 0;
    c->src = c->row ? al->alloc(w * 8, al->user) : 0;
    c->raster = c->src ? al->alloc(sizeof(gfx_raster), al->user) : 0;
    if (!c->raster) { release(c); return GFX_ENOMEM; }
    gfx_raster_init(c->raster, al, c->st.clip);
    return GFX_OK;
}

void gfx_canvas_free(gfx_canvas *c) {
    if (c->st.mask_owned) c->al.free(c->st.mask, c->al.user);
    int stored = c->depth < GFX_SAVE_DEPTH ? c->depth : GFX_SAVE_DEPTH;
    for (int i = 0; i < stored; i++)
        if (c->saved[i].mask_owned) c->al.free(c->saved[i].mask, c->al.user);
    release(c);
    c->depth = 0;
    c->st.mask = 0;
    c->st.mask_owned = 0;
}

void gfx_save(gfx_canvas *c) {
    if (c->depth >= GFX_SAVE_DEPTH) { /* counted, not stored */
        note(c, GFX_ELIMIT);
        if (c->depth < (1 << 30)) c->depth++;
        return;
    }
    c->saved[c->depth++] = c->st;
    c->st.mask_owned = 0; /* the saved level keeps ownership */
}

void gfx_restore(gfx_canvas *c) {
    if (c->depth <= 0) return;
    if (c->depth > GFX_SAVE_DEPTH) { c->depth--; return; }
    if (c->st.mask_owned) c->al.free(c->st.mask, c->al.user);
    c->st = c->saved[--c->depth];
}

void gfx_set_matrix(gfx_canvas *c, gfx_matrix m) {
    if (!mfin(m)) { note(c, GFX_EINVAL); return; }
    c->st.matrix = m;
}

void gfx_concat(gfx_canvas *c, gfx_matrix m) {
    gfx_matrix r = gfx_matrix_mul(m, c->st.matrix);
    if (!mfin(m) || !mfin(r)) { note(c, GFX_EINVAL); return; } /* the old matrix stays */
    c->st.matrix = r;
}

static gfx_irect isect(gfx_irect a, gfx_irect b) {
    int64_t x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int64_t x1 = (int64_t)a.x + a.w < (int64_t)b.x + b.w ? (int64_t)a.x + a.w : (int64_t)b.x + b.w;
    int64_t y1 = (int64_t)a.y + a.h < (int64_t)b.y + b.h ? (int64_t)a.y + a.h : (int64_t)b.y + b.h;
    if (x1 <= x0 || y1 <= y0) return (gfx_irect){ (int32_t)x0, (int32_t)y0, 0, 0 };
    return (gfx_irect){ (int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0) };
}

void gfx_clip_rect(gfx_canvas *c, gfx_irect r) {
    if (r.w < 0 || r.h < 0) r.w = r.h = 0;
    c->st.clip = isect(c->st.clip, r);
}

/* ---- paints ---- */

typedef struct {
    gfx_canvas *c;
    const gfx_paint *p;
    enum gfx_blend blend;
    int solid;
    /* device -> paint space */
    double ia, ib, ic, id, ie, iff;
    uint16_t opacity;
    gfx_color16 lut[256];
    int lut_last; /* GFX_PAINT_* with a degenerate geometry: always the last stop */
    /* solid paints whose fully covered pixels are just the source: the
     * source already encoded in the target's format, written directly */
    int fast;
    uint8_t fastpx[8];
} shader;

static int stops_ok(const gfx_paint *p) {
    if (!p->stops || p->nstops < 1 || p->nstops > GFX_MAX_STOPS) return 0;
    for (int i = 0; i < p->nstops; i++) {
        float o = p->stops[i].offset;
        if (!gfx_isfinite(o) || o < 0 || o > 1) return 0;
        if (i && o < p->stops[i - 1].offset) return 0;
    }
    return 1;
}

/* A gradient's colour table: stops interpolated in non-premultiplied
 * linear light, then premultiplied. */
static void build_lut(shader *s) {
    const gfx_paint *p = s->p;
    for (int i = 0; i < 256; i++) {
        double t = i / 255.0;
        int k = 0;
        while (k < p->nstops && p->stops[k].offset < t) k++;
        uint32_t a, b;
        double f;
        if (k == 0) { a = b = p->stops[0].argb; f = 0; }
        else if (k == p->nstops) { a = b = p->stops[p->nstops - 1].argb; f = 0; }
        else {
            a = p->stops[k - 1].argb; b = p->stops[k].argb;
            double span = (double)p->stops[k].offset - p->stops[k - 1].offset;
            f = span > 0 ? (t - p->stops[k - 1].offset) / span : 1;
        }
        double ch[4];
        for (int j = 0; j < 4; j++) {
            int sh = j == 3 ? 24 : 16 - 8 * j;
            double va = j == 3 ? ((a >> sh) & 255) * 257.0 : gfx_dec8[(a >> sh) & 255];
            double vb = j == 3 ? ((b >> sh) & 255) * 257.0 : gfx_dec8[(b >> sh) & 255];
            ch[j] = va + (vb - va) * f;
        }
        uint32_t al = (uint32_t)(ch[3] + 0.5);
        al = gfx_mul16(al, s->opacity);
        s->lut[i].r = gfx_mul16((uint32_t)(ch[0] + 0.5), al);
        s->lut[i].g = gfx_mul16((uint32_t)(ch[1] + 0.5), al);
        s->lut[i].b = gfx_mul16((uint32_t)(ch[2] + 0.5), al);
        s->lut[i].a = (uint16_t)al;
    }
}

static int prepare(shader *s, gfx_canvas *c, const gfx_paint *p, enum gfx_blend blend) {
    __builtin_memset(s, 0, sizeof *s);
    s->c = c;
    s->p = p;
    s->blend = blend;
    if (!p || (unsigned)blend > GFX_BLEND_PLUS) return GFX_EINVAL;
    s->opacity = p->opacity;
    if (p->kind == GFX_PAINT_SOLID) {
        gfx_color16 col = p->color;
        if (col.r > col.a || col.g > col.a || col.b > col.a) return GFX_EINVAL; /* not premultiplied */
        col.r = gfx_mul16(col.r, s->opacity);
        col.g = gfx_mul16(col.g, s->opacity);
        col.b = gfx_mul16(col.b, s->opacity);
        col.a = gfx_mul16(col.a, s->opacity);
        uint16_t *d = c->src; /* spans are never wider than the clip */
        for (int32_t i = 0; i < c->st.clip.w; i++, d += 4) { d[0] = col.r; d[1] = col.g; d[2] = col.b; d[3] = col.a; }
        s->solid = 1;
        /* full coverage gives exactly the source for SRC, and for SRC_OVER
         * with an opaque source: skip the load and blend there */
        if (blend == GFX_BLEND_SRC || (blend == GFX_BLEND_SRC_OVER && col.a == 65535)) {
            gfx_image one = { s->fastpx, 1, 1, 8, c->target.format };
            uint16_t px[4] = { col.r, col.g, col.b, col.a };
            gfx_store_row(&one, 0, 0, 1, px, 0);
            s->fast = 1;
        }
        return GFX_OK;
    }
    if (!mfin(p->matrix)) return GFX_EINVAL;
    gfx_matrix inv;
    if (gfx_matrix_invert(gfx_matrix_mul(p->matrix, c->st.matrix), &inv)) return GFX_EINVAL;
    s->ia = inv.a; s->ib = inv.b; s->ic = inv.c; s->id = inv.d; s->ie = inv.e; s->iff = inv.f;
    switch (p->kind) {
    case GFX_PAINT_IMAGE:
        if (!p->image || gfx_image_check(p->image) || p->image->width < 1 || p->image->height < 1) return GFX_EINVAL;
        if ((unsigned)p->filter > GFX_BILINEAR) return GFX_EINVAL;
        return GFX_OK;
    case GFX_PAINT_LINEAR:
    case GFX_PAINT_RADIAL:
        if (!stops_ok(p)) return GFX_EINVAL;
        if (!gfx_isfinite(p->p0.x) || !gfx_isfinite(p->p0.y) || !gfx_isfinite(p->p1.x) || !gfx_isfinite(p->p1.y) ||
            !gfx_isfinite(p->radius)) return GFX_EINVAL;
        build_lut(s);
        if (p->kind == GFX_PAINT_LINEAR) s->lut_last = p->p0.x == p->p1.x && p->p0.y == p->p1.y;
        else s->lut_last = !(p->radius > 0);
        return GFX_OK;
    default:
        break;
    }
    return GFX_EINVAL;
}

/* One texel of the image as RGBA16, its coordinates clamped to the edge.
 * Opaque 8-bit pixels are decoded here; the rest go through the loader. */
static inline void texel(const gfx_image *im, int64_t x, int64_t y, uint16_t *out) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= im->width) x = im->width - 1;
    if (y >= im->height) y = im->height - 1;
    if (im->format == GFX_ARGB8888 || im->format == GFX_XRGB8888) {
        const uint8_t *q = im->data + (size_t)y * (size_t)im->stride + (size_t)x * 4;
        if (q[3] == 255 || im->format == GFX_XRGB8888) {
            out[0] = gfx_dec8[q[2]]; out[1] = gfx_dec8[q[1]]; out[2] = gfx_dec8[q[0]]; out[3] = 65535;
            return;
        }
    }
    gfx_load_row(out, im, (int32_t)x, (int32_t)y, 1);
}

static int64_t clampfloor(double v) {
    if (v != v) return 0;
    if (v < -1e9) return -1000000000;
    if (v > 1e9) return 1000000000;
    return (int64_t)__builtin_floor(v);
}

/* An image drawn at a whole-pixel offset: every device pixel centre falls
 * on a texel centre, so nearest and bilinear both give that texel, and a
 * row of the source can be loaded at once. Same bits as the general path. */
static int int_offset(const shader *s, int64_t *ox, int64_t *oy) {
    if (s->ia != 1 || s->ib != 0 || s->ic != 0 || s->id != 1) return 0;
    if (s->ie != __builtin_floor(s->ie) || s->iff != __builtin_floor(s->iff)) return 0;
    if (s->ie < -1e9 || s->ie > 1e9 || s->iff < -1e9 || s->iff > 1e9) return 0;
    *ox = (int64_t)s->ie;
    *oy = (int64_t)s->iff;
    return 1;
}

static void shade_rows(shader *s, int32_t x, int32_t y, int32_t n, int64_t ox, int64_t oy) {
    const gfx_image *im = s->p->image;
    uint16_t *d = s->c->src;
    int64_t ty = y + oy;
    if (ty < 0) ty = 0;
    if (ty >= im->height) ty = im->height - 1;
    int64_t tx0 = x + ox; /* texel of pixel 0 */
    int32_t i = 0;
    for (; i < n && tx0 + i < 0; i++) texel(im, 0, ty, d + 4 * i);
    int64_t inside = im->width - (tx0 + i);
    int32_t m = inside <= 0 ? 0 : inside < n - i ? (int32_t)inside : n - i;
    if (m > 0) gfx_load_row(d + 4 * i, im, (int32_t)(tx0 + i), (int32_t)ty, m);
    for (i += m; i < n; i++) texel(im, im->width - 1, ty, d + 4 * i);
    if (s->opacity != 65535)
        for (int32_t k = 0; k < 4 * n; k++) d[k] = gfx_mul16(d[k], s->opacity);
}

/* Fill s->c->src[0 .. n) for device pixels x .. x+n-1 of row y. */
static void shade(shader *s, int32_t x, int32_t y, int32_t n) {
    const gfx_paint *p = s->p;
    uint16_t *d = s->c->src;
    int64_t ox, oy;
    if (p->kind == GFX_PAINT_IMAGE && int_offset(s, &ox, &oy)) { shade_rows(s, x, y, n, ox, oy); return; }
    double px0 = x + 0.5, py = y + 0.5;
    /* paint-space position of pixel i: (u0 + i*ia, v0 + i*ib), multiplied,
     * not accumulated, so every pixel gets the same value whatever the span */
    double u0 = s->ia * px0 + s->ic * py + s->ie, v0 = s->ib * px0 + s->id * py + s->iff;
    double lin_t0 = 0, lin_dt = 0;
    if (p->kind == GFX_PAINT_LINEAR && !s->lut_last) {
        double dx = (double)p->p1.x - p->p0.x, dy = (double)p->p1.y - p->p0.y, l2 = dx * dx + dy * dy;
        lin_t0 = ((u0 - p->p0.x) * dx + (v0 - p->p0.y) * dy) / l2;
        lin_dt = (s->ia * dx + s->ib * dy) / l2;
    }
    for (int32_t i = 0; i < n; i++, d += 4) {
        double u = u0 + s->ia * i;
        double v = v0 + s->ib * i;
        if (p->kind == GFX_PAINT_IMAGE) {
            if (p->filter == GFX_NEAREST) {
                texel(p->image, clampfloor(u), clampfloor(v), d);
            } else {
                /* clamp first: far outside, every pixel is an edge texel anyway */
                double fu = u - 0.5, fv = v - 0.5;
                fu = fu != fu ? 0 : fu < -1e9 ? -1e9 : fu > 1e9 ? 1e9 : fu;
                fv = fv != fv ? 0 : fv < -1e9 ? -1e9 : fv > 1e9 ? 1e9 : fv;
                int64_t x0 = (int64_t)__builtin_floor(fu), y0 = (int64_t)__builtin_floor(fv);
                uint32_t wx = (uint32_t)((fu - (double)x0) * 256.0 + 0.5), wy = (uint32_t)((fv - (double)y0) * 256.0 + 0.5);
                if (wx > 256) wx = 256;
                if (wy > 256) wy = 256;
                uint16_t t00[4], t10[4], t01[4], t11[4];
                texel(p->image, x0, y0, t00);
                texel(p->image, x0 + 1, y0, t10);
                texel(p->image, x0, y0 + 1, t01);
                texel(p->image, x0 + 1, y0 + 1, t11);
                for (int k = 0; k < 4; k++) {
                    uint32_t top = t00[k] * (256u - wx) + t10[k] * wx;   /* <= 65535 * 256 */
                    uint32_t bot = t01[k] * (256u - wx) + t11[k] * wx;
                    uint64_t v2 = (uint64_t)top * (256u - wy) + (uint64_t)bot * wy;
                    d[k] = (uint16_t)((v2 + 32768u) >> 16);
                }
            }
            if (s->opacity != 65535)
                for (int k = 0; k < 4; k++) d[k] = gfx_mul16(d[k], s->opacity);
        } else {
            double t;
            if (s->lut_last) t = 1;
            else if (p->kind == GFX_PAINT_LINEAR) {
                t = lin_t0 + lin_dt * i;
            } else {
                double dx = u - p->p0.x, dy = v - p->p0.y;
                t = __builtin_sqrt(dx * dx + dy * dy) / p->radius;
            }
            int idx = t != t ? 0 : t <= 0 ? 0 : t >= 1 ? 255 : (int)(t * 255.0 + 0.5);
            gfx_color16 c = s->lut[idx];
            d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = c.a;
        }
    }
}

/* ---- spans ---- */

/* n copies of one pixel of bpp bytes. */
static void fill_px(uint8_t *q, const uint8_t *px, int bpp, int32_t n) {
    if (bpp == 1) { __builtin_memset(q, px[0], (size_t)n); return; }
    if (bpp == 4) {
        uint32_t v;
        __builtin_memcpy(&v, px, 4);
        for (int32_t k = 0; k < n; k++, q += 4) __builtin_memcpy(q, &v, 4);
        return;
    }
    uint64_t v;
    __builtin_memcpy(&v, px, 8);
    for (int32_t k = 0; k < n; k++, q += 8) __builtin_memcpy(q, &v, 8);
}

/* Blend the source into the target where cov[] is non-zero. */
static void apply(shader *s, int32_t y, int32_t x, int32_t n, uint16_t *cov) {
    gfx_canvas *c = s->c;
    if (c->st.mask) {
        const uint8_t *m = c->st.mask + (size_t)y * (size_t)c->target.width + (size_t)x;
        for (int32_t i = 0; i < n; i++) cov[i] = gfx_mul16(cov[i], m[i] * 257u);
    }
    int32_t i = 0;
    if (s->fast) {
        int bpp = gfx_bytes_per_pixel(c->target.format);
        uint8_t *row = c->target.data + (size_t)y * (size_t)c->target.stride;
        while (i < n) {
            while (i < n && cov[i] == 0) i++;
            int32_t j = i;
            if (j < n && cov[j] == 65535) {
                while (j < n && cov[j] == 65535) j++;
                uint8_t *q = row + (size_t)(x + i) * (size_t)bpp;
                fill_px(q, s->fastpx, bpp, j - i);
            } else {
                while (j < n && cov[j] != 0 && cov[j] != 65535) j++;
                if (j > i) {
                    int32_t len = j - i;
                    gfx_load_row(c->row, &c->target, x + i, y, len);
                    gfx_blend_row(c->row, c->src, cov + i, len, s->blend);
                    gfx_store_row(&c->target, x + i, y, len, c->row, 0);
                }
            }
            i = j;
        }
        return;
    }
    while (i < n) {
        while (i < n && cov[i] == 0) i++;
        int32_t j = i;
        while (j < n && cov[j] != 0) j++;
        if (j > i) {
            int32_t len = j - i;
            gfx_load_row(c->row, &c->target, x + i, y, len);
            if (!s->solid) shade(s, x + i, y, len);
            gfx_blend_row(c->row, c->src, cov + i, len, s->blend);
            gfx_store_row(&c->target, x + i, y, len, c->row, 0);
        }
        i = j;
    }
}

static void span_cb(void *ctx, int32_t y, int32_t x, int32_t n, const uint16_t *cov) {
    shader *s = ctx;
    /* the sweep hands us its own buffer; we may scale it in place */
    apply(s, y, x, n, (uint16_t *)cov);
}

static void sweep(gfx_canvas *c, shader *s, enum gfx_fill_rule rule) {
    gfx_raster *r = c->raster;
    int e = gfx_raster_sweep(r, rule, c->acc, c->cov, span_cb, s);
    note(c, e);
}

static int begin(gfx_canvas *c, shader *s, const gfx_paint *paint, enum gfx_blend blend) {
    int e = prepare(s, c, paint, blend);
    if (e) { note(c, e); return 0; }
    if (c->st.clip.w <= 0 || c->st.clip.h <= 0) return 0;
    gfx_raster_reset(c->raster, c->st.clip);
    return 1;
}

void gfx_fill_path(gfx_canvas *c, const gfx_path *p, enum gfx_fill_rule rule,
                   const gfx_paint *paint, enum gfx_blend blend) {
    shader s;
    if (!p || (unsigned)rule > GFX_EVENODD) { note(c, GFX_EINVAL); return; }
    if (p->error) { note(c, p->error); return; }
    if (!begin(c, &s, paint, blend)) return;
    gfx_raster_add_path(c->raster, p, c->st.matrix);
    sweep(c, &s, rule);
}

void gfx_stroke_path(gfx_canvas *c, const gfx_path *p, const gfx_stroke *st,
                     const gfx_paint *paint, enum gfx_blend blend) {
    shader s;
    if (!p || !st) { note(c, GFX_EINVAL); return; }
    if (p->error) { note(c, p->error); return; }
    if (!gfx_isfinite(st->width) || !gfx_isfinite(st->miter_limit) || (unsigned)st->cap > GFX_CAP_ROUND ||
        (unsigned)st->join > GFX_JOIN_ROUND) { note(c, GFX_EINVAL); return; }
    if (!begin(c, &s, paint, blend)) return;
    gfx_raster_add_stroke(c->raster, p, c->st.matrix, st);
    sweep(c, &s, GFX_NONZERO);
}

/* A rectangle through a matrix, straight into the rasteriser. */
static void add_rect(gfx_raster *r, gfx_matrix m, double x, double y, double w, double h) {
    double px[4] = { x, x + w, x + w, x }, py[4] = { y, y, y + h, y + h }, dx[4], dy[4];
    for (int i = 0; i < 4; i++) {
        dx[i] = (double)m.a * px[i] + (double)m.c * py[i] + m.e;
        dy[i] = (double)m.b * px[i] + (double)m.d * py[i] + m.f;
    }
    for (int i = 0; i < 4; i++) gfx_raster_line_d(r, dx[i], dy[i], dx[(i + 1) & 3], dy[(i + 1) & 3]);
}

void gfx_fill_rect(gfx_canvas *c, float x, float y, float w, float h,
                   const gfx_paint *paint, enum gfx_blend blend) {
    shader s;
    if (!gfx_isfinite(x) || !gfx_isfinite(y) || !gfx_isfinite(w) || !gfx_isfinite(h) || !mfin(c->st.matrix)) {
        note(c, GFX_EINVAL);
        return;
    }
    if (!begin(c, &s, paint, blend)) return;
    add_rect(c->raster, c->st.matrix, x, y, w, h);
    sweep(c, &s, GFX_NONZERO);
}

void gfx_draw_image(gfx_canvas *c, const gfx_image *img, gfx_matrix m,
                    enum gfx_filter filter, uint16_t opacity, enum gfx_blend blend) {
    if (!img || gfx_image_check(img) || !mfin(m) || !mfin(gfx_matrix_mul(m, c->st.matrix))) { note(c, GFX_EINVAL); return; }
    gfx_paint p = gfx_paint_image(img, filter, m);
    p.opacity = opacity;
    shader s;
    if (!begin(c, &s, &p, blend)) return;
    add_rect(c->raster, gfx_matrix_mul(m, c->st.matrix), 0, 0, img->width, img->height);
    sweep(c, &s, GFX_NONZERO);
}

void gfx_fill_mask(gfx_canvas *c, const gfx_image *mask, int32_t x, int32_t y,
                   const gfx_paint *paint, enum gfx_blend blend) {
    if (!mask || gfx_image_check(mask) || mask->format != GFX_A8) { note(c, GFX_EINVAL); return; }
    shader s;
    if (!begin(c, &s, paint, blend)) return;
    gfx_irect r = isect(c->st.clip, (gfx_irect){ x, y, mask->width, mask->height });
    for (int32_t row = r.y; row < r.y + r.h; row++) {
        const uint8_t *m = mask->data + (size_t)(row - y) * (size_t)mask->stride + (size_t)(r.x - x);
        for (int32_t i = 0; i < r.w; i++) c->cov[i] = (uint16_t)(m[i] * 257u);
        apply(&s, row, r.x, r.w, c->cov);
    }
}

void gfx_clear(gfx_canvas *c, gfx_color16 color) {
    if (color.r > color.a || color.g > color.a || color.b > color.a) { note(c, GFX_EINVAL); return; }
    gfx_irect r = c->st.clip;
    if (r.w <= 0 || r.h <= 0) return;
    uint16_t *d = c->row;
    for (int32_t i = 0; i < r.w; i++, d += 4) { d[0] = color.r; d[1] = color.g; d[2] = color.b; d[3] = color.a; }
    for (int32_t row = r.y; row < r.y + r.h; row++) gfx_store_row(&c->target, r.x, row, r.w, c->row, 0);
}

/* ---- path clips ---- */

typedef struct { uint8_t *m; int32_t w; } maskctx;

static void mask_cb(void *ctx, int32_t y, int32_t x, int32_t n, const uint16_t *cov) {
    maskctx *k = ctx;
    uint8_t *d = k->m + (size_t)y * (size_t)k->w + (size_t)x;
    for (int32_t i = 0; i < n; i++) d[i] = (uint8_t)(((uint32_t)cov[i] * 255u + 32767u) / 65535u);
}

/* A clip that can't be made clips everything (it fails closed): a draw
 * meant to stay inside a shape never escapes it because of an error. */
static void clip_fail(gfx_canvas *c, int e) {
    note(c, e);
    c->st.clip.w = c->st.clip.h = 0;
}

void gfx_clip_path(gfx_canvas *c, const gfx_path *p, enum gfx_fill_rule rule) {
    if (!p || (unsigned)rule > GFX_EVENODD) { clip_fail(c, GFX_EINVAL); return; }
    if (p->error) { clip_fail(c, p->error); return; }
    size_t sz = (size_t)c->target.width * (size_t)c->target.height;
    uint8_t *m = c->al.alloc(sz ? sz : 1, c->al.user);
    if (!m) { clip_fail(c, GFX_ENOMEM); return; }
    __builtin_memset(m, 0, sz);
    gfx_raster_reset(c->raster, c->st.clip);
    gfx_raster_add_path(c->raster, p, c->st.matrix);
    maskctx k = { m, c->target.width };
    int e = c->st.clip.w > 0 && c->st.clip.h > 0 ? gfx_raster_sweep(c->raster, rule, c->acc, c->cov, mask_cb, &k) : GFX_OK;
    if (e) { c->al.free(m, c->al.user); clip_fail(c, e); return; }
    if (c->st.mask)
        for (size_t i = 0; i < sz; i++) m[i] = (uint8_t)((m[i] * (uint32_t)c->st.mask[i] + 127u) / 255u);
    if (c->st.mask_owned) c->al.free(c->st.mask, c->al.user);
    c->st.mask = m;
    c->st.mask_owned = 1;
}
