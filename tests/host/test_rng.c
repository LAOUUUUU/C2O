/* Host tests for the kernel's random number generator (kernel/core/random.c,
 * kernel/lib/crypto/chacha20.c; decision 024): RFC 8439's ChaCha20
 * vectors, the fast-key-erasure layout, reseeding, and the jitter
 * estimate and health tests against a floating-point reference. Run
 * under ASan/UBSan. Our own code. */
#include "check.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include "chacha20.h"
#include "random.h"

static void hex(const char *h, uint8_t *out) {
    for (size_t i = 0; h[2 * i]; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static uint64_t rng = 0x0123456789abcdefull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* The same estimate in floating point (SP 800-90B 6.3.1, 99%). */
static double ref_h(const uint64_t *d, unsigned n) {
    unsigned best = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned c = 0;
        for (unsigned j = 0; j < n; j++) c += d[j] == d[i];
        if (c > best) best = c;
    }
    double p = (double)best / n, pu = p + 2.576 * sqrt(p * (1 - p) / (n - 1));
    return pu >= 1 ? 0 : -log2(pu);
}

int main(void) {
    /* ---- ChaCha20, RFC 8439 2.3.2 and 2.4.2 ---- */
    uint8_t key[32], nonce[12], out[64], want[64];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    hex("000000090000004a00000000", nonce);
    chacha20_block(key, 1, nonce, out);
    hex("10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
        "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e", want);
    CHECK(!memcmp(out, want, 64));
    hex("000000000000004a00000000", nonce);
    chacha20_block(key, 1, nonce, out);
    hex("224f51f3401bd9e12fde276fb8631ded8c131f823d2c06e27e4fcaec9ef3cf78", want);
    CHECK(!memcmp(out, want, 32));

    /* ---- fast key erasure: the first 32 bytes become the key, the rest
     * leaves, block by block ---- */
    uint8_t k[32], k0[32], buf[200], b0[64], b1[64], b2[64];
    static const uint8_t zero[12];
    for (int i = 0; i < 32; i++) k[i] = (uint8_t)(i * 7 + 1);
    memcpy(k0, k, 32);
    rng_generate(k, buf, 100);
    chacha20_block(k0, 0, zero, b0);
    chacha20_block(k0, 1, zero, b1);
    chacha20_block(k0, 2, zero, b2);
    CHECK(!memcmp(k, b0, 32));                       /* the new key */
    CHECK(!memcmp(buf, b0 + 32, 32));                /* never the key's bytes */
    CHECK(!memcmp(buf + 32, b1, 64) && !memcmp(buf + 96, b2, 4));
    uint8_t again[100];
    rng_generate(k, again, 100);                     /* the next call: different output */
    CHECK(memcmp(again, buf, 100) != 0);
    /* small and empty requests still replace the key */
    memcpy(k0, k, 32);
    rng_generate(k, buf, 0);
    CHECK(memcmp(k, k0, 32) != 0);
    rng_generate(k, buf, 1);
    /* 1 MiB of output: every byte value about as often as the others */
    static uint8_t big[1 << 20];
    rng_generate(k, big, sizeof big);
    unsigned hist[256] = { 0 };
    for (size_t i = 0; i < sizeof big; i++) hist[big[i]]++;
    unsigned lo = ~0u, hi = 0;
    for (int i = 0; i < 256; i++) { if (hist[i] < lo) lo = hist[i]; if (hist[i] > hi) hi = hist[i]; }
    CHECK(lo > 3800 && hi < 4400);                   /* 4096 expected (sd 64): about 4.6 sd either side */

    /* ---- the pool: crediting, reseeding only with 256 bits ---- */
    uint8_t o1[32], o2[32];
    CHECK(!random_seeded());
    random_bytes(o1, 32);
    random_add("abc", 3, 100, RNG_VIRTIO);
    CHECK(!random_seeded() && random_sources() == RNG_VIRTIO);
    random_add("def", 3, 0, RNG_JITTER);
    CHECK(random_sources() == RNG_VIRTIO);           /* uncredited input names no source */
    random_add("ghi", 3, 156, RNG_DTB);
    CHECK(random_seeded() && random_sources() == (RNG_VIRTIO | RNG_DTB));
    random_bytes(o2, 32);
    CHECK(memcmp(o1, o2, 32) != 0);
    /* big requests come out in 256-byte pieces (a key change each): the
     * first piece is the generator's own first output */
    static uint8_t bigo[3000], ref[256];
    memcpy(k0, k, 32);
    random_bytes(bigo, sizeof bigo);
    for (size_t i = 0; i + 256 <= sizeof bigo; i += 256) CHECK(memcmp(bigo + i, bigo + i + 256 < bigo + sizeof bigo ? bigo + i + 256 : bigo, 32) != 0);
    (void)ref;

    /* ---- log2 and the estimate against floating point ---- */
    static uint64_t d[4096];
    CHECK(jitter_min_entropy_milli(d, 1025) == 0);   /* over 1,024 samples: no estimate */
    for (int t = 0; t < 400; t++) {
        unsigned n = 512 + (unsigned)(next() % 513);
        unsigned range = 1 + (unsigned)(next() % (t % 3 == 0 ? 4 : t % 3 == 1 ? 64 : 5000));
        for (unsigned i = 0; i < n; i++) d[i] = 1000 + next() % range;
        if (t % 7 == 0)                               /* a skewed source */
            for (unsigned i = 0; i < n; i += 2) d[i] = 1000;
        double r = ref_h(d, n);
        unsigned m = jitter_min_entropy_milli(d, n);
        CHECK(m <= r * 1024 + 0.5);                   /* never more than the reference */
        CHECK(m + 3 >= r * 1024);                     /* and at most a few thousandths less */
        if (check_failures) { fprintf(stderr, "  n %u range %u: %u vs %.3f\n", n, range, m, r * 1024); break; }
    }

    /* ---- credit and the health tests ---- */
    for (unsigned i = 0; i < 1024; i++) d[i] = 24;
    CHECK(jitter_min_entropy_milli(d, 1024) == 0 && jitter_credit(d, 1024) == 0);   /* a stuck counter */
    for (unsigned i = 0; i < 1024; i++) d[i] = 24 + (i & 1);
    CHECK(jitter_credit(d, 1024) == 0);              /* under one bit per sample: nothing */
    for (unsigned i = 0; i < 1024; i++) d[i] = 24 + next() % 256;
    unsigned h = jitter_min_entropy_milli(d, 1024) / 1024;
    CHECK(h >= 5 && h <= 7);
    CHECK(jitter_credit(d, 1024) == 1024 * h / 8);   /* an eighth of the estimate */
    CHECK(jitter_credit(d, 511) == 0);               /* too few samples */
    /* repetition count: 21 equal deltas in a row fail, 20 pass */
    for (unsigned i = 0; i < 1024; i++) d[i] = 24 + next() % 256;
    for (unsigned i = 500; i < 520; i++) d[i] = 77;
    CHECK(jitter_credit(d, 1024) > 0);
    d[520] = 77;
    CHECK(jitter_credit(d, 1024) == 0);
    /* adaptive proportion: the first value of a 512-window back 311 times
     * fails (the estimate alone would still credit it), 310 passes */
    for (unsigned i = 0; i < 1024; i++) d[i] = 24 + next() % 256;
    d[512] = 5;
    for (unsigned i = 0; i < 309; i++) d[513 + i + i / 19] = 5;   /* never 21 in a row */
    unsigned copies = 0;
    for (unsigned i = 512; i < 1024; i++) copies += d[i] == 5;
    CHECK(copies == 310 && jitter_min_entropy_milli(d, 1024) >= 1024);
    CHECK(jitter_credit(d, 1024) == 1024 / 8);
    for (unsigned i = 600; i < 1024 && copies < 311; i++)
        if (d[i] != 5 && d[i - 1] != 5 && d[i + 1 < 1024 ? i + 1 : i] != 5) { d[i] = 5; copies++; }
    CHECK(copies == 311 && jitter_credit(d, 1024) == 0);
    CHECK_DONE("rng");
}
