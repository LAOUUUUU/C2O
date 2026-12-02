/* c2o-gfx: paths, standard shapes and the continuous-curvature rounded
 * rectangle. Our own code.
 *
 * Circular arcs are cubic Béziers of at most 90 degrees with handle length
 * 4/3 * tan(sweep / 4) * r (the standard construction from the tangent
 * condition at both ends and the midpoint).
 *
 * The rounded rectangle's corners (Twinlight geometry, research/desktop
 * section 1.3): each corner is a circular arc of radius R eased into both
 * edges by a cubic "ramp" whose curvature is 0 where it leaves the edge
 * and 1/R where it meets the arc, so curvature never jumps. For a
 * smoothing s in (0, 1] each ramp turns alpha = s * 45 degrees. Worked out
 * in the corner's own frame (corner at the origin, interior towards +x
 * and +y, the curve running from the y-axis edge to the x-axis edge):
 * - the arc's centre moves in by h = R * alpha^2 / 6 on both axes (the
 *   shift an Euler spiral of the same turn gives), C = (R + h, R + h);
 * - the ramp ends at Q3 = C + R * (-cos alpha, -sin alpha), heading
 *   (sin alpha, -cos alpha);
 * - Q0, Q1, Q2 lie on the edge x = 0 (so curvature at Q0 is 0); Q2 is
 *   where the tangent at Q3 meets the edge: d = Q3.x / sin alpha;
 * - the end curvature of a cubic is 2/3 * |(Q2-Q1) x (Q3-Q2)| / |Q3-Q2|^3,
 *   which is 1/R for |Q2 - Q1| = e = 3 d^2 / (2 R sin alpha);
 * - |Q1 - Q0| = e as well. Checked numerically: the curvature then rises
 *   almost linearly with arc length (an Euler-spiral-like ramp), never
 *   falls, and the ramp is within 1-16 % of an Euler spiral's length.
 * The arc between the two ramps spans 90 - 2 * alpha degrees. A corner
 * uses E(R, s) = R * g(s) of each edge (g(0) = 1, g(1) about 2.1); when the
 * rectangle is too small, s is lowered first, then R.
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

static int fin(float v) { return gfx_isfinite(v); }

static int grow(gfx_path *p, uint32_t npts, uint32_t nverbs) {
    if (p->error) return 0;
    if (p->npts + npts > GFX_PATH_MAX_POINTS || p->nverbs + nverbs > GFX_PATH_MAX_POINTS) {
        p->error = GFX_ELIMIT;
        return 0;
    }
    if (p->npts + npts > p->cap_pts) {
        uint32_t cap = p->cap_pts ? p->cap_pts * 2 : 16;
        while (cap < p->npts + npts) cap *= 2;
        gfx_point *n = p->al.alloc((size_t)cap * sizeof *n, p->al.user);
        if (!n) { p->error = GFX_ENOMEM; return 0; }
        if (p->npts) __builtin_memcpy(n, p->pts, (size_t)p->npts * sizeof *n);
        if (p->pts) p->al.free(p->pts, p->al.user);
        p->pts = n;
        p->cap_pts = cap;
    }
    if (p->nverbs + nverbs > p->cap_verbs) {
        uint32_t cap = p->cap_verbs ? p->cap_verbs * 2 : 16;
        while (cap < p->nverbs + nverbs) cap *= 2;
        uint8_t *n = p->al.alloc(cap, p->al.user);
        if (!n) { p->error = GFX_ENOMEM; return 0; }
        if (p->nverbs) __builtin_memcpy(n, p->verbs, p->nverbs);
        if (p->verbs) p->al.free(p->verbs, p->al.user);
        p->verbs = n;
        p->cap_verbs = cap;
    }
    return 1;
}

void gfx_path_init(gfx_path *p, const gfx_allocator *al) {
    __builtin_memset(p, 0, sizeof *p);
    p->al = *al;
}

void gfx_path_free(gfx_path *p) {
    if (p->pts) p->al.free(p->pts, p->al.user);
    if (p->verbs) p->al.free(p->verbs, p->al.user);
    gfx_allocator al = p->al;
    __builtin_memset(p, 0, sizeof *p);
    p->al = al;
}

void gfx_path_reset(gfx_path *p) {
    p->npts = p->nverbs = 0;
    p->error = GFX_OK;
}

/* The state needed to continue a path: is a subpath open, where it
 * started, where the pen is. Found by walking back from the end. */
static int open_subpath(const gfx_path *p, gfx_point *start) {
    if (!p->nverbs) return 0;
    uint8_t last = p->verbs[p->nverbs - 1];
    if (last == GFX_CLOSE) {
        /* restart at the closed subpath's start */
        uint32_t pi = p->npts;
        for (uint32_t v = p->nverbs; v-- > 0;) {
            uint8_t vb = p->verbs[v];
            pi -= vb == GFX_MOVE || vb == GFX_LINE ? 1u : vb == GFX_QUAD ? 2u : vb == GFX_CUBIC ? 3u : 0u;
            if (vb == GFX_MOVE) { *start = p->pts[pi]; return -1; }
        }
        return 0;
    }
    return 1;
}

/* Make sure a subpath is open before a segment: start one at the last
 * subpath's start after a close, or at (0, 0). */
static int ensure_open(gfx_path *p) {
    gfx_point s = { 0, 0 };
    int st = open_subpath(p, &s);
    if (st == 1) return 1;
    if (!grow(p, 1, 1)) return 0;
    p->verbs[p->nverbs++] = GFX_MOVE;
    p->pts[p->npts++] = s;
    return 1;
}

void gfx_path_move_to(gfx_path *p, float x, float y) {
    if (p->error) return;
    if (!fin(x) || !fin(y)) { p->error = GFX_EINVAL; return; }
    if (p->nverbs && p->verbs[p->nverbs - 1] == GFX_MOVE) { /* replace a lone move */
        p->pts[p->npts - 1] = (gfx_point){ x, y };
        return;
    }
    if (!grow(p, 1, 1)) return;
    p->verbs[p->nverbs++] = GFX_MOVE;
    p->pts[p->npts++] = (gfx_point){ x, y };
}

static void add(gfx_path *p, uint8_t verb, const float *xy, int n) {
    if (p->error) return;
    for (int i = 0; i < 2 * n; i++)
        if (!fin(xy[i])) { p->error = GFX_EINVAL; return; }
    if (!ensure_open(p) || !grow(p, (uint32_t)n, 1)) return;
    p->verbs[p->nverbs++] = verb;
    for (int i = 0; i < n; i++) p->pts[p->npts++] = (gfx_point){ xy[2 * i], xy[2 * i + 1] };
}

void gfx_path_line_to(gfx_path *p, float x, float y) {
    float v[2] = { x, y };
    add(p, GFX_LINE, v, 1);
}
void gfx_path_quad_to(gfx_path *p, float cx, float cy, float x, float y) {
    float v[4] = { cx, cy, x, y };
    add(p, GFX_QUAD, v, 2);
}
void gfx_path_cubic_to(gfx_path *p, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    float v[6] = { c1x, c1y, c2x, c2y, x, y };
    add(p, GFX_CUBIC, v, 3);
}

void gfx_path_close(gfx_path *p) {
    if (p->error || !p->nverbs) return;
    uint8_t last = p->verbs[p->nverbs - 1];
    if (last == GFX_CLOSE) return;
    if (last == GFX_MOVE) return; /* nothing to close; the pen stays at the move */
    if (!grow(p, 0, 1)) return;
    p->verbs[p->nverbs++] = GFX_CLOSE;
}

void gfx_path_rect(gfx_path *p, float x, float y, float w, float h) {
    if (!fin(x) || !fin(y) || !fin(w) || !fin(h)) { if (!p->error) p->error = GFX_EINVAL; return; }
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    if (w == 0 || h == 0) return;
    gfx_path_move_to(p, x, y);
    gfx_path_line_to(p, x + w, y);
    gfx_path_line_to(p, x + w, y + h);
    gfx_path_line_to(p, x, y + h);
    gfx_path_close(p);
}

#define PI_F 3.14159265358979323846f
#define KAPPA 0.55228474983079340f /* 4/3 * tan(pi/8): a quarter circle */

void gfx_path_ellipse(gfx_path *p, float cx, float cy, float rx, float ry) {
    if (!fin(cx) || !fin(cy) || !fin(rx) || !fin(ry)) { if (!p->error) p->error = GFX_EINVAL; return; }
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if (rx == 0 || ry == 0) return;
    float kx = rx * KAPPA, ky = ry * KAPPA;
    gfx_path_move_to(p, cx + rx, cy);
    gfx_path_cubic_to(p, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    gfx_path_cubic_to(p, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    gfx_path_cubic_to(p, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    gfx_path_cubic_to(p, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    gfx_path_close(p);
}

void gfx_path_arc(gfx_path *p, float cx, float cy, float r, float a0, float a1) {
    if (!fin(cx) || !fin(cy) || !fin(r) || !fin(a0) || !fin(a1)) { if (!p->error) p->error = GFX_EINVAL; return; }
    if (r < 0) r = -r;
    float sweep = a1 - a0;
    /* at most a full turn */
    if (sweep > 2 * PI_F) sweep = 2 * PI_F;
    if (sweep < -2 * PI_F) sweep = -2 * PI_F;
    int n = (int)gfx_ceilf((sweep < 0 ? -sweep : sweep) / (PI_F / 2) - 1e-6f);
    if (n < 1) n = 1;
    float step = sweep / (float)n;
    float hk = 4.0f / 3.0f * gfx_sinf(step / 4) / gfx_cosf(step / 4) * r; /* 4/3 tan(step/4) r */
    float c0 = gfx_cosf(a0), s0 = gfx_sinf(a0);
    gfx_point first = { cx + r * c0, cy + r * s0 };
    gfx_point s;
    if (open_subpath(p, &s) == 1) gfx_path_line_to(p, first.x, first.y);
    else gfx_path_move_to(p, first.x, first.y);
    for (int i = 0; i < n; i++) {
        float b = a0 + step * (float)(i + 1);
        float c1 = gfx_cosf(b), s1 = gfx_sinf(b);
        gfx_path_cubic_to(p, cx + r * c0 - hk * s0, cy + r * s0 + hk * c0,
                          cx + r * c1 + hk * s1, cy + r * s1 - hk * c1,
                          cx + r * c1, cy + r * s1);
        c0 = c1;
        s0 = s1;
    }
}

/* ---- the continuous-curvature corner ---- */

typedef struct {
    float E;              /* how far along each edge the corner reaches */
    gfx_point ramp[4];    /* the ramp from the y-axis edge to the arc */
    gfx_point arc[4];     /* the arc (if any), one cubic */
    int has_arc;
} corner_shape;

static void corner_build(float R, float sm, corner_shape *c) {
    if (sm < 0.05f || R <= 0) { /* plain quarter circle, written as an "arc" */
        c->E = R;
        c->has_arc = 1;
        c->arc[0] = (gfx_point){ 0, R };
        c->arc[1] = (gfx_point){ 0, R - R * KAPPA };
        c->arc[2] = (gfx_point){ R - R * KAPPA, 0 };
        c->arc[3] = (gfx_point){ R, 0 };
        c->ramp[0] = c->ramp[1] = c->ramp[2] = c->ramp[3] = c->arc[0];
        return;
    }
    double a = (double)sm * (3.14159265358979323846 / 4);
    double sa = gfx_sinf((float)a), ca = gfx_cosf((float)a);
    double h = R * a * a / 6.0;
    double cxy = R + h;
    double q3x = cxy - R * ca, q3y = cxy - R * sa;
    double d = q3x / sa;
    double q2y = q3y + d * ca;
    double e = 3.0 * d * d / (2.0 * R * sa);
    double q1y = q2y + e, q0y = q1y + e;
    c->E = (float)q0y;
    c->ramp[0] = (gfx_point){ 0, (float)q0y };
    c->ramp[1] = (gfx_point){ 0, (float)q1y };
    c->ramp[2] = (gfx_point){ 0, (float)q2y };
    c->ramp[3] = (gfx_point){ (float)q3x, (float)q3y };
    /* the arc from angle 180 + alpha to 270 - alpha around (cxy, cxy) */
    double sweep = 3.14159265358979323846 / 2 - 2 * a;
    c->has_arc = sweep > 1e-6;
    if (c->has_arc) {
        double hk = 4.0 / 3.0 * gfx_sinf((float)(sweep / 4)) / gfx_cosf((float)(sweep / 4)) * R;
        double a0 = 3.14159265358979323846 + a, a1 = a0 + sweep;
        double c0 = gfx_cosf((float)a0), s0 = gfx_sinf((float)a0), c1 = gfx_cosf((float)a1), s1 = gfx_sinf((float)a1);
        c->arc[0] = c->ramp[3];
        c->arc[1] = (gfx_point){ (float)(cxy + R * c0 - hk * s0), (float)(cxy + R * s0 + hk * c0) };
        c->arc[2] = (gfx_point){ (float)(cxy + R * c1 + hk * s1), (float)(cxy + R * s1 - hk * c1) };
        c->arc[3] = (gfx_point){ (float)q3y, (float)q3x }; /* the mirror of Q3 */
    }
}

/* Corner frame -> rectangle coordinates for corner k (0 TL, 1 TR, 2 BR, 3 BL). */
static gfx_point corner_map(int k, gfx_point q, float x, float y, float w, float h) {
    switch (k) {
    case 0: return (gfx_point){ x + q.x, y + q.y };
    case 1: return (gfx_point){ x + w - q.y, y + q.x };
    case 2: return (gfx_point){ x + w - q.x, y + h - q.y };
    default: return (gfx_point){ x + q.y, y + h - q.x };
    }
}

/* Draw one corner (the path is at its start point already). */
static void corner_emit(gfx_path *p, const corner_shape *c, int k, float x, float y, float w, float h) {
    gfx_point m[4];
    int ramp = c->ramp[0].y != c->ramp[3].y || c->ramp[0].x != c->ramp[3].x;
    if (ramp) {
        for (int i = 1; i < 4; i++) m[i] = corner_map(k, c->ramp[i], x, y, w, h);
        gfx_path_cubic_to(p, m[1].x, m[1].y, m[2].x, m[2].y, m[3].x, m[3].y);
    }
    if (c->has_arc) {
        for (int i = 1; i < 4; i++) m[i] = corner_map(k, c->arc[i], x, y, w, h);
        gfx_path_cubic_to(p, m[1].x, m[1].y, m[2].x, m[2].y, m[3].x, m[3].y);
    }
    if (ramp) { /* the mirror ramp, run backwards, out to the x-axis edge */
        gfx_point r2 = { c->ramp[2].y, c->ramp[2].x }, r1 = { c->ramp[1].y, c->ramp[1].x }, r0 = { c->ramp[0].y, c->ramp[0].x };
        m[1] = corner_map(k, r2, x, y, w, h);
        m[2] = corner_map(k, r1, x, y, w, h);
        m[3] = corner_map(k, r0, x, y, w, h);
        gfx_path_cubic_to(p, m[1].x, m[1].y, m[2].x, m[2].y, m[3].x, m[3].y);
    }
}

void gfx_path_round_rect(gfx_path *p, float x, float y, float w, float h, float radius, float smoothing) {
    if (!fin(x) || !fin(y) || !fin(w) || !fin(h) || !fin(radius) || !fin(smoothing)) {
        if (!p->error) p->error = GFX_EINVAL;
        return;
    }
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    if (w == 0 || h == 0) return;
    if (radius < 0) radius = 0;
    if (smoothing < 0) smoothing = 0;
    if (smoothing > 1) smoothing = 1;
    float limit = (w < h ? w : h) * 0.5f;
    if (radius == 0) { gfx_path_rect(p, x, y, w, h); return; }
    corner_shape c;
    corner_build(radius, smoothing, &c);
    if (c.E > limit) {
        /* lower the smoothing until the corner fits (E grows with s) */
        corner_shape lo_c;
        corner_build(radius, 0, &lo_c);
        if (lo_c.E > limit) { radius = limit; smoothing = 0; }
        else {
            float lo = 0, hi = smoothing;
            for (int i = 0; i < 24; i++) {
                float mid = (lo + hi) * 0.5f;
                corner_build(radius, mid, &c);
                if (c.E > limit) hi = mid; else lo = mid;
            }
            /* a ramp of a few degrees is all float noise: use a plain arc */
            smoothing = lo < 0.05f ? 0 : lo;
        }
        corner_build(radius, smoothing, &c);
    }
    float E = c.E;
    gfx_path_move_to(p, x + E, y);
    gfx_path_line_to(p, x + w - E, y);
    corner_emit(p, &c, 1, x, y, w, h);
    gfx_path_line_to(p, x + w, y + h - E);
    corner_emit(p, &c, 2, x, y, w, h);
    gfx_path_line_to(p, x + E, y + h);
    corner_emit(p, &c, 3, x, y, w, h);
    gfx_path_line_to(p, x, y + E);
    corner_emit(p, &c, 0, x, y, w, h);
    gfx_path_close(p);
}
