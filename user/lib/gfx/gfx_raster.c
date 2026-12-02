/* c2o-gfx: the coverage rasteriser. Our own code, from the geometry of
 * signed area:
 *
 * A closed outline is a set of directed lines. Within one pixel row, a
 * piece of line of height h (signed by its direction) adds coverage to
 * every pixel to its right: inside the pixel column it crosses, the
 * fraction of the pixel right of the piece; in every column after that,
 * all of h. So each piece writes two numbers into an accumulation row
 * (its own column gets the "right of me" part, the next column the rest),
 * and a running sum along the row turns them into coverage. Pieces that
 * cross several columns are split at the column boundaries. Nonzero
 * coverage is min(|sum|, 1); even-odd folds the sum into a triangle wave.
 * (Exact for outlines that don't overlap themselves inside one pixel;
 * where they do, this is the usual approximation.)
 *
 * Exactness: y is snapped to 1/256 pixel (24.8 fixed point), so each
 * piece's height is an integer and every row's pieces sum to exactly zero
 * for a closed outline. Each piece's contributions are rounded with a
 * running total, so they add up to exactly height * 256 too: no coverage
 * ever leaks along a row. Units: one fully covered pixel = 65536.
 *
 * Lines are clipped in y to one pixel around the clip (rows outside can't
 * change rows inside). In x nothing is clipped: the part of a piece left
 * of the clip adds its whole height to the first column, and the part
 * right of it can't reach any pixel we report, so it is dropped. Curves
 * are flattened in device space to GFX_FLATTEN_TOL; a curve whose control
 * points all lie above, below, left or right of the clip is replaced by
 * its chord, which crosses each row the same net number of times.
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

void gfx_raster_init(gfx_raster *r, const gfx_allocator *al, gfx_irect clip) {
    __builtin_memset(r, 0, sizeof *r);
    r->al = *al;
    gfx_raster_reset(r, clip);
}

void gfx_raster_reset(gfx_raster *r, gfx_irect clip) {
    r->n = 0;
    r->error = GFX_OK;
    r->clip = clip;
    r->ymin = 0x7fffffff;
    r->ymax = -0x7fffffff;
}

void gfx_raster_free(gfx_raster *r) {
    if (r->e) r->al.free(r->e, r->al.user);
    r->e = 0;
    r->n = r->cap = 0;
}

static void push(gfx_raster *r, double x0, int32_t y0, double x1, int32_t y1) {
    if (r->error) return;
    if (r->n == r->cap) {
        if (r->cap >= GFX_MAX_EDGES) { r->error = GFX_ELIMIT; return; }
        uint32_t cap = r->cap ? r->cap * 2 : 64;
        gfx_edge *n = r->al.alloc((size_t)cap * sizeof *n, r->al.user);
        if (!n) { r->error = GFX_ENOMEM; return; }
        if (r->n) __builtin_memcpy(n, r->e, (size_t)r->n * sizeof *n);
        if (r->e) r->al.free(r->e, r->al.user);
        r->e = n;
        r->cap = cap;
    }
    r->e[r->n++] = (gfx_edge){ x0, x1, y0, y1 };
    int32_t lo = y0 < y1 ? y0 : y1, hi = y0 < y1 ? y1 : y0;
    if (lo < r->ymin) r->ymin = lo;
    if (hi > r->ymax) r->ymax = hi;
}

static int dfin(double v) { return v == v && v - v == 0; }

/* A line in device pixels (doubles), relative to nothing. */
static void line_d(gfx_raster *r, double x0, double y0, double x1, double y1) {
    if (r->error) return;
    if (!dfin(x0) || !dfin(y0) || !dfin(x1) || !dfin(y1)) return;
    x0 -= r->clip.x; x1 -= r->clip.x;
    y0 -= r->clip.y; y1 -= r->clip.y;
    if (y0 == y1) return;
    double top = -1.0, bot = (double)r->clip.h + 1.0;
    if ((y0 < top && y1 < top) || (y0 > bot && y1 > bot)) return;
    double ox0 = x0, oy0 = y0, dx = x1 - x0, dy = y1 - y0;
    if (y0 < top) { x0 = ox0 + dx * (top - oy0) / dy; y0 = top; }
    else if (y0 > bot) { x0 = ox0 + dx * (bot - oy0) / dy; y0 = bot; }
    if (y1 < top) { x1 = ox0 + dx * (top - oy0) / dy; y1 = top; }
    else if (y1 > bot) { x1 = ox0 + dx * (bot - oy0) / dy; y1 = bot; }
    int32_t iy0 = (int32_t)__builtin_floor(y0 * 256.0 + 0.5);
    int32_t iy1 = (int32_t)__builtin_floor(y1 * 256.0 + 0.5);
    if (iy0 == iy1) return;
    push(r, x0, iy0, x1, iy1);
}

void gfx_raster_line(gfx_raster *r, float x0, float y0, float x1, float y1) {
    line_d(r, x0, y0, x1, y1);
}

void gfx_raster_line_d(gfx_raster *r, double x0, double y0, double x1, double y1) {
    line_d(r, x0, y0, x1, y1);
}

/* ---- flattening ---- */

typedef struct { double x, y; } dpt;

static dpt xf(gfx_matrix m, gfx_point p) {
    return (dpt){ (double)m.a * p.x + (double)m.c * p.y + m.e, (double)m.b * p.x + (double)m.d * p.y + m.f };
}

/* Is the curve's hull entirely outside the clip (so its chord will do)? */
static int hull_outside(const gfx_raster *r, const dpt *q, int n) {
    double x0 = r->clip.x, x1 = (double)r->clip.x + r->clip.w, y0 = r->clip.y, y1 = (double)r->clip.y + r->clip.h;
    int left = 1, right = 1, above = 1, below = 1;
    for (int i = 0; i < n; i++) {
        if (q[i].x >= x0) left = 0;
        if (q[i].x <= x1) right = 0;
        if (q[i].y >= y0) above = 0;
        if (q[i].y <= y1) below = 0;
    }
    return left || right || above || below;
}

static double hyp(double x, double y) { return __builtin_sqrt(x * x + y * y); }

static void curve(gfx_raster *r, const dpt *q, int n) {
    if (hull_outside(r, q, n)) { line_d(r, q[0].x, q[0].y, q[n - 1].x, q[n - 1].y); return; }
    double dd, steps;
    if (n == 3) {
        dd = hyp(q[0].x - 2 * q[1].x + q[2].x, q[0].y - 2 * q[1].y + q[2].y);
        steps = __builtin_sqrt(dd / (4.0 * GFX_FLATTEN_TOL));
    } else {
        double a = hyp(q[0].x - 2 * q[1].x + q[2].x, q[0].y - 2 * q[1].y + q[2].y);
        double b = hyp(q[1].x - 2 * q[2].x + q[3].x, q[1].y - 2 * q[2].y + q[3].y);
        dd = a > b ? a : b;
        steps = __builtin_sqrt(0.75 * dd / GFX_FLATTEN_TOL);
    }
    int k = steps != steps ? 1 : steps > GFX_MAX_CURVE_STEPS ? GFX_MAX_CURVE_STEPS : (int)__builtin_ceil(steps);
    if (k < 1) k = 1;
    dpt prev = q[0];
    for (int i = 1; i <= k; i++) {
        double t = (double)i / k, u = 1 - t;
        dpt p;
        if (i == k) p = q[n - 1];
        else if (n == 3) {
            p.x = u * u * q[0].x + 2 * u * t * q[1].x + t * t * q[2].x;
            p.y = u * u * q[0].y + 2 * u * t * q[1].y + t * t * q[2].y;
        } else {
            p.x = u * u * u * q[0].x + 3 * u * u * t * q[1].x + 3 * u * t * t * q[2].x + t * t * t * q[3].x;
            p.y = u * u * u * q[0].y + 3 * u * u * t * q[1].y + 3 * u * t * t * q[2].y + t * t * t * q[3].y;
        }
        line_d(r, prev.x, prev.y, p.x, p.y);
        prev = p;
    }
}

void gfx_raster_add_path(gfx_raster *r, const gfx_path *p, gfx_matrix m) {
    if (r->error) return;
    if (p->error) { r->error = p->error; return; }
    if (!gfx_isfinite(m.a) || !gfx_isfinite(m.b) || !gfx_isfinite(m.c) || !gfx_isfinite(m.d) ||
        !gfx_isfinite(m.e) || !gfx_isfinite(m.f)) { r->error = GFX_EINVAL; return; }
    if ((p->nverbs && !p->verbs) || (p->npts && !p->pts)) { r->error = GFX_EINVAL; return; }
    uint32_t pi = 0;
    dpt cur = { 0, 0 }, start = { 0, 0 };
    int open = 0;
    for (uint32_t v = 0; v < p->nverbs && !r->error; v++) {
        uint8_t vb = p->verbs[v];
        int np = vb == GFX_MOVE || vb == GFX_LINE ? 1 : vb == GFX_QUAD ? 2 : vb == GFX_CUBIC ? 3 : 0;
        if (pi + (uint32_t)np > p->npts) { r->error = GFX_EINVAL; return; }
        dpt q[4];
        q[0] = cur;
        for (int i = 0; i < np; i++) {
            q[i + 1] = xf(m, p->pts[pi + (uint32_t)i]);
            if (!dfin(q[i + 1].x) || !dfin(q[i + 1].y)) { r->error = GFX_EINVAL; return; }
        }
        pi += (uint32_t)np;
        if (!open && vb != GFX_MOVE && vb != GFX_CLOSE) { start = cur; open = 1; } /* hand-written paths */
        switch (vb) {
        case GFX_MOVE:
            if (open) line_d(r, cur.x, cur.y, start.x, start.y);
            cur = start = q[1];
            open = 1;
            break;
        case GFX_LINE: line_d(r, cur.x, cur.y, q[1].x, q[1].y); cur = q[1]; break;
        case GFX_QUAD: curve(r, q, 3); cur = q[2]; break;
        case GFX_CUBIC: curve(r, q, 4); cur = q[3]; break;
        case GFX_CLOSE:
            if (open) line_d(r, cur.x, cur.y, start.x, start.y);
            cur = start;
            open = 0;
            break;
        default: r->error = GFX_EINVAL; return;
        }
    }
    if (open) line_d(r, cur.x, cur.y, start.x, start.y);
}

/* ---- accumulation and the sweep ---- */

typedef struct {
    int64_t *a;        /* this row of the accumulation buffer */
    int32_t w;
    double s;          /* exact running total of this piece */
    int64_t emitted;   /* what has been written so far (rounded) */
    int32_t *lo, *hi;
    uint8_t *right;    /* something was dropped right of the clip */
} piece;

static void emit(piece *p, int32_t cell, double v) {
    p->s += v;
    int64_t t = (int64_t)__builtin_floor(p->s + 0.5);
    p->a[cell] += t - p->emitted;
    p->emitted = t;
    if (cell < *p->lo) *p->lo = cell;
    if (cell > *p->hi) *p->hi = cell;
}

static int32_t floordiv256(int32_t v) { return v >= 0 ? v / 256 : -((-v + 255) / 256); }

/* One row piece from x0 to x1 (pixels, relative), signed height hd (1/256). */
static void row_piece(piece *p, double x0, double x1, int32_t hd) {
    double total = (double)hd * 256.0;
    int32_t w = p->w;
    p->s = 0;
    p->emitted = 0;
    if (x0 > x1) { double t = x0; x0 = x1; x1 = t; }
    double len = x1 - x0;
    if (len == 0) {
        if (x0 < 0) { emit(p, 0, total); return; }
        if (x0 >= w) { *p->right = 1; return; }
        int32_t c = (int32_t)x0;
        double f = x0 - c;
        emit(p, c, total * (1 - f));
        if (c + 1 < w) emit(p, c + 1, total * f); else *p->right = 1;
        return;
    }
    double xs = x0;
    if (x0 < 0) {
        double e = x1 < 0 ? x1 : 0;
        emit(p, 0, total * ((e - x0) / len));
        xs = 0;
        if (x1 <= 0) return;
    }
    double xe = x1 < (double)w ? x1 : (double)w;
    if (x1 > (double)w) *p->right = 1;
    if (xs >= xe) return;
    int32_t c = (int32_t)xs;
    for (; c < w && (double)c < xe; c++) {
        double u = xs > c ? xs : (double)c;
        double v = xe < c + 1.0 ? xe : c + 1.0;
        if (v <= u) continue;
        double share = total * ((v - u) / len);
        double m = (u + v) * 0.5 - c;
        emit(p, c, share * (1 - m));
        if (c + 1 < w) emit(p, c + 1, share * m); else *p->right = 1;
    }
}

int gfx_raster_sweep(gfx_raster *r, enum gfx_fill_rule rule, int64_t *acc, uint16_t *cov,
                     gfx_span_fn fn, void *ctx) {
    if (r->error) return r->error;
    int32_t W = r->clip.w, H = r->clip.h;
    if (!r->n || W <= 0 || H <= 0) return GFX_OK;
    int32_t rmin = floordiv256(r->ymin), rmax = floordiv256(r->ymax + 255);
    if (rmin < 0) rmin = 0;
    if (rmax > H) rmax = H;
    /* Refuse a draw that would take too long (a compositor can't stall):
     * the work is about the rows and columns each line crosses, plus one
     * pass over the lines per band, plus the rows' spans. */
    {
        double work = (double)(rmax - rmin) * W + (double)r->n * ((rmax - rmin) / GFX_BAND + 1);
        for (uint32_t k = 0; k < r->n && work <= GFX_MAX_WORK; k++) {
            const gfx_edge *e = &r->e[k];
            double dy = (double)(e->y1 > e->y0 ? e->y1 - e->y0 : e->y0 - e->y1) / 256.0;
            double dx = e->x1 > e->x0 ? e->x1 - e->x0 : e->x0 - e->x1;
            work += (dy < H ? dy : H) + (dx < W ? dx : W) + 2;
        }
        if (work > GFX_MAX_WORK) return GFX_ELIMIT;
    }
    int32_t stride = W + 2;
    for (int32_t by = rmin; by < rmax; by += GFX_BAND) {
        int32_t bh = rmax - by < GFX_BAND ? rmax - by : GFX_BAND;
        int32_t lo[GFX_BAND], hi[GFX_BAND];
        uint8_t right[GFX_BAND];
        for (int32_t i = 0; i < bh; i++) { lo[i] = W + 2; hi[i] = -1; right[i] = 0; }
        /* acc is all zero here: the caller hands it over zeroed, and each row
         * is cleared below as it is read */
        int32_t band0 = by * 256, band1 = (by + bh) * 256;
        for (uint32_t k = 0; k < r->n; k++) {
            const gfx_edge *e = &r->e[k];
            int32_t ya = e->y0, yb = e->y1, hdir = 1;
            double xa = e->x0, xb = e->x1;
            if (ya > yb) { int32_t t = ya; ya = yb; yb = t; double tx = xa; xa = xb; xb = tx; hdir = -1; }
            if (yb <= band0 || ya >= band1) continue;
            double slope = (xb - xa) / (double)(yb - ya);
            int32_t r0 = floordiv256(ya), r1 = floordiv256(yb + 255);
            if (r0 < by) r0 = by;
            if (r1 > by + bh) r1 = by + bh;
            for (int32_t row = r0; row < r1; row++) {
                int32_t yt = ya > row * 256 ? ya : row * 256;
                int32_t ybt = yb < (row + 1) * 256 ? yb : (row + 1) * 256;
                if (ybt <= yt) continue;
                int32_t i = row - by;
                piece p = { acc + (size_t)i * (size_t)stride, W, 0, 0, &lo[i], &hi[i], &right[i] };
                row_piece(&p, xa + (yt - ya) * slope, xa + (ybt - ya) * slope, (ybt - yt) * hdir);
            }
        }
        for (int32_t i = 0; i < bh; i++) {
            if (hi[i] < 0) continue;
            int64_t *a = acc + (size_t)i * (size_t)stride;
            int32_t x0 = lo[i], x1 = right[i] ? W - 1 : (hi[i] < W ? hi[i] : W - 1);
            if (x0 > x1) { __builtin_memset(a + x0, 0, (size_t)(hi[i] - x0 + 1) * sizeof *a); continue; }
            int64_t run = 0;
            for (int32_t x = x0; x <= x1; x++) {
                run += a[x];
                a[x] = 0;
                uint64_t v = (uint64_t)(run < 0 ? -run : run);
                if (rule == GFX_EVENODD) {
                    v &= 0x1FFFFu;
                    if (v > 65536u) v = 131072u - v;
                }
                cov[x - x0] = (uint16_t)(v >= 65536u ? 65535u : v);
            }
            if (hi[i] > x1) __builtin_memset(a + x1 + 1, 0, (size_t)(hi[i] - x1) * sizeof *a);
            fn(ctx, r->clip.y + by + i, r->clip.x + x0, x1 - x0 + 1, cov);
        }
    }
    return GFX_OK;
}
