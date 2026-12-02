/* c2o-gfx: deterministic maths and matrices, checked against the host's
 * libm. Our own code. */
#include "gfx_test.h"
#include "gfx_internal.h"

static void test_sqrt(void) {
    /* IEEE square root is correctly rounded, so ours must match exactly. */
    CHECK(gfx_sqrtf(0.0f) == 0.0f);
    CHECK(gfx_sqrtf(4.0f) == 2.0f);
    for (int i = 0; i < 200000; i++) {
        float x = (float)t_range(0, 1e6);
        if (gfx_sqrtf(x) != sqrtf(x)) { CHECK(0); break; }
    }
}

static void test_sin_cos(void) {
    CHECK(gfx_sinf(0.0f) == 0.0f);
    CHECK(gfx_cosf(0.0f) == 1.0f);
    double worst = 0;
    for (int i = 0; i < 400000; i++) {
        float x = (float)t_range(-1000, 1000);
        double es = fabs((double)gfx_sinf(x) - sin((double)x));
        double ec = fabs((double)gfx_cosf(x) - cos((double)x));
        if (es > worst) worst = es;
        if (ec > worst) worst = ec;
    }
    CHECK_NEAR(worst, 0, 4e-7);
    /* exact quadrant points stay exact enough for arcs */
    CHECK_NEAR(gfx_sinf(1.5707963267948966f), 1.0, 1e-7);
    CHECK_NEAR(gfx_cosf(3.14159265358979f), -1.0, 1e-7);
    /* deterministic: same input, same bits */
    CHECK(gfx_sinf(0.123f) == gfx_sinf(0.123f));
}

static void test_huge_angles(void) {
    /* far outside the usual range: finite, in [-1, 1], no undefined casts */
    float big[] = { 1e30f, -1e30f, 3e38f, 1e8f, 123456789.0f };
    for (unsigned i = 0; i < sizeof big / sizeof big[0]; i++) {
        float s = gfx_sinf(big[i]), c = gfx_cosf(big[i]);
        CHECK(gfx_isfinite(s) && s >= -1 && s <= 1);
        CHECK(gfx_isfinite(c) && c >= -1 && c <= 1);
    }
    /* 1e8 is still accurate */
    CHECK_NEAR(gfx_sinf(1e8f), sin((double)1e8f), 1e-6);
    CHECK_NEAR(gfx_cosf(123456789.0f), cos((double)123456789.0f), 1e-6); /* the float is 123456792 */
    /* exp2 just under its overflow point */
    CHECK(gfx_isfinite((float)(gfx_exp2(1023.7) / 1e300)));
    CHECK_NEAR(gfx_exp2(1023.7) / exp2(1023.7), 1, 1e-14);
}

static void test_floor_ceil(void) {
    float cases[] = { 0.0f, -0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 2.999f, -2.999f, 1e9f, -1e9f, 8388607.5f, -8388607.5f, 3e38f };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK(gfx_floorf(cases[i]) == floorf(cases[i]));
        CHECK(gfx_ceilf(cases[i]) == ceilf(cases[i]));
    }
    for (int i = 0; i < 100000; i++) {
        float x = (float)t_range(-1e5, 1e5);
        if (gfx_floorf(x) != floorf(x) || gfx_ceilf(x) != ceilf(x)) { CHECK(0); break; }
    }
}

static void test_exp_log_pow(void) {
    CHECK(gfx_exp2(0) == 1.0);
    CHECK(gfx_exp2(10) == 1024.0);
    CHECK(gfx_log2(1) == 0.0);
    CHECK(gfx_log2(8) == 3.0);
    CHECK(gfx_pow(0, 2.4) == 0.0);
    CHECK(gfx_pow(1, 2.4) == 1.0);
    CHECK(gfx_pow(5, 0) == 1.0);
    double we = 0, wl = 0, wp = 0;
    for (int i = 0; i < 200000; i++) {
        double x = t_range(-60, 60);
        double r = fabs(gfx_exp2(x) / exp2(x) - 1);
        if (r > we) we = r;
        double y = t_range(1e-9, 1e9);
        double l = fabs(gfx_log2(y) - log2(y));
        if (l > wl) wl = l;
        double b = t_unit(), e = t_range(0.1, 3);
        double p = fabs(gfx_pow(b, e) - pow(b, e));
        if (p > wp) wp = p;
    }
    CHECK_NEAR(we, 0, 1e-14);
    CHECK_NEAR(wl, 0, 1e-14);
    CHECK_NEAR(wp, 0, 1e-13);
}

static void test_atan2(void) {
    CHECK(gfx_atan2d(0, 1) == 0);
    CHECK_NEAR(gfx_atan2d(1, 0), 1.5707963267948966, 1e-15);
    CHECK_NEAR(gfx_atan2d(0, -1), 3.141592653589793, 1e-15);
    CHECK_NEAR(gfx_atan2d(-1, -1), -2.356194490192345, 1e-15);
    double worst = 0;
    for (int i = 0; i < 400000; i++) {
        double y = t_range(-100, 100), x = t_range(-100, 100);
        if ((i & 7) == 0) y *= 1e-6;
        double e = fabs(gfx_atan2d(y, x) - atan2(y, x));
        if (e > worst) worst = e;
    }
    CHECK_NEAR(worst, 0, 1e-14);
}

static void test_isfinite(void) {
    CHECK(gfx_isfinite(1.0f));
    CHECK(!gfx_isfinite(INFINITY));
    CHECK(!gfx_isfinite(-INFINITY));
    CHECK(!gfx_isfinite(NAN));
}

static int same_m(gfx_matrix a, gfx_matrix b, double tol) {
    return fabs(a.a - b.a) <= tol && fabs(a.b - b.b) <= tol && fabs(a.c - b.c) <= tol &&
           fabs(a.d - b.d) <= tol && fabs(a.e - b.e) <= tol && fabs(a.f - b.f) <= tol;
}

static void test_matrix(void) {
    gfx_matrix id = gfx_matrix_identity();
    gfx_point p = gfx_matrix_apply(id, (gfx_point){ 3, 4 });
    CHECK(p.x == 3 && p.y == 4);
    /* scale first, then translate */
    gfx_matrix m = gfx_matrix_mul(gfx_matrix_scale(2, 3), gfx_matrix_translate(10, 20));
    p = gfx_matrix_apply(m, (gfx_point){ 1, 1 });
    CHECK(p.x == 12 && p.y == 23);
    /* the other order */
    m = gfx_matrix_mul(gfx_matrix_translate(10, 20), gfx_matrix_scale(2, 3));
    p = gfx_matrix_apply(m, (gfx_point){ 1, 1 });
    CHECK(p.x == 22 && p.y == 63);
    /* rotation by 90 degrees */
    p = gfx_matrix_apply(gfx_matrix_rotate(1.5707963267948966f), (gfx_point){ 1, 0 });
    CHECK_NEAR(p.x, 0, 1e-6);
    CHECK_NEAR(p.y, 1, 1e-6);
    /* inverse */
    gfx_matrix inv;
    m = gfx_matrix_mul(gfx_matrix_rotate(0.3f), gfx_matrix_mul(gfx_matrix_scale(2, 5), gfx_matrix_translate(7, -3)));
    CHECK(gfx_matrix_invert(m, &inv) == GFX_OK);
    CHECK(same_m(gfx_matrix_mul(m, inv), id, 1e-5));
    CHECK(gfx_matrix_invert(gfx_matrix_scale(0, 1), &inv) == GFX_EINVAL);
}

int main(void) {
    test_sqrt();
    test_sin_cos();
    test_huge_angles();
    test_floor_ceil();
    test_exp_log_pow();
    test_atan2();
    test_isfinite();
    test_matrix();
    CHECK_DONE("test_gfx_math");
}
