/* Shared by c2o-auth's host tests. Our own code. */
#ifndef C2O_AUTH_TEST_H
#define C2O_AUTH_TEST_H
#include <stdlib.h>
#include "check.h"
#include "internal.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static uint64_t test_seed = 0x9E3779B97F4A7C15ull;
static inline uint32_t rnd(uint32_t n) {
    test_seed ^= test_seed >> 12; test_seed ^= test_seed << 25; test_seed ^= test_seed >> 27;
    return (uint32_t)((test_seed * 0x2545F4914F6CDD1Dull) >> 32) % n;
}

/* An exact-size heap copy, so ASan sees one byte too far. */
static inline char *exact(const void *p, size_t n) {
    char *q = malloc(n ? n : 1);
    if (!q) abort();
    if (n) memcpy(q, p, n);
    return n ? q : q + 1;
}
static inline void drop(char *q, size_t n) { free(n ? q : q - 1); }

static inline int all_zero(const void *p, size_t n) {
    const unsigned char *b = p;
    while (n && !*b) { b++; n--; }
    return n == 0;
}
#endif
