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
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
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

long arg_num(int argc, char **argv) {
    if (argc < 2 || !argv[1]) return 0;
    const char *s = argv[1];
    int neg = *s == '-';
    long v = 0;
    for (s += neg; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
    return neg ? -v : v;
}

long pack_args(const char *const *argv, char *buf, size_t cap) {
    size_t n = 0;
    for (; *argv; argv++) {
        size_t l = strlen(*argv) + 1;
        if (n + l > cap) return -1;
        memcpy(buf + n, *argv, l);
        n += l;
    }
    return (long)n;
}

long spawnv(const char *path, const char *const *argv) {
    char buf[C2O_ARGS_MAX];
    long n = pack_args(argv, buf, sizeof buf);
    if (n < 0) return C2O_E2BIG;
    return sys_spawn(path, strlen(path), buf, (size_t)n);
}

long execv(const char *path, const char *const *argv) {
    char buf[C2O_ARGS_MAX];
    long n = pack_args(argv, buf, sizeof buf);
    if (n < 0) return C2O_E2BIG;
    return sys_exec(path, strlen(path), buf, (size_t)n);
}

long run_num(const char *name, long num) {
    char path[64] = "/bin/", nb[24];
    size_t l = strlen(name);
    memcpy(path + 5, name, l + 1);
    int i = sizeof nb - 1;
    nb[i] = 0;
    unsigned long u = num < 0 ? -(unsigned long)num : (unsigned long)num;
    do { nb[--i] = (char)('0' + u % 10); u /= 10; } while (u);
    if (num < 0) nb[--i] = '-';
    const char *argv[] = { name, nb + i, 0 };
    long pid = spawnv(path, argv);
    if (pid <= 0) return pid;
    int st = -1;
    long r = sys_wait(pid, &st, 0);
    return r == pid ? st : r;
}
