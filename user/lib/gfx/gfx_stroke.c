/* c2o-gfx: strokes. Our own code, from plane geometry.
 *
 * A path is flattened in user space (to a tolerance scaled by the
 * matrix), then each subpath's outline is built as closed contours and
 * filled NONZERO:
 * - an open subpath is one contour: its left side (offset by +w/2 along
 *   each segment's normal), the end cap, its right side walked back, the
 *   start cap;
 * - a closed subpath is two loops, one per side, in opposite directions,
 *   so the band between them has winding 1 and the inside 0;
 * - on the outer side of a turn the join goes between the two offsets: a
 *   bevel (nothing), a miter tip p + (o0 + o1) / (1 + d0.d1) (its length
 *   over w/2 is sqrt(2 / (1 + cos turn)); over the limit, a bevel), or
 *   arc points on the pen's circle;
 * - on the inner side the two offset lines meet at their crossing point
 *   when it lies within half of each segment (an exact inner corner, so
 *   antialiased edges don't overlap there); otherwise the contour pivots
 *   through the joint itself (a small overlap, filled the same way);
 * - caps: none (butt), a w/2 extension (square), a half circle (round);
 *   a single point is a dot. Arc polygons put their inner points at
 *   r * sqrt(step / sin step), which gives them the circle's area.
 * Stroking happens in user space and the pieces go through the matrix, so
 * a non-uniform scale stretches the pen, as it should.
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

typedef struct { double x, y; } sp;

typedef struct {
    gfx_raster *r;
    gfx_matrix m;
    double hw;        /* half width, user space */
    double tol;       /* flattening tolerance, user space */
    double rdev;      /* half width in device pixels (for arc steps) */
    const gfx_stroke *s;
    sp *pts;          /* the current subpath, flattened */
    uint32_t n, cap;
    sp *out;          /* the outline being built */
    uint32_t on, ocap;
} stroker;

static int grow(stroker *k) {
    if (k->r->error) return 0;
    if (k->n < k->cap) return 1;
    if (k->cap >= GFX_MAX_EDGES) { k->r->error = GFX_ELIMIT; return 0; }
    uint32_t cap = k->cap ? k->cap * 2 : 64;
    sp *n = k->r->al.alloc((size_t)cap * sizeof *n, k->r->al.user);
    if (!n) { k->r->error = GFX_ENOMEM; return 0; }
    if (k->n) __builtin_memcpy(n, k->pts, (size_t)k->n * sizeof *n);
    if (k->pts) k->r->al.free(k->pts, k->r->al.user);
    k->pts = n;
    k->cap = cap;
    return 1;
}

static void push(stroker *k, sp p) {
    if (k->n) {
        sp q = k->pts[k->n - 1];
        if (p.x == q.x && p.y == q.y) return; /* drop repeats */
    }
    if (!grow(k)) return;
    k->pts[k->n++] = p;
}

static sp add(sp a, sp b) { return (sp){ a.x + b.x, a.y + b.y }; }
static sp sub(sp a, sp b) { return (sp){ a.x - b.x, a.y - b.y }; }
static sp mul(sp a, double s) { return (sp){ a.x * s, a.y * s }; }
static double len(sp a) { return __builtin_sqrt(a.x * a.x + a.y * a.y); }
static sp unit(sp a) { double l = len(a); return l > 0 ? mul(a, 1.0 / l) : (sp){ 1, 0 }; }
static sp perp(sp d) { return (sp){ -d.y, d.x }; }
static double crs(sp a, sp b) { return a.x * b.y - a.y * b.x; }

/* ---- the outline being built (user space), added as one closed contour ---- */

static int ogrow(stroker *k) {
    if (k->r->error) return 0;
    if (k->on < k->ocap) return 1;
    if (k->ocap >= GFX_MAX_EDGES) { k->r->error = GFX_ELIMIT; return 0; }
    uint32_t cap = k->ocap ? k->ocap * 2 : 128;
    sp *n = k->r->al.alloc((size_t)cap * sizeof *n, k->r->al.user);
    if (!n) { k->r->error = GFX_ENOMEM; return 0; }
    if (k->on) __builtin_memcpy(n, k->out, (size_t)k->on * sizeof *n);
    if (k->out) k->r->al.free(k->out, k->r->al.user);
    k->out = n;
    k->ocap = cap;
    return 1;
}

static void out(stroker *k, sp p) {
    if (!ogrow(k)) return;
    k->out[k->on++] = p;
}

/* Close the outline and hand it to the rasteriser through the matrix. */
static void flush(stroker *k) {
    if (k->on >= 3 && !k->r->error) {
        const gfx_matrix m = k->m;
        double fx = (double)m.a * k->out[0].x + (double)m.c * k->out[0].y + m.e;
        double fy = (double)m.b * k->out[0].x + (double)m.d * k->out[0].y + m.f;
        double px = fx, py = fy;
        for (uint32_t i = 1; i < k->on; i++) {
            double x = (double)m.a * k->out[i].x + (double)m.c * k->out[i].y + m.e;
            double y = (double)m.b * k->out[i].x + (double)m.d * k->out[i].y + m.f;
            gfx_raster_line_d(k->r, px, py, x, y);
            px = x; py = y;
        }
        gfx_raster_line_d(k->r, px, py, fx, fy);
    }
    k->on = 0;
}

/* Steps for an arc of `angle` radians on the pen's circle. */
static int arc_steps(const stroker *k, double angle) {
    double r = k->rdev, step;
    if (r <= GFX_FLATTEN_TOL) step = 1.5707963267948966;
    else if (r > 1e6) step = __builtin_sqrt(8.0 * GFX_FLATTEN_TOL / r); /* where 1 - tol/r rounds to 1 */
    else {
        /* chord error r (1 - cos(step / 2)) <= tol */
        double c = 1.0 - GFX_FLATTEN_TOL / r;
        step = 2.0 * gfx_atan2d(__builtin_sqrt(1.0 - c * c), c);
    }
    double n = angle / step;
    if (!(n > 1)) return 1;           /* also NaN */
    if (!(n < 255)) return 256;       /* huge pens: capped (past ~1e5 px, coarser than tol) */
    return (int)__builtin_ceil(n);
}

/* The inner points of an arc around c from offset o0 turning by `angle`
 * (signed); the end points are the caller's. Inner points sit at radius
 * r * sqrt(step / sin step), so the polygon has the arc's area. */
static void arc(stroker *k, sp c, sp o0, double angle) {
    double a = angle < 0 ? -angle : angle;
    int n = arc_steps(k, a);
    double step = angle / n, as = step < 0 ? -step : step;
    double grow = as > 1e-9 ? __builtin_sqrt(as / gfx_sinf((float)as)) : 1.0;
    float cs = gfx_cosf((float)step), sn = gfx_sinf((float)step);
    sp o = o0;
    for (int i = 1; i < n; i++) {
        sp r = { o.x * cs - o.y * sn, o.x * sn + o.y * cs };
        o = r;
        out(k, add(c, mul(o, grow)));
    }
}

/* One side of a polyline w[0..m) (the +normal side, walking forward).
 * Open: from w[0]'s offset to w[m-1]'s offset. Cyclic: a joint at every
 * point, the contour closing on itself. */
static void side(stroker *k, const sp *w, uint32_t m, int cyclic) {
    double hw = k->hw;
    if (!cyclic) out(k, add(w[0], mul(perp(unit(sub(w[1], w[0]))), hw)));
    uint32_t first = cyclic ? 0 : 1, last = cyclic ? m : m - 1;
    for (uint32_t i = first; i < last && !k->r->error; i++) {
        sp pv = w[(i + m - 1) % m], p = w[i], nx = w[(i + 1) % m];
        sp s0 = sub(p, pv), s1 = sub(nx, p);
        double l0 = len(s0), l1 = len(s1);
        sp d0 = unit(s0), d1 = unit(s1);
        sp n0 = mul(perp(d0), hw), n1 = mul(perp(d1), hw);
        double cross = crs(d0, d1), dot = d0.x * d1.x + d0.y * d1.y;
        if (cross == 0 && dot > 0) { out(k, add(p, n0)); continue; }
        if (cross > 0) {
            /* this side is inside the turn: meet where the offset lines cross,
             * if that point stays within half of each segment; else pivot */
            double t = crs(sub(n1, n0), d1) / cross; /* p + n0 + t d0 */
            double u = crs(sub(n1, n0), d0) / cross; /* p + n1 + u d1 */
            if (t <= 0 && -t <= l0 * 0.5 && u >= 0 && u <= l1 * 0.5) out(k, add(add(p, n0), mul(d0, t)));
            else { out(k, add(p, n0)); out(k, p); out(k, add(p, n1)); }
            continue;
        }
        /* the outer side of the turn: the join */
        out(k, add(p, n0));
        if (k->s->join == GFX_JOIN_ROUND) {
            double turn = gfx_atan2d(-cross, dot);    /* 0..pi */
            arc(k, p, n0, -turn); /* the outer side always turns this way (also at a 180-degree reversal) */
        } else if (k->s->join == GFX_JOIN_MITER && 1 + dot > 1e-12) {
            double limit = k->s->miter_limit < 1 ? 1 : k->s->miter_limit;
            if (__builtin_sqrt(2.0 / (1.0 + dot)) <= limit) out(k, add(p, mul(add(n0, n1), 1.0 / (1.0 + dot))));
        }
        out(k, add(p, n1));
    }
    if (!cyclic) out(k, add(w[m - 1], mul(perp(unit(sub(w[m - 1], w[m - 2]))), hw)));
}

/* The cap at p for a path leaving in direction d: the points between the
 * +normal offset (already out) and the -normal offset (output next). */
static void cap(stroker *k, sp p, sp d) {
    sp n = mul(perp(d), k->hw);
    if (k->s->cap == GFX_CAP_SQUARE) {
        sp e = mul(d, k->hw);
        out(k, add(add(p, n), e));
        out(k, add(sub(p, n), e));
    } else if (k->s->cap == GFX_CAP_ROUND) {
        /* from +n through d to -n */
        arc(k, p, n, crs(n, d) >= 0 ? 3.141592653589793 : -3.141592653589793);
    }
}

static void dot(stroker *k, sp p) {
    double h = k->hw;
    /* the same direction as every other contour, so overlaps add up */
    if (k->s->cap == GFX_CAP_ROUND) {
        out(k, (sp){ p.x + h, p.y });
        arc(k, p, (sp){ h, 0 }, -3.141592653589793);
        out(k, (sp){ p.x - h, p.y });
        arc(k, p, (sp){ -h, 0 }, -3.141592653589793);
        flush(k);
    } else if (k->s->cap == GFX_CAP_SQUARE) {
        out(k, (sp){ p.x - h, p.y - h }); out(k, (sp){ p.x - h, p.y + h });
        out(k, (sp){ p.x + h, p.y + h }); out(k, (sp){ p.x + h, p.y - h });
        flush(k);
    }
}

static void finish(stroker *k, int closed, int had_segment) {
    uint32_t n = k->n;
    sp *v = k->pts;
    if (closed && n > 1 && v[n - 1].x == v[0].x && v[n - 1].y == v[0].y) n--;
    if (n == 0) { k->n = 0; return; }
    if (n == 1) {
        if (had_segment || closed) dot(k, v[0]);
        k->n = 0;
        return;
    }
    if (closed && n == 2) {
        /* there and back: one loop already goes round both sides, with a
         * join (not a cap) at each end */
        side(k, v, n, 1);
        flush(k);
    } else if (closed) {
        /* two loops, one per side, opposite in direction */
        side(k, v, n, 1);
        flush(k);
        for (uint32_t i = 0; i < n / 2; i++) { sp t = v[i]; v[i] = v[n - 1 - i]; v[n - 1 - i] = t; }
        side(k, v, n, 1);
        flush(k);
    } else {
        /* one contour: left side out, end cap, right side back, start cap */
        side(k, v, n, 0);
        cap(k, v[n - 1], unit(sub(v[n - 1], v[n - 2])));
        for (uint32_t i = 0; i < n / 2; i++) { sp t = v[i]; v[i] = v[n - 1 - i]; v[n - 1 - i] = t; }
        side(k, v, n, 0);
        cap(k, v[n - 1], unit(sub(v[n - 1], v[n - 2])));
        flush(k);
    }
    k->n = 0;
}

static void flatten(stroker *k, const sp *q, int np) {
    double dd, steps;
    if (np == 3) {
        dd = len((sp){ q[0].x - 2 * q[1].x + q[2].x, q[0].y - 2 * q[1].y + q[2].y });
        steps = __builtin_sqrt(dd / (4.0 * k->tol));
    } else {
        double a = len((sp){ q[0].x - 2 * q[1].x + q[2].x, q[0].y - 2 * q[1].y + q[2].y });
        double b = len((sp){ q[1].x - 2 * q[2].x + q[3].x, q[1].y - 2 * q[2].y + q[3].y });
        dd = a > b ? a : b;
        steps = __builtin_sqrt(0.75 * dd / k->tol);
    }
    int n = steps != steps ? 1 : steps > GFX_MAX_CURVE_STEPS ? GFX_MAX_CURVE_STEPS : (int)__builtin_ceil(steps);
    if (n < 1) n = 1;
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        sp p;
        if (i == n) p = q[np - 1];
        else if (np == 3) p = (sp){ u * u * q[0].x + 2 * u * t * q[1].x + t * t * q[2].x,
                                    u * u * q[0].y + 2 * u * t * q[1].y + t * t * q[2].y };
        else p = (sp){ u * u * u * q[0].x + 3 * u * u * t * q[1].x + 3 * u * t * t * q[2].x + t * t * t * q[3].x,
                       u * u * u * q[0].y + 3 * u * u * t * q[1].y + 3 * u * t * t * q[2].y + t * t * t * q[3].y };
        push(k, p);
    }
}

void gfx_raster_add_stroke(gfx_raster *r, const gfx_path *p, gfx_matrix m, const gfx_stroke *s) {
    if (r->error) return;
    if (p->error) { r->error = p->error; return; }
    if (!gfx_isfinite(s->width) || !gfx_isfinite(s->miter_limit)) { r->error = GFX_EINVAL; return; }
    if (!(s->width > 0)) return;
    if ((p->nverbs && !p->verbs) || (p->npts && !p->pts) ||
        !gfx_isfinite(m.a) || !gfx_isfinite(m.b) || !gfx_isfinite(m.c) || !gfx_isfinite(m.d) ||
        !gfx_isfinite(m.e) || !gfx_isfinite(m.f)) { r->error = GFX_EINVAL; return; }
    double sa = (double)m.a * m.a + (double)m.b * m.b, sb = (double)m.c * m.c + (double)m.d * m.d;
    double scale = __builtin_sqrt(sa > sb ? sa : sb);
    if (!(scale > 0) || scale != scale || scale - scale != 0) return;
    stroker k;
    __builtin_memset(&k, 0, sizeof k);
    k.r = r;
    k.m = m;
    k.s = s;
    k.hw = s->width * 0.5;
    k.tol = GFX_FLATTEN_TOL / scale;
    k.rdev = k.hw * scale;
    uint32_t pi = 0;
    sp cur = { 0, 0 };
    int open = 0, had_segment = 0;
    for (uint32_t v = 0; v < p->nverbs && !r->error; v++) {
        uint8_t vb = p->verbs[v];
        int np = vb == GFX_MOVE || vb == GFX_LINE ? 1 : vb == GFX_QUAD ? 2 : vb == GFX_CUBIC ? 3 : 0;
        if (pi + (uint32_t)np > p->npts) { r->error = GFX_EINVAL; break; }
        sp q[4];
        q[0] = cur;
        for (int i = 0; i < np; i++) q[i + 1] = (sp){ p->pts[pi + (uint32_t)i].x, p->pts[pi + (uint32_t)i].y };
        pi += (uint32_t)np;
        if (!open && vb != GFX_MOVE && vb != GFX_CLOSE) { /* a path written by hand: start here */
            k.n = 0;
            push(&k, cur);
            open = 1;
        }
        switch (vb) {
        case GFX_MOVE:
            if (open) finish(&k, 0, had_segment);
            k.n = 0;
            push(&k, q[1]);
            cur = q[1];
            open = 1;
            had_segment = 0;
            break;
        case GFX_LINE: push(&k, q[1]); cur = q[1]; had_segment = 1; break;
        case GFX_QUAD: flatten(&k, q, 3); cur = q[2]; had_segment = 1; break;
        case GFX_CUBIC: flatten(&k, q, 4); cur = q[3]; had_segment = 1; break;
        case GFX_CLOSE:
            if (open) {
                sp start = k.n ? k.pts[0] : cur;
                finish(&k, 1, had_segment);
                cur = start;
            }
            open = 0;
            had_segment = 0;
            break;
        default: r->error = GFX_EINVAL; break;
        }
    }
    if (open && !r->error) finish(&k, 0, had_segment);
    if (k.pts) r->al.free(k.pts, r->al.user);
    if (k.out) r->al.free(k.out, r->al.user);
}
