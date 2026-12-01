/* Ed25519 signature checks. Our own code, written from RFC 8032 section 5.1
 * (field, curve, encoding 5.1.2, decoding 5.1.3, point addition and
 * doubling in extended coordinates 5.1.4, verification 5.1.7) and FIPS
 * 186-5 section 7 (canonical encodings, cofactored check). No code from
 * any library. Verify only: every input is public, so nothing here needs
 * to be constant-time; it is plain, bounds-free arithmetic with no UB.
 *
 * Field elements are five 51-bit limbs (value = sum v[i] * 2^(51 i)),
 * multiplied with 128-bit products; 2^255 = 19 (mod p) folds the top back.
 * Constants (d, sqrt(-1), the base point) are computed from their
 * definitions on each call rather than written out, so none can be
 * mistyped; it costs a few exponentiations, small next to the two scalar
 * multiplications. */
#include "ed25519.h"
#include "sha512.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

typedef unsigned __int128 u128;
#define MASK51 ((1ull << 51) - 1)

typedef struct { uint64_t v[5]; } fe;

static void fe_set(fe *r, uint64_t n) {
    memset(r, 0, sizeof *r);
    r->v[0] = n;   /* callers pass n < 2^51 */
}

/* Bring limbs back under 2^51 (+ a little in v[0]). */
static void fe_carry(fe *r) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 4; i++) {
            r->v[i + 1] += r->v[i] >> 51;
            r->v[i] &= MASK51;
        }
        uint64_t c = r->v[4] >> 51;
        r->v[4] &= MASK51;
        r->v[0] += 19 * c;
    }
}

static void fe_add(fe *r, const fe *a, const fe *b) {
    for (int i = 0; i < 5; i++) r->v[i] = a->v[i] + b->v[i];
    fe_carry(r);
}

/* a - b, computed as a + 4p - b so no limb goes negative (b's limbs are
 * below 2^52 after any operation here, 4p's are about 2^53). */
static void fe_sub(fe *r, const fe *a, const fe *b) {
    r->v[0] = a->v[0] + 4 * (MASK51 - 18) - b->v[0];
    for (int i = 1; i < 5; i++) r->v[i] = a->v[i] + 4 * MASK51 - b->v[i];
    fe_carry(r);
}

static void fe_mul(fe *r, const fe *a, const fe *b) {
    const uint64_t *x = a->v, *y = b->v;
    uint64_t y19[5];
    for (int i = 0; i < 5; i++) y19[i] = 19 * y[i];
    u128 t[5];
    t[0] = (u128)x[0] * y[0] + (u128)x[1] * y19[4] + (u128)x[2] * y19[3] + (u128)x[3] * y19[2] + (u128)x[4] * y19[1];
    t[1] = (u128)x[0] * y[1] + (u128)x[1] * y[0] + (u128)x[2] * y19[4] + (u128)x[3] * y19[3] + (u128)x[4] * y19[2];
    t[2] = (u128)x[0] * y[2] + (u128)x[1] * y[1] + (u128)x[2] * y[0] + (u128)x[3] * y19[4] + (u128)x[4] * y19[3];
    t[3] = (u128)x[0] * y[3] + (u128)x[1] * y[2] + (u128)x[2] * y[1] + (u128)x[3] * y[0] + (u128)x[4] * y19[4];
    t[4] = (u128)x[0] * y[4] + (u128)x[1] * y[3] + (u128)x[2] * y[2] + (u128)x[3] * y[1] + (u128)x[4] * y[0];
    for (int i = 0; i < 4; i++) {
        t[i + 1] += t[i] >> 51;
        r->v[i] = (uint64_t)t[i] & MASK51;
    }
    u128 f = (u128)r->v[0] + (u128)19 * (uint64_t)(t[4] >> 51);   /* 2^255 = 19 */
    r->v[4] = (uint64_t)t[4] & MASK51;
    r->v[0] = (uint64_t)f & MASK51;
    r->v[1] += (uint64_t)(f >> 51);
    fe_carry(r);
}

static void fe_sq(fe *r, const fe *a) { fe_mul(r, a, a); }

/* The unique representative in [0, p), little-endian. */
static void fe_tobytes(uint8_t out[32], const fe *a) {
    fe t = *a;
    fe_carry(&t);
    /* Now t < 2^255 + 19 < 2p: subtract p once if t >= p, i.e. if
     * t + 19 reaches 2^255. */
    uint64_t q = (t.v[0] + 19) >> 51;
    for (int i = 1; i < 5; i++) q = (t.v[i] + q) >> 51;
    t.v[0] += 19 * q;
    for (int i = 0; i < 4; i++) {
        t.v[i + 1] += t.v[i] >> 51;
        t.v[i] &= MASK51;
    }
    t.v[4] &= MASK51;   /* drops q * 2^255 */
    memset(out, 0, 32);
    for (int bit = 0; bit < 255; bit++)
        if (t.v[bit / 51] >> (bit % 51) & 1) out[bit / 8] |= (uint8_t)(1u << (bit % 8));
}

/* The low 255 bits of in (the caller checks they are below p). */
static void fe_frombytes(fe *r, const uint8_t in[32]) {
    memset(r, 0, sizeof *r);
    for (int bit = 0; bit < 255; bit++)
        if (in[bit / 8] >> (bit % 8) & 1) r->v[bit / 51] |= 1ull << (bit % 51);
}

static int fe_eq(const fe *a, const fe *b) {
    uint8_t x[32], y[32];
    fe_tobytes(x, a);
    fe_tobytes(y, b);
    return memcmp(x, y, 32) == 0;
}

static int fe_iszero(const fe *a) {
    fe z;
    fe_set(&z, 0);
    return fe_eq(a, &z);
}

static int fe_isodd(const fe *a) {
    uint8_t x[32];
    fe_tobytes(x, a);
    return x[0] & 1;
}

static void fe_neg(fe *r, const fe *a) {
    fe z;
    fe_set(&z, 0);
    fe_sub(r, &z, a);
}

/* a^e, e a 256-bit little-endian exponent (square and multiply). */
static void fe_pow(fe *r, const fe *a, const uint8_t e[32]) {
    fe acc;
    fe_set(&acc, 1);
    for (int bit = 255; bit >= 0; bit--) {
        fe_sq(&acc, &acc);
        if (e[bit / 8] >> (bit % 8) & 1) fe_mul(&acc, &acc, a);
    }
    *r = acc;
}

/* Exponents, little-endian: p - 2 = 2^255 - 21, (p - 5) / 8 = 2^252 - 3,
 * (p - 1) / 4 = 2^253 - 5. */
static void exponent(uint8_t e[32], uint8_t low, uint8_t top) {
    memset(e, 0xff, 32);
    e[0] = low;
    e[31] = top;
}

static void fe_inv(fe *r, const fe *a) {
    uint8_t e[32];
    exponent(e, 0xeb, 0x7f);
    fe_pow(r, a, e);
}

/* ---- the curve: -x^2 + y^2 = 1 + d x^2 y^2 ---- */
typedef struct { fe X, Y, Z, T; } ge;   /* x = X/Z, y = Y/Z, x y = T/Z */

struct curve {
    fe d, d2, sqrtm1;
    ge B;
};

static void ge_identity(ge *p) {
    fe_set(&p->X, 0);
    fe_set(&p->Y, 1);
    fe_set(&p->Z, 1);
    fe_set(&p->T, 0);
}

/* RFC 8032 5.1.4, the complete addition law (any two points). */
static void ge_add(ge *r, const ge *p, const ge *q, const struct curve *c) {
    fe a, b, t1, t2, cc, dd, e, f, g, h;
    fe_sub(&t1, &p->Y, &p->X);
    fe_sub(&t2, &q->Y, &q->X);
    fe_mul(&a, &t1, &t2);
    fe_add(&t1, &p->Y, &p->X);
    fe_add(&t2, &q->Y, &q->X);
    fe_mul(&b, &t1, &t2);
    fe_mul(&cc, &p->T, &q->T);
    fe_mul(&cc, &cc, &c->d2);
    fe_mul(&dd, &p->Z, &q->Z);
    fe_add(&dd, &dd, &dd);
    fe_sub(&e, &b, &a);
    fe_sub(&f, &dd, &cc);
    fe_add(&g, &dd, &cc);
    fe_add(&h, &b, &a);
    fe_mul(&r->X, &e, &f);
    fe_mul(&r->Y, &g, &h);
    fe_mul(&r->T, &e, &h);
    fe_mul(&r->Z, &f, &g);
}

/* RFC 8032 5.1.4, doubling. */
static void ge_dbl(ge *r, const ge *p) {
    fe a, b, cc, h, e, g, f, t;
    fe_sq(&a, &p->X);
    fe_sq(&b, &p->Y);
    fe_sq(&cc, &p->Z);
    fe_add(&cc, &cc, &cc);
    fe_add(&h, &a, &b);
    fe_add(&t, &p->X, &p->Y);
    fe_sq(&t, &t);
    fe_sub(&e, &h, &t);
    fe_sub(&g, &a, &b);
    fe_add(&f, &cc, &g);
    fe_mul(&r->X, &e, &f);
    fe_mul(&r->Y, &g, &h);
    fe_mul(&r->T, &e, &h);
    fe_mul(&r->Z, &f, &g);
}

static void ge_neg(ge *r, const ge *p) {
    fe_neg(&r->X, &p->X);
    r->Y = p->Y;
    r->Z = p->Z;
    fe_neg(&r->T, &p->T);
}

static int ge_is_identity(const ge *p) {
    return fe_iszero(&p->X) && fe_eq(&p->Y, &p->Z);
}

/* [8]P is the identity. */
static int ge_small_order(const ge *p) {
    ge q;
    ge_dbl(&q, p);
    ge_dbl(&q, &q);
    ge_dbl(&q, &q);
    return ge_is_identity(&q);
}

/* [s]P, s 256-bit little-endian (double and add, top bit first). */
static void ge_scalarmult(ge *r, const uint8_t s[32], const ge *p, const struct curve *c) {
    ge acc;
    ge_identity(&acc);
    for (int bit = 255; bit >= 0; bit--) {
        ge_dbl(&acc, &acc);
        if (s[bit / 8] >> (bit % 8) & 1) ge_add(&acc, &acc, p, c);
    }
    *r = acc;
}

/* a < b for 32-byte little-endian numbers. */
static int lt32(const uint8_t *a, const uint8_t *b) {
    for (int i = 31; i >= 0; i--)
        if (a[i] != b[i]) return a[i] < b[i];
    return 0;
}

static const uint8_t P_BYTES[32] = {
    0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f,
};

/* RFC 8032 5.1.3. 0, or -1 if s is not a canonical encoding of a point. */
static int ge_decode(ge *r, const uint8_t s[32], const struct curve *c) {
    uint8_t yb[32];
    memcpy(yb, s, 32);
    int sign = yb[31] >> 7;
    yb[31] &= 0x7f;
    if (!lt32(yb, P_BYTES)) return -1;   /* y >= p */

    fe y, y2, u, v, one, v3, v7, x, t, vx2, negu;
    uint8_t e[32];
    fe_frombytes(&y, yb);
    fe_set(&one, 1);
    fe_sq(&y2, &y);
    fe_sub(&u, &y2, &one);              /* u = y^2 - 1 */
    fe_mul(&v, &c->d, &y2);
    fe_add(&v, &v, &one);               /* v = d y^2 + 1 */
    fe_sq(&v3, &v);
    fe_mul(&v3, &v3, &v);               /* v^3 */
    fe_sq(&v7, &v3);
    fe_mul(&v7, &v7, &v);               /* v^7 */
    fe_mul(&t, &u, &v7);
    exponent(e, 0xfd, 0x0f);
    fe_pow(&t, &t, e);                  /* (u v^7)^((p-5)/8) */
    fe_mul(&x, &u, &v3);
    fe_mul(&x, &x, &t);                 /* candidate x = u v^3 (u v^7)^((p-5)/8) */
    fe_sq(&vx2, &x);
    fe_mul(&vx2, &vx2, &v);
    fe_neg(&negu, &u);
    if (fe_eq(&vx2, &u)) {
        /* x is a root */
    } else if (fe_eq(&vx2, &negu)) {
        fe_mul(&x, &x, &c->sqrtm1);
    } else {
        return -1;                      /* no square root: not on the curve */
    }
    if (fe_iszero(&x) && sign) return -1;
    if (fe_isodd(&x) != sign) fe_neg(&x, &x);
    r->X = x;
    r->Y = y;
    fe_set(&r->Z, 1);
    fe_mul(&r->T, &x, &y);
    return 0;
}

static void curve_init(struct curve *c) {
    fe a, b;
    uint8_t e[32];
    fe_set(&a, 121665);
    fe_neg(&a, &a);
    fe_set(&b, 121666);
    fe_inv(&b, &b);
    fe_mul(&c->d, &a, &b);              /* d = -121665 / 121666 */
    fe_add(&c->d2, &c->d, &c->d);
    fe_set(&a, 2);
    exponent(e, 0xfb, 0x1f);
    fe_pow(&c->sqrtm1, &a, e);          /* 2^((p-1)/4) */
    /* B: y = 4/5, x even (RFC 8032 5.1). */
    fe_set(&a, 5);
    fe_inv(&a, &a);
    fe_set(&b, 4);
    fe_mul(&a, &a, &b);
    uint8_t yb[32];
    fe_tobytes(yb, &a);
    (void)ge_decode(&c->B, yb, c);
}

/* ---- scalars mod L = 2^252 + 27742317777372353535851937790883648493 ---- */
static const uint64_t L_LIMBS[4] = {
    0x5812631a5cf5d3edull, 0x14def9dea2f79cd6ull, 0, 0x1000000000000000ull,
};

static const uint8_t L_BYTES[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

/* out = in (512 bits, little-endian) mod L, one bit at a time: r stays
 * below L < 2^253, so 2r + 1 fits in four 64-bit limbs. */
static void sc_reduce(uint8_t out[32], const uint8_t in[64]) {
    uint64_t r[4] = { 0, 0, 0, 0 };
    for (int bit = 511; bit >= 0; bit--) {
        for (int i = 3; i > 0; i--) r[i] = r[i] << 1 | r[i - 1] >> 63;
        r[0] = r[0] << 1 | (uint64_t)(in[bit / 8] >> (bit % 8) & 1);
        int geq = 1;   /* r >= L ? */
        for (int i = 3; i >= 0; i--)
            if (r[i] != L_LIMBS[i]) { geq = r[i] > L_LIMBS[i]; break; }
        if (geq) {
            uint64_t borrow = 0;
            for (int i = 0; i < 4; i++) {
                uint64_t d = r[i] - L_LIMBS[i] - borrow;
                borrow = (r[i] < L_LIMBS[i] || (r[i] == L_LIMBS[i] && borrow)) ? 1 : 0;
                r[i] = d;
            }
        }
    }
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(r[i / 8] >> (8 * (i % 8)));
}

int ed25519_verify_pieces(const uint8_t sig[64], const uint8_t pub[32],
                          const struct ed25519_piece *pieces, int npieces) {
    if (!sig || !pub || npieces < 0 || (npieces && !pieces)) return ED25519_EARG;
    for (int i = 0; i < npieces; i++)
        if (!pieces[i].data && pieces[i].len) return ED25519_EARG;
    if (!lt32(sig + 32, L_BYTES)) return ED25519_ESCALAR;

    struct curve c;
    curve_init(&c);
    ge A, R;
    if (ge_decode(&A, pub, &c)) return ED25519_EPOINT;
    if (ge_small_order(&A)) return ED25519_ESMALL;
    if (ge_decode(&R, sig, &c)) return ED25519_EPOINT;
    if (ge_small_order(&R)) return ED25519_ESMALL;

    /* k = SHA-512(R || A || M) mod L */
    struct sha512 h;
    uint8_t digest[SHA512_DIGEST], k[32];
    sha512_init(&h);
    sha512_update(&h, sig, 32);
    sha512_update(&h, pub, 32);
    for (int i = 0; i < npieces; i++)
        if (pieces[i].len) sha512_update(&h, pieces[i].data, pieces[i].len);
    sha512_final(&h, digest);
    sc_reduce(k, digest);

    /* [8]([S]B - [k]A - R) must be the identity. */
    ge sb, ka, t;
    ge_scalarmult(&sb, sig + 32, &c.B, &c);
    ge_scalarmult(&ka, k, &A, &c);
    ge_neg(&ka, &ka);
    ge_add(&t, &sb, &ka, &c);
    ge_neg(&R, &R);
    ge_add(&t, &t, &R, &c);
    return ge_small_order(&t) ? ED25519_OK : ED25519_EBAD;
}

int ed25519_verify(const uint8_t sig[64], const void *msg, size_t len, const uint8_t pub[32]) {
    if (!msg && len) return ED25519_EARG;
    struct ed25519_piece p = { msg, len };
    return ed25519_verify_pieces(sig, pub, &p, 1);
}
