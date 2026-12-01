/* Helpers for native C2O programs. Our own code. */
#include "c2o.h"

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
void *memset(void *d, int c, size_t n) {
    volatile unsigned char *p = d;   /* volatile: not turned back into a memset call */
    while (n--) *p++ = (unsigned char)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) {
    volatile unsigned char *p = d;
    const unsigned char *q = s;
    while (n--) *p++ = *q++;
    return d;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}

/* Output is collected into whole lines, one write each, so lines from
 * processes running at the same time don't mix. */
static char line[256];
static size_t used;

void print_flush(void) {
    if (used) sys_write(1, line, used);
    used = 0;
}

static void put(char c) {
    line[used++] = c;
    if (c == '\n' || used == sizeof line) print_flush();
}

void print(const char *s) { while (*s) put(*s++); }

void print_num(long v) {
    char buf[24];
    int i = sizeof buf;
    unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
    do { buf[--i] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) buf[--i] = '-';
    while (i < (int)sizeof buf) put(buf[i++]);
}

void fail(const char *name, const char *what, long got) {
    print("c2o: user: ");
    print(name);
    print(": FAIL ");
    print(what);
    print(" (");
    print_num(got);
    print(")\n");
    print_flush();
    sys_exit(1);
}
