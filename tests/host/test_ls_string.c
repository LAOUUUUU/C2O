/* libSystem v0 host tests: string.c, against the host's own C library
 * (hand-made edge cases first, then randomized cases; every buffer is
 * allocated at its exact size so ASan catches any read or write past it).
 * Our own code. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "ls.h"

#if defined(__APPLE__)
#define HAVE_STRL 1
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38))
#define HAVE_STRL 1
#endif

/* Functions not declared in ls.h. */
size_t c2o_strlcpy(char *, const char *, size_t);
size_t c2o_strlcat(char *, const char *, size_t);
char *c2o_stpcpy(char *, const char *);
char *c2o_stpncpy(char *, const char *, size_t);
char *c2o_strndup(const char *, size_t);
size_t c2o_strspn(const char *, const char *);
size_t c2o_strcspn(const char *, const char *);
char *c2o_strpbrk(const char *, const char *);
char *c2o_strtok(char *, const char *);
char *c2o_strtok_r(char *, const char *, char **);
char *c2o_strsep(char **, const char *);
int c2o_strcasecmp(const char *, const char *);
int c2o_strncasecmp(const char *, const char *, size_t);
char *c2o_strcasestr(const char *, const char *);
void *c2o_memccpy(void *, const void *, int, size_t);
void *c2o_memmem(const void *, size_t, const void *, size_t);
void c2o_bzero(void *, size_t);
int c2o_bcmp(const void *, const void *, size_t);
int c2o_strerror_r(int, char *, size_t);
void *c2o___memcpy_chk(void *, const void *, size_t, size_t);
void *c2o___memmove_chk(void *, const void *, size_t, size_t);
void *c2o___memset_chk(void *, int, size_t, size_t);
void *c2o___memccpy_chk(void *, const void *, int, size_t, size_t);
char *c2o___strcpy_chk(char *, const char *, size_t);
char *c2o___stpcpy_chk(char *, const char *, size_t);
char *c2o___strncpy_chk(char *, const char *, size_t, size_t);
char *c2o___stpncpy_chk(char *, const char *, size_t, size_t);
char *c2o___strcat_chk(char *, const char *, size_t);
char *c2o___strncat_chk(char *, const char *, size_t, size_t);
size_t c2o___strlcpy_chk(char *, const char *, size_t, size_t);
size_t c2o___strlcat_chk(char *, const char *, size_t, size_t);

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static unsigned rnd(unsigned n) {
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (unsigned)((rng >> 11) % n);
}
static int sg(long d) { return (d > 0) - (d < 0); }

/* A malloc'd copy of src[0..n) at exactly n bytes (n may be 0). */
static unsigned char *exact(const void *src, size_t n) {
    unsigned char *p = malloc(n ? n : 1);
    if (n) memcpy(p, src, n);
    return p;
}

/* Random bytes from a small alphabet, so equal runs are common. */
static void fill(unsigned char *p, size_t n, int nonzero) {
    for (size_t i = 0; i < n; i++) {
        unsigned r = rnd(8);
        p[i] = r < 4 ? (unsigned char)('a' + rnd(3)) : r < 6 ? (unsigned char)(0x80 + rnd(3)) : r == 6 ? 'A' + (unsigned char)rnd(3) : (unsigned char)(nonzero ? ' ' : 0);
    }
}

/* A malloc'd NUL-terminated random string of random length < max. */
static char *rstr(size_t max) {
    size_t n = rnd((unsigned)max);
    char *s = malloc(n + 1);
    fill((unsigned char *)s, n, 1);
    s[n] = 0;
    return s;
}

static void test_mem(void) {
    for (int it = 0; it < 60000; it++) {
        size_t n = rnd(5) == 0 ? rnd(300) : rnd(40);
        size_t so = rnd(16), dof = rnd(16);
        unsigned char *src = malloc(n + so + 1), *a = malloc(n + dof), *b = malloc(n + dof);
        fill(src, n + so + 1, 0);
        fill(a, n + dof, 0); memcpy(b, a, n + dof);
        CHECK(c2o_memcpy(a + dof, src + so, n) == a + dof);
        memcpy(b + dof, src + so, n);
        CHECK(memcmp(a, b, n + dof) == 0);
        /* memset */
        int c = (int)rnd(512) - 128;
        c2o_memset(a + dof, c, n); memset(b + dof, c, n);
        CHECK(memcmp(a, b, n + dof) == 0);
        c2o_bzero(a, n + dof); bzero(b, n + dof);
        CHECK(memcmp(a, b, n + dof) == 0);
        /* memmove with overlap both ways */
        size_t tot = 2 * n + 20;
        unsigned char *x = malloc(tot), *y = malloc(tot);
        fill(x, tot, 0); memcpy(y, x, tot);
        size_t d = rnd(20), s = rnd(20);
        CHECK(c2o_memmove(x + d, x + s, n) == x + d);
        memmove(y + d, y + s, n);
        CHECK(memcmp(x, y, tot) == 0);
        /* compare / chr */
        unsigned char *p = exact(src + so, n), *q = exact(src + so, n);
        if (n && rnd(2)) q[rnd((unsigned)n)] = (unsigned char)rnd(256);
        CHECK(sg(c2o_memcmp(p, q, n)) == sg(memcmp(p, q, n)));
        CHECK((c2o_bcmp(p, q, n) != 0) == (memcmp(p, q, n) != 0));
        int ch = rnd(2) ? 'a' + (int)rnd(4) : (int)rnd(300);
        CHECK(c2o_memchr(p, ch, n) == memchr(p, ch, n));
        /* memccpy */
        unsigned char *m1 = malloc(n + 1), *m2 = malloc(n + 1);
        memset(m1, 0x55, n + 1); memset(m2, 0x55, n + 1);
        unsigned char *r1 = c2o_memccpy(m1, p, ch, n), *r2 = memccpy(m2, p, ch, n);
        CHECK((r1 == 0) == (r2 == 0) && (!r1 || r1 - m1 == r2 - m2) && memcmp(m1, m2, n + 1) == 0);
        /* memmem */
        size_t nl = rnd(4);
        unsigned char *nd = malloc(nl + 1);
        fill(nd, nl + 1, 0);
        void *g = c2o_memmem(p, n, nd, nl), *w = memmem(p, n, nd, nl);
#ifndef __APPLE__
        if (nl == 0) w = 0;      /* macOS finds nothing for an empty needle; glibc returns the haystack */
#endif
        CHECK(g == w);
        free(src); free(a); free(b); free(x); free(y); free(p); free(q); free(m1); free(m2); free(nd);
    }
    CHECK(c2o_memcmp("a", "b", 0) == 0);
}

static void test_str(void) {
    for (int it = 0; it < 60000; it++) {
        char *a = rstr(30), *b = rstr(30);
        if (rnd(3) == 0) { free(b); b = strdup(a); if (*b && rnd(2)) b[rnd((unsigned)strlen(b))] ^= 0x20; }
        size_t n = rnd(35);
        CHECK(c2o_strlen(a) == strlen(a));
        CHECK(c2o_strnlen(a, n) == (n < strlen(a) ? n : strlen(a)));
        CHECK(sg(c2o_strcmp(a, b)) == sg(strcmp(a, b)));
        CHECK(sg(c2o_strncmp(a, b, n)) == sg(strncmp(a, b, n)));
        CHECK(sg(c2o_strcasecmp(a, b)) == sg(strcasecmp(a, b)));
        CHECK(sg(c2o_strncasecmp(a, b, n)) == sg(strncasecmp(a, b, n)));
#ifdef __APPLE__
        CHECK(c2o_strcasecmp(a, b) == strcasecmp(a, b));
        CHECK(c2o_strncasecmp(a, b, n) == strncasecmp(a, b, n));
#endif
        int ch = rnd(3) == 0 ? 0 : rnd(2) ? 'a' + (int)rnd(4) : (int)rnd(300) - 20;
        CHECK(c2o_strchr(a, ch) == strchr(a, ch));
        CHECK(c2o_strrchr(a, ch) == strrchr(a, ch));
        char *sub = rstr(4);
        CHECK(c2o_strstr(a, sub) == strstr(a, sub));
        CHECK(c2o_strcasestr(a, sub) == strcasestr(a, sub));
        char *set = rstr(5);
        CHECK(c2o_strspn(a, set) == strspn(a, set));
        CHECK(c2o_strcspn(a, set) == strcspn(a, set));
        CHECK(c2o_strpbrk(a, set) == strpbrk(a, set));
        /* copy and concatenate into exact-size buffers */
        size_t la = strlen(a), lb = strlen(b);
        char *d1 = malloc(la + 1), *d2 = malloc(la + 1);
        c2o_strcpy(d1, a); strcpy(d2, a);
        CHECK(strcmp(d1, d2) == 0);
        CHECK(c2o_stpcpy(d1, a) == d1 + la);
        free(d1); free(d2);
        size_t cap = rnd(35);
        char *e1 = malloc(cap + 1), *e2 = malloc(cap + 1);
        memset(e1, 0x7e, cap + 1); memset(e2, 0x7e, cap + 1);
        c2o_strncpy(e1, a, cap); strncpy(e2, a, cap);
        CHECK(memcmp(e1, e2, cap + 1) == 0);
        memset(e1, 0x7e, cap + 1); memset(e2, 0x7e, cap + 1);
        char *p1 = c2o_stpncpy(e1, a, cap), *p2 = stpncpy(e2, a, cap);
        CHECK(p1 - e1 == p2 - e2 && memcmp(e1, e2, cap + 1) == 0);
        free(e1); free(e2);
        size_t tot = la + lb + 1;
        char *f1 = malloc(tot), *f2 = malloc(tot);
        strcpy(f1, a); strcpy(f2, a);
        c2o_strcat(f1, b); strcat(f2, b);
        CHECK(strcmp(f1, f2) == 0);
        size_t k = rnd(35);
        size_t tot2 = la + (k < lb ? k : lb) + 1;
        char *g1 = malloc(tot2), *g2 = malloc(tot2);
        strcpy(g1, a); strcpy(g2, a);
        c2o_strncat(g1, b, k); strncat(g2, b, k);
        CHECK(strcmp(g1, g2) == 0);
        free(f1); free(f2); free(g1); free(g2);
        char *dup = c2o_strdup(a), *dn = c2o_strndup(a, n);
        CHECK(strcmp(dup, a) == 0 && strlen(dn) == (n < la ? n : la) && strncmp(dn, a, n) == 0);
        c2o_free(dup); c2o_free(dn);
#ifdef HAVE_STRL
        size_t sz = rnd(35), pre = rnd(8);
        char *h1 = malloc(sz + 1), *h2 = malloc(sz + 1);
        memset(h1, 0x7e, sz + 1); memset(h2, 0x7e, sz + 1);
        CHECK(c2o_strlcpy(h1, a, sz) == strlcpy(h2, a, sz) && memcmp(h1, h2, sz + 1) == 0);
        /* strlcat: the destination starts as a short string (or has no NUL at all) */
        memset(h1, 0x7e, sz + 1); memset(h2, 0x7e, sz + 1);
        if (pre < sz && rnd(4)) { memset(h1, 'q', pre); h1[pre] = 0; memcpy(h2, h1, sz + 1); }
        size_t lim = sz;
        CHECK(c2o_strlcat(h1, a, lim) == strlcat(h2, a, lim) && memcmp(h1, h2, sz + 1) == 0);
        free(h1); free(h2);
#endif
        free(a); free(b); free(sub); free(set);
    }
}

static void test_tokens(void) {
    static const char *delims[] = { " ", ",;", "a", "\x80 ", "" };
    for (int it = 0; it < 30000; it++) {
        char *s = rstr(40);
        const char *dl = delims[rnd(5)];
        char *c1 = strdup(s), *c2 = strdup(s), *c3 = strdup(s), *c4 = strdup(s);
        /* strtok and strtok_r, whole sequence */
        char *sv1 = 0, *sv2 = 0;
        char *t1 = c2o_strtok(c1, dl), *t2 = strtok(c2, dl), *t3 = c2o_strtok_r(c3, dl, &sv1), *t4 = strtok_r(c4, dl, &sv2);
        for (int step = 0; step < 50; step++) {
            CHECK((t1 == 0) == (t2 == 0) && (t3 == 0) == (t4 == 0) && (t1 == 0) == (t3 == 0));
            if (!t1) break;
            CHECK(strcmp(t1, t2) == 0 && strcmp(t3, t4) == 0 && strcmp(t1, t3) == 0);
            t1 = c2o_strtok(0, dl); t2 = strtok(0, dl);
            t3 = c2o_strtok_r(0, dl, &sv1); t4 = strtok_r(0, dl, &sv2);
        }
        /* strsep, keeping empty fields */
        char *e1 = strdup(s), *e2 = strdup(s), *q1 = e1, *q2 = e2;
        for (int step = 0; step < 50; step++) {
            char *u1 = c2o_strsep(&q1, dl), *u2 = strsep(&q2, dl);
            CHECK((u1 == 0) == (u2 == 0) && (q1 == 0) == (q2 == 0));
            if (!u1) break;
            CHECK(strcmp(u1, u2) == 0);
        }
        free(c1); free(c2); free(c3); free(c4); free(e1); free(e2); free(s);
    }
    char *np = 0;
    CHECK(c2o_strsep(&np, ",") == 0);
}

static void test_errors(void) {
    char a[64], b[64];
    for (int e = -3; e <= 300; e++) {
#ifdef __APPLE__
        *c2o___error() = 0; errno = 0;
        CHECK_STR(c2o_strerror(e), strerror(e));
        CHECK((*c2o___error() != 0) == (errno != 0));
        for (size_t n = 0; n < 50; n += 7) {
            memset(a, 'x', 64); memset(b, 'x', 64);
            int r1 = c2o_strerror_r(e, a, n), r2 = strerror_r(e, b, n);
            CHECK(r1 == r2 && memcmp(a, b, 64) == 0);
        }
#endif
    }
    CHECK_STR(c2o_strerror(0), "Undefined error: 0");
    CHECK_STR(c2o_strerror(2), "No such file or directory");
    CHECK_STR(c2o_strerror(22), "Invalid argument");
    CHECK_STR(c2o_strerror(106), "Interface output queue is full");
    *c2o___error() = 0;
    CHECK_STR(c2o_strerror(1000), "Unknown error: 1000");
    CHECK(*c2o___error() == LS_EINVAL);
    CHECK_STR(c2o_strerror(-5), "Unknown error: -5");
    CHECK(c2o_strerror_r(2, a, sizeof a) == 0 && strcmp(a, "No such file or directory") == 0);
    CHECK(c2o_strerror_r(2, a, 5) == LS_ERANGE && strcmp(a, "No s") == 0);
    CHECK(c2o_strerror_r(2, a, 0) == LS_ERANGE);
    CHECK(c2o_strerror_r(999, a, sizeof a) == LS_EINVAL && strcmp(a, "Unknown error: 999") == 0);
    CHECK(c2o_strerror_r(999, a, 8) == LS_EINVAL && strcmp(a, "Unknown") == 0);
}

/* Run fn in a child: its exit status and what it wrote to fd 2. */
static int child(void (*fn)(void), char *err, size_t cap) {
    int fds[2], st = 0;
    if (pipe(fds)) return -1;
    pid_t pid = fork();
    if (pid == 0) { dup2(fds[1], 2); close(fds[0]); fn(); _exit(0); }
    close(fds[1]);
    size_t got = 0;
    ssize_t n;
    while (got < cap - 1 && (n = read(fds[0], err + got, cap - 1 - got)) > 0) got += (size_t)n;
    err[got] = 0;
    close(fds[0]);
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1000 + WTERMSIG(st);
}

static char cbuf[64];
static void ok_cpy(void) { c2o___memcpy_chk(cbuf, "0123456789", 10, 64); c2o___strcpy_chk(cbuf, "abc", 4);
    c2o___strlcpy_chk(cbuf, "abcdefghij", 4, 4); c2o___strncat_chk(cbuf, "xyz", 2, 64); c2o___strlcat_chk(cbuf, "q", 8, 8); }
static void bad_memcpy(void) { c2o___memcpy_chk(cbuf, "0123456789", 10, 9); }
static void bad_memmove(void) { c2o___memmove_chk(cbuf, "01", 2, 1); }
static void bad_memset(void) { c2o___memset_chk(cbuf, 0, 5, 4); }
static void bad_memccpy(void) { c2o___memccpy_chk(cbuf, "abc", 'z', 3, 2); }
static void bad_strcpy(void) { c2o___strcpy_chk(cbuf, "abcd", 4); }
static void bad_stpcpy(void) { c2o___stpcpy_chk(cbuf, "abcd", 4); }
static void bad_strncpy(void) { c2o___strncpy_chk(cbuf, "a", 5, 4); }
static void bad_stpncpy(void) { c2o___stpncpy_chk(cbuf, "a", 5, 4); }
static void bad_strcat(void) { strcpy(cbuf, "ab"); c2o___strcat_chk(cbuf, "cd", 4); }
static void bad_strncat(void) { strcpy(cbuf, "ab"); c2o___strncat_chk(cbuf, "cdef", 2, 4); }
static void bad_strlcpy(void) { c2o___strlcpy_chk(cbuf, "abcdef", 5, 4); }
static void bad_strlcat(void) { strcpy(cbuf, "ab"); c2o___strlcat_chk(cbuf, "cdef", 8, 4); }
/* a size bigger than the buffer stops even when the source is short (macOS) */
static void bad_strlcpy_n(void) { c2o___strlcpy_chk(cbuf, "a", 100, 4); }
static void bad_strlcat_n(void) { cbuf[0] = 0; c2o___strlcat_chk(cbuf, "a", 100, 4); }

static void test_fortify(void) {
    char err[200];
    void (*bad[])(void) = { bad_memcpy, bad_memmove, bad_memset, bad_memccpy, bad_strcpy, bad_stpcpy, bad_strncpy,
                            bad_stpncpy, bad_strcat, bad_strncat, bad_strlcpy, bad_strlcat, bad_strlcpy_n, bad_strlcat_n };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        int st = child(bad[i], err, sizeof err);
        CHECK(st == 134);
        CHECK(strstr(err, "libSystem: buffer overflow detected") != 0);
    }
    CHECK(child(ok_cpy, err, sizeof err) == 0 && err[0] == 0);
    /* exactly fitting writes are fine; results match the plain functions */
    char x[10], y[10];
    CHECK(c2o___strcpy_chk(x, "123456789", 10) == x && strcmp(x, "123456789") == 0);
    CHECK(c2o___memset_chk(y, 'k', 10, 10) == y && y[9] == 'k');
    CHECK(c2o___strlcpy_chk(x, "abcdefghijkl", 10, 10) == 12 && strcmp(x, "abcdefghi") == 0);
    CHECK(c2o___strlcat_chk(x, "zz", 10, 10) == 11 && strcmp(x, "abcdefghi") == 0);
    CHECK(c2o___stpcpy_chk(y, "ab", 10) == y + 2);
    CHECK(c2o___stpncpy_chk(y, "ab", 10, 10) == y + 2 && y[9] == 0);
    CHECK(c2o___memccpy_chk(y, "abc", 'b', 3, 10) == y + 2);
    CHECK(c2o___memmove_chk(y, y + 1, 5, 10) == y);
    strcpy(y, "ab");
    CHECK(c2o___strcat_chk(y, "cdefgh", 10) == y && strcmp(y, "abcdefgh") == 0);
    CHECK(c2o___strncpy_chk(x, "hi", 10, 10) == x && x[9] == 0);
    CHECK(c2o___strncat_chk(y, "xyz", 1, 10) == y && strcmp(y, "abcdefghx") == 0);
}

static void test_edges(void) {
    char buf[16];
    CHECK(c2o_strchr("abc", 0) != 0 && *c2o_strchr("abc", 0) == 0);
    CHECK(c2o_strrchr("abcabc", 'b') == strrchr("abcabc", 'b'));
    CHECK(c2o_strchr("a\xe9", 0xe9 + 256) != 0);   /* converted to char */
    CHECK_STR(c2o_strstr("hello", ""), "hello");
    CHECK(c2o_strstr("hello", "xyz") == 0);
    CHECK(c2o_memmem("abc", 3, "", 0) == 0);
    CHECK(c2o_memmem("abc", 2, "abc", 3) == 0);
    strcpy(buf, "abc");
    CHECK(c2o_strlcpy(buf, "hello", 0) == 5 && strcmp(buf, "abc") == 0);
    CHECK(c2o_strlcpy(buf, "hello", 1) == 5 && buf[0] == 0);
    CHECK(c2o_strlcpy(buf, "hello", 4) == 5 && strcmp(buf, "hel") == 0);
    strcpy(buf, "ab");
    CHECK(c2o_strlcat(buf, "cdef", 5) == 6 && strcmp(buf, "abcd") == 0);
    memset(buf, 'x', 4);
    CHECK(c2o_strlcat(buf, "cd", 4) == 6 && buf[0] == 'x');   /* no NUL in 4 bytes: untouched */
    CHECK(c2o_strlcat(buf, "cd", 0) == 2);
    CHECK_STR(c2o_strcasestr("Hello World", "WORLD"), "World");
    CHECK(c2o_strcasecmp("\xc9", "\xe9") == -32);     /* C locale: bytes >= 0x80 not folded */
    CHECK(c2o_strcasecmp("ABC", "abc") == 0 && c2o_strncasecmp("abcX", "ABCY", 3) == 0);
    CHECK(c2o_strcmp("\xff", "a") > 0 && c2o_memcmp("\xff", "a", 1) > 0);
    unsigned char big[100];
    memset(big, 1, 100);
    c2o_memset(big + 3, 0x1ff, 90);    /* only the low byte counts */
    CHECK(big[2] == 1 && big[3] == 0xff && big[92] == 0xff && big[93] == 1);
}

int main(void) {
    test_edges();
    test_mem();
    test_str();
    test_tokens();
    test_errors();
    test_fortify();
    CHECK_DONE("test_ls_string");
}
