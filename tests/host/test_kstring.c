/* The kernel's memcpy, memmove, memset and memcmp (kernel/lib/string.c, built
 * here under other names) against byte loops: every length to 200 at every
 * alignment, overlaps both ways, and ends right at a page that may not be
 * touched. Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "check.h"

void *k_memset(void *d, int c, size_t n);
void *k_memcpy(void *d, const void *s, size_t n);
void *k_memmove(void *d, const void *s, size_t n);
int k_memcmp(const void *x, const void *y, size_t n);

enum { ROOM = 512, MOST = 200 };
static unsigned char a[ROOM], b[ROOM], want[ROOM];

static void fill(unsigned char *p, unsigned seed) {
    for (int i = 0; i < ROOM; i++) p[i] = (unsigned char)((seed = seed * 1103515245u + 12345u) >> 16);
}
static int same(const unsigned char *x, const unsigned char *y) {
    for (int i = 0; i < ROOM; i++) if (x[i] != y[i]) return 0;
    return 1;
}

static void test_copy_and_set(void) {
    unsigned long bad = 0;
    for (int n = 0; n <= MOST; n++)
        for (int d = 0; d < 16; d++) {
            for (int s = 0; s < 16; s++) {
                fill(a, 1), fill(b, 2), fill(want, 1);
                for (int i = 0; i < n; i++) want[64 + d + i] = b[64 + s + i];
                bad += k_memcpy(a + 64 + d, b + 64 + s, (size_t)n) != a + 64 + d || !same(a, want);
            }
            fill(a, 3), fill(want, 3);
            for (int i = 0; i < n; i++) want[64 + d + i] = 0xa5;
            bad += k_memset(a + 64 + d, 0x7a5, (size_t)n) != a + 64 + d || !same(a, want);  /* only the low byte counts */
        }
    CHECK(!bad);
}

static void test_overlap(void) {
    unsigned long bad = 0;
    for (int n = 0; n <= MOST; n += n < 72 ? 1 : 7)
        for (int s = 0; s < 8; s++)
            for (int off = -80; off <= 80; off++) {
                fill(a, 4), fill(b, 4), fill(want, 4);
                for (int i = 0; i < n; i++) want[128 + s + off + i] = b[128 + s + i];
                bad += k_memmove(a + 128 + s + off, a + 128 + s, (size_t)n) != a + 128 + s + off || !same(a, want);
            }
    CHECK(!bad);
}

static int sign(int v) { return (v > 0) - (v < 0); }
static void test_compare(void) {
    unsigned long bad = 0;
    for (int n = 0; n <= 80; n++)
        for (int x = 0; x < 9; x++)
            for (int y = 0; y < 9; y++) {
                fill(a, 5);
                for (int i = 0; i < n; i++) b[y + i] = a[x + i];
                b[y + n] = (unsigned char)(a[x + n] + 1);           /* what follows doesn't count */
                bad += k_memcmp(a + x, b + y, (size_t)n) != 0;
                for (int at = 0; at < n; at++) {                    /* the first difference decides, unsigned */
                    unsigned char was = b[y + at], last = b[y + n - 1];
                    b[y + at] ^= 0x80;
                    if (at < n - 1) b[y + n - 1] ^= 0xff;
                    bad += sign(k_memcmp(a + x, b + y, (size_t)n)) != sign(a[x + at] - b[y + at]);
                    b[y + n - 1] = last, b[y + at] = was;
                }
            }
    CHECK(!bad);
}

/* Not a byte before or after may be read or written. */
static void test_edges(void) {
    size_t page = (size_t)getpagesize();
    unsigned char *m[2];
    for (int i = 0; i < 2; i++) {
        m[i] = mmap(0, 3 * page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        CHECK(m[i] != MAP_FAILED && !mprotect(m[i] + page, page, PROT_READ | PROT_WRITE));
        m[i] += page;
    }
    for (size_t n = 0; n <= MOST; n++) {
        k_memcpy(m[0] + page - n, m[1] + page - n, n), k_memcpy(m[0], m[1], n);
        k_memcpy(m[0] + page - n, m[1], n), k_memcpy(m[0], m[1] + page - n, n);
        k_memmove(m[0] + page - n, m[1] + page - n, n), k_memmove(m[1], m[0], n);
        k_memset(m[0] + page - n, 1, n), k_memset(m[0], 1, n);
        k_memset(m[1] + page - n, 1, n), k_memset(m[1], 1, n);
        CHECK(!k_memcmp(m[0] + page - n, m[1] + page - n, n) && !k_memcmp(m[0], m[1], n));
    }
}

int main(void) {
    test_copy_and_set();
    test_overlap();
    test_compare();
    test_edges();
    CHECK_DONE("test_kstring");
}
