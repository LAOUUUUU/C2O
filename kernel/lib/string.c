/* The memory and string functions the compiler may call. Our own code. */
#include "kernel.h"
#ifdef STRING_TEST                              /* tests/host/test_kstring.c */
#define memset  k_memset
#define memcpy  k_memcpy
#define memmove k_memmove
#define memcmp  k_memcmp
#define strlen  k_strlen
#define strcmp  k_strcmp
#define strncmp k_strncmp
#endif

/* Eight bytes at any address. Normal memory only: device memory takes no
 * unaligned access; drivers go to it register by register. No FP registers here. */
typedef uint64_t __attribute__((aligned(1), may_alias)) word;

void *memset(void *d, int c, size_t n) {
    unsigned char *p = d;
    uint64_t v = (unsigned char)c * 0x0101010101010101ull;
    for (; n >= 32; n -= 32, p += 32) {
        word *w = (word *)p;
        w[0] = v, w[1] = v, w[2] = v, w[3] = v;
    }
    for (; n >= 8; n -= 8, p += 8) *(word *)p = v;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

/* From the start on. All of a step is read before any of it is written, so
 * this is right too where d is below s and they overlap. */
static void forward(unsigned char *a, const unsigned char *b, size_t n) {
    for (; n >= 32; n -= 32, a += 32, b += 32) {
        const word *s = (const word *)b;
        uint64_t v0 = s[0], v1 = s[1], v2 = s[2], v3 = s[3];
        word *d = (word *)a;
        d[0] = v0, d[1] = v1, d[2] = v2, d[3] = v3;
    }
    for (; n >= 8; n -= 8, a += 8, b += 8) *(word *)a = *(const word *)b;
    while (n--) *a++ = *b++;
}

void *memcpy(void *d, const void *s, size_t n) {
    forward(d, s, n);
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    unsigned char *a = d;
    const unsigned char *b = s;
    if ((uintptr_t)a - (uintptr_t)b >= n) {     /* below it, or past its end */
        forward(a, b, n);
        return d;
    }
    for (; n >= 32; n -= 32) {
        const word *from = (const word *)(b + n - 32);
        uint64_t v0 = from[0], v1 = from[1], v2 = from[2], v3 = from[3];
        word *to = (word *)(a + n - 32);
        to[0] = v0, to[1] = v1, to[2] = v2, to[3] = v3;
    }
    for (; n >= 8; n -= 8) *(word *)(a + n - 8) = *(const word *)(b + n - 8);
    while (n--) a[n] = b[n];
    return d;
}

int memcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = x, *b = y;
    for (; n >= 8 && *(const word *)a == *(const word *)b; n -= 8, a += 8, b += 8) {}
    for (; n; n--, a++, b++)
        if (*a != *b) return *a - *b;
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
