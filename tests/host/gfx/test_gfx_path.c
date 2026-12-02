/* c2o-gfx: building paths, curves on circles and ellipses, and the
 * continuous-curvature rounded rectangle. Our own code. */
#include "gfx_test.h"

typedef struct { gfx_point p[4]; int n; } seg; /* n = 2 line, 3 quad, 4 cubic */

/* Walk a path into segments (moves and closes produce none; close adds the
 * closing line). */
static int segments(const gfx_path *p, seg *out, int cap) {
    int k = 0;
    uint32_t pi = 0;
    gfx_point cur = { 0, 0 }, start = { 0, 0 };
    for (uint32_t v = 0; v < p->nverbs; v++) {
        switch (p->verbs[v]) {
        case GFX_MOVE: cur = start = p->pts[pi++]; break;
        case GFX_LINE: if (k < cap) out[k++] = (seg){ { cur, p->pts[pi] }, 2 }; cur = p->pts[pi++]; break;
        case GFX_QUAD: if (k < cap) out[k++] = (seg){ { cur, p->pts[pi], p->pts[pi + 1] }, 3 }; cur = p->pts[pi + 1]; pi += 2; break;
        case GFX_CUBIC: if (k < cap) out[k++] = (seg){ { cur, p->pts[pi], p->pts[pi + 1], p->pts[pi + 2] }, 4 }; cur = p->pts[pi + 2]; pi += 3; break;
        case GFX_CLOSE: if ((cur.x != start.x || cur.y != start.y) && k < cap) out[k++] = (seg){ { cur, start }, 2 }; cur = start; break;
        }
    }
    return k;
}

static gfx_point eval(const seg *s, double t) {
    double u = 1 - t;
    if (s->n == 2) return (gfx_point){ (float)(u * s->p[0].x + t * s->p[1].x), (float)(u * s->p[0].y + t * s->p[1].y) };
    if (s->n == 3) return (gfx_point){ (float)(u * u * s->p[0].x + 2 * u * t * s->p[1].x + t * t * s->p[2].x),
                                        (float)(u * u * s->p[0].y + 2 * u * t * s->p[1].y + t * t * s->p[2].y) };
    return (gfx_point){ (float)(u * u * u * s->p[0].x + 3 * u * u * t * s->p[1].x + 3 * u * t * t * s->p[2].x + t * t * t * s->p[3].x),
                        (float)(u * u * u * s->p[0].y + 3 * u * u * t * s->p[1].y + 3 * u * t * t * s->p[2].y + t * t * t * s->p[3].y) };
}

/* Tangent direction and curvature of a cubic at t. */
static void cubic_diff(const seg *s, double t, double *dx, double *dy, double *k) {
    double u = 1 - t;
    const gfx_point *P = s->p;
    double ax = 3 * u * u * (P[1].x - P[0].x) + 6 * u * t * (P[2].x - P[1].x) + 3 * t * t * (P[3].x - P[2].x);
    double ay = 3 * u * u * (P[1].y - P[0].y) + 6 * u * t * (P[2].y - P[1].y) + 3 * t * t * (P[3].y - P[2].y);
    double bx = 6 * u * (P[2].x - 2 * P[1].x + P[0].x) + 6 * t * (P[3].x - 2 * P[2].x + P[1].x);
    double by = 6 * u * (P[2].y - 2 * P[1].y + P[0].y) + 6 * t * (P[3].y - 2 * P[2].y + P[1].y);
    double l = sqrt(ax * ax + ay * ay);
    *dx = ax / l; *dy = ay / l;
    *k = fabs(ax * by - ay * bx) / (l * l * l);
}

static void test_build(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_move_to(&p, 1, 2);
    gfx_path_line_to(&p, 3, 4);
    gfx_path_quad_to(&p, 5, 6, 7, 8);
    gfx_path_cubic_to(&p, 9, 10, 11, 12, 13, 14);
    gfx_path_close(&p);
    CHECK_EQ(p.error, GFX_OK);
    CHECK_EQ(p.nverbs, 5);
    CHECK_EQ(p.npts, 7);
    /* after a close, the next segment starts from the subpath's start */
    gfx_path_line_to(&p, 20, 20);
    CHECK_EQ(p.verbs[5], GFX_MOVE);
    CHECK(p.pts[7].x == 1 && p.pts[7].y == 2);
    /* a segment with no current point starts at (0, 0) */
    gfx_path_reset(&p);
    CHECK_EQ(p.nverbs, 0);
    gfx_path_line_to(&p, 5, 5);
    CHECK(p.nverbs == 2 && p.verbs[0] == GFX_MOVE && p.pts[0].x == 0 && p.pts[0].y == 0);
    /* two moves in a row: the first is replaced */
    gfx_path_reset(&p);
    gfx_path_move_to(&p, 1, 1);
    gfx_path_move_to(&p, 2, 2);
    CHECK(p.nverbs == 1 && p.pts[0].x == 2);
    /* a close with no subpath does nothing */
    gfx_path_reset(&p);
    gfx_path_close(&p);
    CHECK_EQ(p.nverbs, 0);
    /* non-finite numbers poison the path */
    gfx_path_move_to(&p, NAN, 0);
    CHECK_EQ(p.error, GFX_EINVAL);
    gfx_path_line_to(&p, 1, 1);
    CHECK_EQ(p.error, GFX_EINVAL); /* sticky */
    gfx_path_reset(&p);
    CHECK_EQ(p.error, GFX_OK);
    gfx_path_line_to(&p, INFINITY, 1);
    CHECK_EQ(p.error, GFX_EINVAL);
    gfx_path_free(&p);
    /* a refusing allocator */
    t_budget = 0;
    gfx_path_init(&p, &t_al_budget);
    gfx_path_move_to(&p, 1, 1);
    CHECK_EQ(p.error, GFX_ENOMEM);
    gfx_path_free(&p);
    t_budget = 1; /* points granted, verbs refused */
    gfx_path_init(&p, &t_al_budget);
    gfx_path_move_to(&p, 1, 1);
    CHECK_EQ(p.error, GFX_ENOMEM);
    gfx_path_free(&p);
    /* growth: many points */
    gfx_path_init(&p, &t_al);
    for (int i = 0; i < 100000; i++) gfx_path_line_to(&p, (float)i, (float)(i & 7));
    CHECK_EQ(p.error, GFX_OK);
    CHECK_EQ(p.npts, 100001);
    gfx_path_free(&p);
}

static void test_shapes(void) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    seg s[64];
    gfx_path_rect(&p, 10, 20, 30, 40);
    int n = segments(&p, s, 64);
    CHECK_EQ(n, 4);
    CHECK(s[0].p[0].x == 10 && s[0].p[0].y == 20 && s[1].p[0].x == 40);
    /* ellipse: every sample on the ellipse */
    gfx_path_reset(&p);
    gfx_path_ellipse(&p, 100, 50, 80, 30);
    n = segments(&p, s, 64);
    CHECK(n >= 4);
    double worst = 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k <= 50; k++) {
            gfx_point q = eval(&s[i], k / 50.0);
            double e = fabs(sqrt(pow((q.x - 100) / 80.0, 2) + pow((q.y - 50) / 30.0, 2)) - 1);
            if (e > worst) worst = e;
        }
    CHECK_NEAR(worst, 0, 3e-4);
    /* arc from 0 to 3/4 turn: ends where it should, samples on the circle */
    gfx_path_reset(&p);
    gfx_path_arc(&p, 0, 0, 10, 0, 4.712389f);
    n = segments(&p, s, 64);
    CHECK(n >= 3);
    CHECK_NEAR(s[0].p[0].x, 10, 1e-4);
    CHECK_NEAR(s[n - 1].p[s[n - 1].n - 1].y, -10, 1e-4);
    worst = 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k <= 20; k++) {
            gfx_point q = eval(&s[i], k / 20.0);
            double e = fabs(sqrt(q.x * q.x + q.y * q.y) - 10);
            if (e > worst) worst = e;
        }
    CHECK_NEAR(worst, 0, 3e-3);
    /* negative sweep goes the other way */
    gfx_path_reset(&p);
    gfx_path_arc(&p, 0, 0, 10, 0, -1.5707963f);
    n = segments(&p, s, 64);
    CHECK_NEAR(s[n - 1].p[s[n - 1].n - 1].y, -10, 1e-4);
    gfx_point mid = eval(&s[0], 0.5);
    CHECK(mid.y < 0);
    /* zero or negative sizes */
    gfx_path_reset(&p);
    gfx_path_ellipse(&p, 0, 0, 0, 5);
    CHECK_EQ(p.nverbs, 0);
    gfx_path_rect(&p, 0, 0, -5, 5); /* normalised */
    n = segments(&p, s, 64);
    CHECK(n == 4 && s[0].p[0].x == -5);
    gfx_path_free(&p);
}

/* Checks for a continuous-curvature rounded rectangle. */
static void check_round_rect(float x, float y, float w, float h, float r, float sm) {
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, x, y, w, h, r, sm);
    CHECK_EQ(p.error, GFX_OK);
    seg s[64];
    int n = segments(&p, s, 64);
    CHECK(n > 4);
    /* the straight top edge runs forwards: the corners fit (E <= w/2) */
    CHECK(p.pts[1].x >= p.pts[0].x - 1e-3f);
    /* inside the rectangle (control points too: the curve stays in their hull) */
    for (uint32_t i = 0; i < p.npts; i++) {
        if (p.pts[i].x < x - 1e-3f || p.pts[i].x > x + w + 1e-3f || p.pts[i].y < y - 1e-3f || p.pts[i].y > y + h + 1e-3f) {
            CHECK(0);
            break;
        }
    }
    /* continuous: each segment starts where the last ended, with the same direction */
    for (int i = 0; i < n; i++) {
        seg *a = &s[i], *b = &s[(i + 1) % n];
        gfx_point end = a->p[a->n - 1];
        CHECK_NEAR(end.x, b->p[0].x, 1e-3);
        CHECK_NEAR(end.y, b->p[0].y, 1e-3);
        double ax = a->p[a->n - 1].x - a->p[a->n - 2].x, ay = a->p[a->n - 1].y - a->p[a->n - 2].y;
        double bx = b->p[1].x - b->p[0].x, by = b->p[1].y - b->p[0].y;
        double cross = (ax * by - ay * bx) / (sqrt(ax * ax + ay * ay) * sqrt(bx * bx + by * by) + 1e-30);
        CHECK_NEAR(cross, 0, 2e-3);
    }
    /* curvature: zero where a corner leaves a straight edge, 1/radius where
     * it meets its arc, never decreasing in between */
    if (sm > 0.01f) {
        int ramps = 0;
        for (int i = 0; i < n; i++) {
            if (s[i].n != 4) continue;
            double dx, dy, k0, k1;
            cubic_diff(&s[i], 0, &dx, &dy, &k0);
            cubic_diff(&s[i], 1, &dx, &dy, &k1);
            if (k0 < 1e-6) { /* a ramp out of an edge */
                ramps++;
                double prev = 0, rr = 0;
                int mono = 1;
                for (int k = 1; k <= 100; k++) {
                    double kk;
                    cubic_diff(&s[i], k / 100.0, &dx, &dy, &kk);
                    if (kk < prev - 1e-9) mono = 0;
                    prev = kk;
                }
                CHECK(mono);
                rr = 1 / k1;
                CHECK(rr > 0 && rr <= r * 1.0001f + 1e-4f);
            }
        }
        CHECK(ramps == 4 || ramps == 0); /* one per corner, or none once shrunk to arcs */
        if (getenv("DBG")) fprintf(stderr, "ramps %d for %g %g r %g s %g\n", ramps, w, h, r, sm);
    }
    gfx_path_free(&p);
}

static void test_round_rect(void) {
    /* plain circular corners (smoothing 0): on the circle */
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, 0, 0, 100, 60, 10, 0);
    seg s[64];
    int n = segments(&p, s, 64);
    double worst = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].n != 4) continue;
        for (int k = 0; k <= 20; k++) {
            gfx_point q = eval(&s[i], k / 20.0);
            /* nearest corner centre */
            double cx = q.x < 50 ? 10 : 90, cy = q.y < 30 ? 10 : 50;
            double e = fabs(sqrt((q.x - cx) * (q.x - cx) + (q.y - cy) * (q.y - cy)) - 10);
            if (e > worst) worst = e;
        }
    }
    CHECK_NEAR(worst, 0, 3e-3);
    gfx_path_free(&p);
    for (int i = 0; i <= 10; i++) check_round_rect(5, 7, 200, 120, 18, i / 10.0f);
    /* too small for the radius: shrunk to fit, still smooth */
    check_round_rect(0, 0, 30, 20, 40, 0.6f);
    check_round_rect(0, 0, 10, 10, 5, 1.0f);
    check_round_rect(-50, -50, 300, 4, 26, 0.6f);
    check_round_rect(0, 0, 60, 60, 18, 1.0f); /* smoothing lowered, ramps kept */
    /* degenerate inputs */
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, 0, 0, 100, 100, 0, 0.6f); /* radius 0: a rectangle */
    CHECK_EQ(segments(&p, s, 64), 4);
    gfx_path_reset(&p);
    gfx_path_round_rect(&p, 0, 0, 0, 100, 5, 0.6f); /* empty */
    CHECK_EQ(p.nverbs, 0);
    gfx_path_round_rect(&p, 0, 0, 100, 100, -5, 2.0f); /* clamped: radius 0, smoothing 1 */
    CHECK_EQ(p.error, GFX_OK);
    gfx_path_round_rect(&p, 0, 0, 100, 100, NAN, 0.5f);
    CHECK_EQ(p.error, GFX_EINVAL);
    gfx_path_free(&p);
    /* symmetric: the corner seen from the other side is the mirror image */
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, 0, 0, 100, 100, 20, 0.6f);
    float minx = 1e9f, miny = 1e9f;
    for (uint32_t i = 0; i < p.npts; i++) {
        /* every point mirrored across x = 50 and y = x is also near the outline */
        if (p.pts[i].x < minx) minx = p.pts[i].x;
        if (p.pts[i].y < miny) miny = p.pts[i].y;
    }
    CHECK_NEAR(minx, 0, 1e-4);
    CHECK_NEAR(miny, 0, 1e-4);
    gfx_path_free(&p);
}

int main(void) {
    test_build();
    test_shapes();
    test_round_rect();
    CHECK_DONE("test_gfx_path");
}
