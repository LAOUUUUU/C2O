/* Host tests for SHA-512 (kernel/lib/crypto/sha512.c), against digests made
 * by Python's hashlib (an independent implementation) for every length
 * 0-299 and some large ones, fed in one piece and in random pieces.
 * Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "sha512.h"
#include "sha512_vectors.h"

static void hex(const uint8_t *d, size_t n, char *out) {
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
    /* FIPS 180-4's "abc" example (also the RFC 8032 TEST SHA(abc) message). */
    {
        uint8_t d[SHA512_DIGEST];
        char h[2 * SHA512_DIGEST + 1];
        sha512("abc", 3, d);
        hex(d, sizeof d, h);
        CHECK_STR(h, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                     "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    }
    for (size_t v = 0; v < sizeof sha512_vectors / sizeof sha512_vectors[0]; v++) {
        unsigned n = sha512_vectors[v].len;
        uint8_t *m = malloc(n ? n : 1);   /* exact size: ASan sees over-reads */
        for (unsigned i = 0; i < n; i++) m[i] = (uint8_t)(i * 7 + n);
        uint8_t d[SHA512_DIGEST];
        char h[2 * SHA512_DIGEST + 1];

        sha512(m, n, d);
        hex(d, sizeof d, h);
        CHECK_STR(h, sha512_vectors[v].hex);

        /* The same message in random pieces, including empty ones. */
        struct sha512 c;
        sha512_init(&c);
        for (unsigned at = 0; at < n;) {
            unsigned k = (unsigned)(rnd() % 300);
            if (k > n - at) k = n - at;
            sha512_update(&c, m + at, k);
            at += k;
        }
        sha512_update(&c, m, 0);
        sha512_final(&c, d);
        hex(d, sizeof d, h);
        CHECK_STR(h, sha512_vectors[v].hex);
        free(m);
    }
    CHECK_DONE("test_sha512");
}
