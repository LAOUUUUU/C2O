/* Shared helpers for the c2o-text Unicode tests. Our own code. */
#ifndef C2O_UCD_TEST_H
#define C2O_UCD_TEST_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "check.h"
#include "ucd.h"

#define CHECK_EQ(got, want) do { check_count++; long long g_ = (long long)(got), w_ = (long long)(want); \
    if (g_ != w_) { check_failures++; \
    fprintf(stderr, "%s:%d: got %lld, want %lld\n", __FILE__, __LINE__, g_, w_); } } while (0)

/* Code points to UTF-8 (valid scalar values only). */
static inline size_t t_put(char *out, uint32_t c) {
    if (c < 0x80) { out[0] = (char)c; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | (c >> 6)); out[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12)); out[1] = (char)(0x80 | ((c >> 6) & 63));
        out[2] = (char)(0x80 | (c & 63)); return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18)); out[1] = (char)(0x80 | ((c >> 12) & 63));
    out[2] = (char)(0x80 | ((c >> 6) & 63)); out[3] = (char)(0x80 | (c & 63));
    return 4;
}
#endif
