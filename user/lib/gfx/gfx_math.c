/* c2o-gfx: deterministic maths and 2D matrices. Our own code.
 *
 * Square root, floor and ceil are single IEEE operations (correctly
 * rounded or exact), so the compiler's builtins are used: on AArch64 they
 * become FSQRT, FRINTM and FRINTP, not library calls. Sine, cosine,
 * exp2 and log2 are our own Taylor and atanh series evaluated in double
 * with a fixed operation order, so they give the same bits everywhere
 * (the build forbids fused multiply-add contraction). Accuracy, checked by
 * the host tests against libm: sin/cos within 4e-7 for |x| <= 1000,
 * exp2/log2 within 1e-14.
 */
#include "gfx.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

typedef union { double d; uint64_t u; } f64bits;
typedef union { float f; uint32_t u; } f32bits;

float gfx_sqrtf(float x) { return __builtin_sqrtf(x); }
float gfx_floorf(float x) { return __builtin_floorf(x); }
float gfx_ceilf(float x) { return __builtin_ceilf(x); }

int gfx_isfinite(float x) {
    f32bits b = { .f = x };
    return (b.u & 0x7f800000u) != 0x7f800000u;
}

/* pi/2 split in two doubles (Cody-Waite) so k*pi/2 is subtracted exactly
 * enough for |x| up to about 1e6. */
#define PIO2_HI 1.5707963267341256e+00 /* first 33 bits of pi/2 */
#define PIO2_LO 6.0771005065061922e-11 /* pi/2 - PIO2_HI */
#define TWO_OVER_PI 6.3661977236758138e-01

/* sin and cos of r in [-pi/4, pi/4], Taylor series to the 13th/14th power. */
static double sin_poly(double r) {
    double r2 = r * r;
    double p = 1.0 / 6227020800.0;            /* 1/13! */
    p = -1.0 / 39916800.0 + r2 * p;           /* 1/11! */
    p = 1.0 / 362880.0 + r2 * p;              /* 1/9! */
    p = -1.0 / 5040.0 + r2 * p;               /* 1/7! */
    p = 1.0 / 120.0 + r2 * p;                 /* 1/5! */
    p = -1.0 / 6.0 + r2 * p;                  /* 1/3! */
    return r + r * r2 * p;
}
static double cos_poly(double r) {
    double r2 = r * r;
    double p = 1.0 / 87178291200.0;           /* 1/14! */
    p = -1.0 / 479001600.0 + r2 * p;          /* 1/12! */
    p = 1.0 / 3628800.0 + r2 * p;             /* 1/10! */
    p = -1.0 / 40320.0 + r2 * p;              /* 1/8! */
    p = 1.0 / 720.0 + r2 * p;                 /* 1/6! */
    p = -1.0 / 24.0 + r2 * p;                 /* 1/4! */
    p = 0.5 + r2 * p;                         /* 1/2! */
    return 1.0 - r2 * p;
}

/* 2*pi split: the high part has 26 bits, so n * TWO_PI_HI is exact for
 * |n| < 2^27 (|x| up to about 8e8). */
#define TWO_PI_HI 6.283185243606567
#define TWO_PI_LO 6.357301884918343e-08

/* Reduce x to r in [-pi/4, pi/4] and the quadrant k (x = k*pi/2 + r).
 * Large |x| is first brought into one turn; past about 1e9 the result has
 * no accuracy left (a float can't name the angle) but stays finite, and
 * beyond 1e15 the angle is taken as 0. No out-of-range conversions. */
static double reduce(double x, int64_t *k) {
    if (x > 1e5 || x < -1e5) {
        double n = __builtin_floor(x / (TWO_PI_HI + TWO_PI_LO));
        x = (x - n * TWO_PI_HI) - n * TWO_PI_LO;
        if (!(x > -1e15 && x < 1e15)) x = 0;
    }
    double q = __builtin_floor(x * TWO_OVER_PI + 0.5);
    *k = (int64_t)q;
    return (x - q * PIO2_HI) - q * PIO2_LO;
}

float gfx_sinf(float xf) {
    if (!gfx_isfinite(xf)) return xf - xf; /* NaN */
    int64_t k;
    double r = reduce((double)xf, &k);
    double v;
    switch (k & 3) {
    case 0: v = sin_poly(r); break;
    case 1: v = cos_poly(r); break;
    case 2: v = -sin_poly(r); break;
    default: v = -cos_poly(r); break;
    }
    return (float)(v > 1 ? 1 : v < -1 ? -1 : v);
}

float gfx_cosf(float xf) {
    if (!gfx_isfinite(xf)) return xf - xf;
    int64_t k;
    double r = reduce((double)xf, &k);
    double v;
    switch (k & 3) {
    case 0: v = cos_poly(r); break;
    case 1: v = -sin_poly(r); break;
    case 2: v = -cos_poly(r); break;
    default: v = sin_poly(r); break;
    }
    return (float)(v > 1 ? 1 : v < -1 ? -1 : v);
}

/* 2^n for an integer n in [-1022, 1023]. */
static double pow2i(int64_t n) {
    f64bits b = { .u = (uint64_t)(n + 1023) << 52 };
    return b.d;
}

#define LN2 6.9314718055994531e-01

double gfx_exp2(double x) {
    if (x != x) return x;
    if (x >= 1024.0) return __builtin_inf();
    if (x < -1074.0) return 0.0;
    double n = __builtin_floor(x + 0.5);
    double f = (x - n) * LN2; /* |f| <= ln2/2 */
    /* e^f, Taylor series to the 13th power */
    double p = 1.0 / 6227020800.0;
    p = 1.0 / 479001600.0 + f * p;
    p = 1.0 / 39916800.0 + f * p;
    p = 1.0 / 3628800.0 + f * p;
    p = 1.0 / 362880.0 + f * p;
    p = 1.0 / 40320.0 + f * p;
    p = 1.0 / 5040.0 + f * p;
    p = 1.0 / 720.0 + f * p;
    p = 1.0 / 120.0 + f * p;
    p = 1.0 / 24.0 + f * p;
    p = 1.0 / 6.0 + f * p;
    p = 0.5 + f * p;
    p = 1.0 + f * p;
    p = 1.0 + f * p;
    int64_t ni = (int64_t)n;
    if (ni < -1022) return p * pow2i(ni + 600) * pow2i(-600); /* into the subnormals */
    if (ni > 1023) return p * pow2i(1023) * 2.0;              /* x just under 1024 */
    return p * pow2i(ni);
}

double gfx_log2(double x) {
    if (x != x || x < 0) return __builtin_nan("");
    if (x == 0) return -__builtin_inf();
    if (x == __builtin_inf()) return x;
    f64bits b = { .d = x };
    int64_t e = (int64_t)((b.u >> 52) & 0x7ff);
    if (e == 0) { /* subnormal: scale up first */
        b.d = x * pow2i(64);
        e = (int64_t)((b.u >> 52) & 0x7ff) - 64;
    }
    e -= 1023;
    b.u = (b.u & 0x000fffffffffffffull) | 0x3ff0000000000000ull; /* m in [1, 2) */
    double m = b.d;
    if (m > 1.4142135623730951) { m *= 0.5; e += 1; }
    /* ln m = 2 atanh(s), s = (m-1)/(m+1), |s| <= 0.1716 */
    double s = (m - 1.0) / (m + 1.0);
    double s2 = s * s;
    double p = 1.0 / 23.0;
    p = 1.0 / 21.0 + s2 * p;
    p = 1.0 / 19.0 + s2 * p;
    p = 1.0 / 17.0 + s2 * p;
    p = 1.0 / 15.0 + s2 * p;
    p = 1.0 / 13.0 + s2 * p;
    p = 1.0 / 11.0 + s2 * p;
    p = 1.0 / 9.0 + s2 * p;
    p = 1.0 / 7.0 + s2 * p;
    p = 1.0 / 5.0 + s2 * p;
    p = 1.0 / 3.0 + s2 * p;
    p = 1.0 + s2 * p;
    double ln_m = 2.0 * s * p;
    return (double)e + ln_m / LN2;
}

double gfx_pow(double x, double y) {
    if (y == 0) return 1.0;
    if (x == 1.0) return 1.0;
    if (x <= 0) return 0.0;
    return gfx_exp2(y * gfx_log2(x));
}

/* ---- matrices ---- */
gfx_matrix gfx_matrix_identity(void) { return (gfx_matrix){ 1, 0, 0, 1, 0, 0 }; }
gfx_matrix gfx_matrix_translate(float tx, float ty) { return (gfx_matrix){ 1, 0, 0, 1, tx, ty }; }
gfx_matrix gfx_matrix_scale(float sx, float sy) { return (gfx_matrix){ sx, 0, 0, sy, 0, 0 }; }
gfx_matrix gfx_matrix_rotate(float r) {
    float s = gfx_sinf(r), c = gfx_cosf(r);
    return (gfx_matrix){ c, s, -s, c, 0, 0 };
}

gfx_matrix gfx_matrix_mul(gfx_matrix m, gfx_matrix n) {
    /* n * m: apply m first, then n */
    gfx_matrix r;
    r.a = n.a * m.a + n.c * m.b;
    r.b = n.b * m.a + n.d * m.b;
    r.c = n.a * m.c + n.c * m.d;
    r.d = n.b * m.c + n.d * m.d;
    r.e = n.a * m.e + n.c * m.f + n.e;
    r.f = n.b * m.e + n.d * m.f + n.f;
    return r;
}

int gfx_matrix_invert(gfx_matrix m, gfx_matrix *out) {
    double det = (double)m.a * m.d - (double)m.b * m.c;
    if (det == 0 || det != det || !gfx_isfinite((float)det)) return GFX_EINVAL;
    double id = 1.0 / det;
    gfx_matrix r;
    r.a = (float)(m.d * id);
    r.b = (float)(-m.b * id);
    r.c = (float)(-m.c * id);
    r.d = (float)(m.a * id);
    r.e = (float)(((double)m.c * m.f - (double)m.d * m.e) * id);
    r.f = (float)(((double)m.b * m.e - (double)m.a * m.f) * id);
    if (!gfx_isfinite(r.a) || !gfx_isfinite(r.b) || !gfx_isfinite(r.c) || !gfx_isfinite(r.d) ||
        !gfx_isfinite(r.e) || !gfx_isfinite(r.f))
        return GFX_EINVAL;
    *out = r;
    return GFX_OK;
}

gfx_point gfx_matrix_apply(gfx_matrix m, gfx_point p) {
    return (gfx_point){ m.a * p.x + m.c * p.y + m.e, m.b * p.x + m.d * p.y + m.f };
}

/* atan on [0, 1]: two half-angle steps (atan z = 2 atan(z / (1 + sqrt(1 + z^2))))
 * bring z under tan(pi/16) ~ 0.2, then atan z = sum (-1)^k z^(2k+1) / (2k+1)
 * for k = 0..12 (the next term is below 1e-19). */
static double atan01(double z) {
    for (int i = 0; i < 2; i++) z = z / (1.0 + __builtin_sqrt(1.0 + z * z));
    double z2 = z * z;
    double p = 1.0 / 25.0;                     /* k = 12 */
    for (int k = 11; k >= 0; k--) p = ((k & 1) ? -1.0 : 1.0) / (2 * k + 1) + z2 * p;
    return 4.0 * z * p;
}

#define PI_D 3.14159265358979323846

double gfx_atan2d(double y, double x) {
    if (x != x || y != y) return x + y;
    double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (ax == 0 && ay == 0) return 0;
    double a;
    if (ay <= ax) a = atan01(ay / ax);
    else a = PI_D / 2 - atan01(ax / ay);
    if (x < 0) a = PI_D - a;
    return y < 0 ? -a : a;
}
