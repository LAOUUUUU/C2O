/* SHA-512. Our own code, written from FIPS 180-4 (Secure Hash Standard):
 * section 4.1.3 (functions), 4.2.3 (constants: the first 64 bits of the
 * fractional parts of the cube roots of the first 80 primes), 5.1.2
 * (padding), 5.3.5 (initial value: square roots of the first 8 primes) and
 * 6.4.2 (the computation). The constants were derived from the primes with
 * exact integer roots, not copied; the host test checks the digests against
 * Python's hashlib. */
#include "sha512.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

static const uint64_t K[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull,
};

static const uint64_t H0[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull,
};

static uint64_t ror(uint64_t x, unsigned n) { return x >> n | x << (64 - n); }

static uint64_t rd64be(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | p[i];
    return v;
}

static void wr64be(uint8_t *p, uint64_t v) {
    for (int i = 7; i >= 0; i--, v >>= 8) p[i] = (uint8_t)v;
}

static void block(uint64_t h[8], const uint8_t *p) {
    uint64_t w[80];
    for (int t = 0; t < 16; t++) w[t] = rd64be(p + 8 * t);
    for (int t = 16; t < 80; t++) {
        uint64_t s0 = ror(w[t - 15], 1) ^ ror(w[t - 15], 8) ^ (w[t - 15] >> 7);
        uint64_t s1 = ror(w[t - 2], 19) ^ ror(w[t - 2], 61) ^ (w[t - 2] >> 6);
        w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int t = 0; t < 80; t++) {
        uint64_t t1 = k + (ror(e, 14) ^ ror(e, 18) ^ ror(e, 41)) + ((e & f) ^ (~e & g)) + K[t] + w[t];
        uint64_t t2 = (ror(a, 28) ^ ror(a, 34) ^ ror(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

void sha512_init(struct sha512 *c) {
    memcpy(c->h, H0, sizeof H0);
    c->len = 0;
    c->fill = 0;
}

void sha512_update(struct sha512 *c, const void *data, size_t n) {
    const uint8_t *p = data;
    c->len += n;
    if (c->fill) {
        size_t k = SHA512_BLOCK - c->fill;
        if (k > n) k = n;
        memcpy(c->buf + c->fill, p, k);
        c->fill += (unsigned)k;
        p += k;
        n -= k;
        if (c->fill < SHA512_BLOCK) return;
        block(c->h, c->buf);
        c->fill = 0;
    }
    for (; n >= SHA512_BLOCK; p += SHA512_BLOCK, n -= SHA512_BLOCK) block(c->h, p);
    if (n) memcpy(c->buf, p, n);
    c->fill = (unsigned)n;
}

void sha512_final(struct sha512 *c, uint8_t out[SHA512_DIGEST]) {
    uint64_t bits_hi = c->len >> 61, bits_lo = c->len << 3;   /* 128-bit length in bits */
    c->buf[c->fill++] = 0x80;
    if (c->fill > SHA512_BLOCK - 16) {
        memset(c->buf + c->fill, 0, SHA512_BLOCK - c->fill);
        block(c->h, c->buf);
        c->fill = 0;
    }
    memset(c->buf + c->fill, 0, SHA512_BLOCK - 16 - c->fill);
    wr64be(c->buf + SHA512_BLOCK - 16, bits_hi);
    wr64be(c->buf + SHA512_BLOCK - 8, bits_lo);
    block(c->h, c->buf);
    for (int i = 0; i < 8; i++) wr64be(out + 8 * i, c->h[i]);
    memset(c, 0, sizeof *c);
}

void sha512(const void *data, size_t n, uint8_t out[SHA512_DIGEST]) {
    struct sha512 c;
    sha512_init(&c);
    sha512_update(&c, data, n);
    sha512_final(&c, out);
}
