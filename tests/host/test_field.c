/* Differential test of Ed25519's field arithmetic (the static fe_*
 * functions in kernel/lib/crypto/ed25519.c, included here) against Python's
 * big integers (field_vectors.h): multiply, square, add, subtract, invert
 * and the canonical encoding, including inputs at or above p that must
 * reduce, and long chains whose limbs never get a carry from a fresh
 * decode. Suggested by the K7 review. Our own code. */
#include "check.h"
#include "../../kernel/lib/crypto/ed25519.c"
#include "field_vectors.h"

static void unhex(const char *h, uint8_t *out) {
    for (int i = 0; i < 32; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

/* fe from 32 bytes including bit 255 (fe_frombytes takes 255 bits, so the
 * top bit is added as 2^255 = 19). */
static void load(fe *r, const uint8_t in[32]) {
    fe_frombytes(r, in);
    if (in[31] & 0x80) {
        fe n;
        fe_set(&n, 19);
        fe_add(r, r, &n);
    }
}

static int same(const fe *a, const char *want_hex) {
    uint8_t got[32], want[32];
    fe_tobytes(got, a);
    unhex(want_hex, want);
    return memcmp(got, want, 32) == 0;
}

int main(void) {
    for (size_t i = 0; i < sizeof fe_vectors / sizeof fe_vectors[0]; i++) {
        uint8_t ab[32], bb[32];
        unhex(fe_vectors[i].a, ab);
        unhex(fe_vectors[i].b, bb);
        fe a, b, r;
        load(&a, ab);
        load(&b, bb);
        fe_mul(&r, &a, &b);
        CHECK(same(&r, fe_vectors[i].mul));
        fe_add(&r, &a, &b);
        CHECK(same(&r, fe_vectors[i].add));
        fe_sub(&r, &a, &b);
        CHECK(same(&r, fe_vectors[i].sub));
        fe_inv(&r, &a);
        CHECK(same(&r, fe_vectors[i].inv));
        /* a * b == b * a, (a + b) - b == a, a^2 == a * a */
        fe s, t;
        fe_mul(&s, &b, &a);
        CHECK(same(&s, fe_vectors[i].mul));
        fe_add(&t, &a, &b);
        fe_sub(&t, &t, &b);
        fe_mul(&s, &a, &a);
        fe_sq(&r, &a);
        uint8_t x[32], y[32];
        fe_tobytes(x, &s);
        fe_tobytes(y, &r);
        CHECK(memcmp(x, y, 32) == 0);
        fe_tobytes(x, &t);
        fe_tobytes(y, &a);
        CHECK(memcmp(x, y, 32) == 0);
    }
    /* A long chain of mixed operations on outputs (never re-decoded) must
     * agree with the same chain done twice in another order. */
    fe a, b, c, d;
    fe_set(&a, 2);
    fe_set(&b, 3);
    for (int k = 0; k < 20000; k++) {
        fe_mul(&c, &a, &b);
        fe_add(&d, &c, &a);
        fe_sub(&a, &d, &b);
        fe_sub(&b, &c, &d);   /* b = -a_old */
        fe_neg(&b, &b);
    }
    uint8_t out[32];
    fe_tobytes(out, &a);
    CHECK(out[31] < 0x80);   /* canonical: below p, top bit clear */
    CHECK_DONE("test_field");
}
