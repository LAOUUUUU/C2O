/* BLAKE2b. Our own code, written from RFC 7693: section 2.6 (the initial
 * value, which is SHA-512's: square roots of the first 8 primes, derived
 * here with exact integer roots), 2.7 (SIGMA), 3.1 to 3.3. Appendices C and
 * D (the reference code) were not read. */
#include "internal.h"

static const uint64_t IV[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull,
};
static const uint8_t SIGMA[10][16] = {
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
    { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
    {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
    {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
    {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
    { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
    { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
    {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
    { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 },
};

static uint64_t ror(uint64_t x, unsigned n) { return x >> n | x << (64 - n); }

static void mix(uint64_t v[16], int a, int b, int c, int d, uint64_t x, uint64_t y) {
    v[a] += v[b] + x; v[d] = ror(v[d] ^ v[a], 32);
    v[c] += v[d];     v[b] = ror(v[b] ^ v[c], 24);
    v[a] += v[b] + y; v[d] = ror(v[d] ^ v[a], 16);
    v[c] += v[d];     v[b] = ror(v[b] ^ v[c], 63);
}

static void compress(struct auth_blake2b *c, int last) {
    struct { uint64_t v[16], m[16]; } s;
    for (int i = 0; i < 16; i++) {
        s.m[i] = 0;
        for (int k = 7; k >= 0; k--) s.m[i] = s.m[i] << 8 | c->buf[8 * i + k];
    }
    for (int i = 0; i < 8; i++) { s.v[i] = c->h[i]; s.v[i + 8] = IV[i]; }
    s.v[12] ^= c->t[0];
    s.v[13] ^= c->t[1];
    if (last) s.v[14] = ~s.v[14];
    for (int r = 0; r < 12; r++) {
        const uint8_t *g = SIGMA[r % 10];
        for (int i = 0; i < 4; i++)
            mix(s.v, i, 4 + i, 8 + i, 12 + i, s.m[g[2 * i]], s.m[g[2 * i + 1]]);
        for (int i = 0; i < 4; i++)
            mix(s.v, i, 4 + (i + 1) % 4, 8 + (i + 2) % 4, 12 + (i + 3) % 4, s.m[g[8 + 2 * i]], s.m[g[9 + 2 * i]]);
    }
    for (int i = 0; i < 8; i++) c->h[i] ^= s.v[i] ^ s.v[i + 8];
    auth_wipe(&s, sizeof s);
}

static void count(struct auth_blake2b *c, uint32_t n) {
    c->t[0] += n;
    if (c->t[0] < n) c->t[1]++;
}

int auth_blake2b_init(struct auth_blake2b *c, size_t outlen, const void *key, size_t keylen) {
    if (!outlen || outlen > 64 || keylen > 64) return AUTH_EINVAL;
    memset(c, 0, sizeof *c);
    memcpy(c->h, IV, sizeof IV);
    c->h[0] ^= 0x01010000 ^ keylen << 8 ^ outlen;
    c->outlen = (uint32_t)outlen;
    if (keylen) {                        /* the key is a first block of its own */
        memcpy(c->buf, key, keylen);
        c->fill = 128;
    }
    return AUTH_OK;
}

/* A full buffer waits: only `final` knows whether it was the last block. */
void auth_blake2b_update(struct auth_blake2b *c, const void *data, size_t n) {
    const uint8_t *p = data;
    while (n) {
        if (c->fill == 128) {
            count(c, 128);
            compress(c, 0);
            c->fill = 0;
        }
        size_t k = 128 - c->fill;
        if (k > n) k = n;
        memcpy(c->buf + c->fill, p, k);
        c->fill += (uint32_t)k;
        p += k;
        n -= k;
    }
}

void auth_blake2b_final(struct auth_blake2b *c, void *out) {
    uint8_t *o = out;
    memset(c->buf + c->fill, 0, 128 - c->fill);
    count(c, c->fill);
    compress(c, 1);
    for (uint32_t i = 0; i < c->outlen; i++) o[i] = (uint8_t)(c->h[i / 8] >> 8 * (i % 8));
    auth_wipe(c, sizeof *c);
}
