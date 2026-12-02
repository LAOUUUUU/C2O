/* libSystem v0 host tests: stdlib.c (environment, ato and strto families, abs/div,
 * qsort, qsort_r, bsearch). The number parsers are compared with the
 * host's on hand-made edge cases and random strings: value, errno and
 * endptr must all agree. Our own code. */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "ls.h"

void c2o___ls_host_init(int argc, char **argv, char **envp);
char *c2o_getenv(const char *);
int c2o_setenv(const char *, const char *, int);
int c2o_unsetenv(const char *);
int c2o_putenv(char *);
int c2o_atoi(const char *);
long c2o_atol(const char *);
long long c2o_atoll(const char *);
long c2o_strtol(const char *, char **, int);
long long c2o_strtoll(const char *, char **, int);
long long c2o_strtoimax(const char *, char **, int);
unsigned long c2o_strtoul(const char *, char **, int);
unsigned long long c2o_strtoull(const char *, char **, int);
unsigned long long c2o_strtoumax(const char *, char **, int);
int c2o_abs(int);
long c2o_labs(long);
long long c2o_llabs(long long);
typedef struct { int quot, rem; } ldiv_i;
typedef struct { long quot, rem; } ldiv_l;
typedef struct { long long quot, rem; } ldiv_ll;
ldiv_i c2o_div(int, int);
ldiv_l c2o_ldiv(long, long);
ldiv_ll c2o_lldiv(long long, long long);
void c2o_qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void c2o_qsort_r(void *, size_t, size_t, void *, int (*)(void *, const void *, const void *));
void *c2o_bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

/* ---- strto* against the host ---- */
static long parse_mismatch;
#ifdef __APPLE__
#define APPLE_ERRNO 1
#else
#define APPLE_ERRNO 0
#endif

/* Run one function pair on s/base; report on mismatch. */
#define COMPARE(OURS, HOST, TYPE, FMT) do {                                           \
    char *e1 = (char *)1, *e2 = (char *)1;                                            \
    *c2o___error() = 0; errno = 0;                                                    \
    TYPE v1 = OURS(s, &e1, base), v2 = HOST(s, &e2, base);                            \
    int er1 = *c2o___error(), er2 = errno;                                            \
    check_count++;                                                                    \
    if (!APPLE_ERRNO && er1 == LS_EINVAL && er2 == 0 && e1 == s) er1 = 0;  /* macOS-only EINVAL for no digits */ \
    if (v1 != v2 || er1 != er2 || e1 != e2) {                                         \
        check_failures++;                                                             \
        if (parse_mismatch++ < 20)                                                    \
            fprintf(stderr, #OURS "(\"%s\", base %d): got " FMT " errno %d end %td, host " FMT " errno %d end %td\n", \
                    s, base, v1, er1, e1 - s, v2, er2, e2 - s);                       \
    }                                                                                 \
} while (0)

static void compare_all(const char *s, int base) {
    COMPARE(c2o_strtol, strtol, long, "%ld");
    COMPARE(c2o_strtoll, strtoll, long long, "%lld");
    COMPARE(c2o_strtoimax, strtoimax, intmax_t, "%jd");
    COMPARE(c2o_strtoul, strtoul, unsigned long, "%lu");
    COMPARE(c2o_strtoull, strtoull, unsigned long long, "%llu");
    COMPARE(c2o_strtoumax, strtoumax, uintmax_t, "%ju");
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* ---- sorting ---- */
static const unsigned char *s_base;
static size_t s_n, s_size, s_calls;
static int s_bad;

static int range_ok(const void *p) {
    const unsigned char *q = p;
    if (q < s_base || q >= s_base + s_n * s_size || (size_t)(q - s_base) % s_size) return 0;
    return 1;
}
static int cmp_key(const void *a, const void *b) {            /* first byte only: many ties */
    s_calls++;
    if (!range_ok(a) || !range_ok(b)) s_bad = 1;
    return (int)*(const unsigned char *)a - (int)*(const unsigned char *)b;
}
static int cmp_key_r(void *thunk, const void *a, const void *b) {
    if (thunk != &s_calls) s_bad = 1;
    return cmp_key(a, b);
}
static int cmp_total(const void *a, const void *b) { return memcmp(a, b, s_size); }   /* host reference */
static int cmp_total_ours(const void *a, const void *b) {
    s_calls++;
    if (!range_ok(a) || !range_ok(b)) s_bad = 1;
    return memcmp(a, b, s_size);
}

static void check_sort(int mode, size_t n, size_t size, int ties) {
    unsigned char *a = malloc(n * size + 1), *copy = malloc(n * size + 1);
    for (size_t i = 0; i < n * size; i++) a[i] = (unsigned char)(ties ? (i % size == 0 ? rnd() % ties : rnd()) : rnd());
    if (mode == 3 && n > 1) for (size_t i = 0; i < n * size; i++) a[i] = (unsigned char)((i / size) / 3);  /* sorted-ish input */
    if (mode == 4) for (size_t i = 0; i < n * size; i++) a[i] = (unsigned char)(255 - (i / size) % 251); /* descending runs */
    memcpy(copy, a, n * size);
    s_base = a; s_n = n; s_size = size; s_calls = 0; s_bad = 0;
    if (mode == 1) c2o_qsort_r(a, n, size, &s_calls, cmp_key_r);
    else if (mode == 2) c2o_qsort(a, n, size, cmp_key);
    else c2o_qsort(a, n, size, cmp_total_ours);
    CHECK(!s_bad);
    /* sorted by key, and a permutation of the input: compare with the host sorted by total order */
    int ok = 1;
    for (size_t i = 1; i < n; i++) if (a[(i - 1) * size] > a[i * size]) ok = 0;
    if (mode != 1 && mode != 2) {
        qsort(copy, n, size, cmp_total);
        ok &= n * size == 0 || memcmp(a, copy, n * size) == 0;
    } else {
        /* permutation: total-sort both and compare */
        size_t sz = size;
        s_size = sz; s_base = a;
        qsort(a, n, size, cmp_total);
        qsort(copy, n, size, cmp_total);
        ok &= n * size == 0 || memcmp(a, copy, n * size) == 0;
    }
    CHECK(ok);
    /* calls stay near n log n (the heapsort guard keeps worst cases bounded) */
    if (n > 1) { size_t lg = 1; for (size_t k = n; k > 1; k >>= 1) lg++; CHECK(s_calls <= 8 * n * lg + 64); }
    free(a);
    free(copy);
}

static int cmp_u(const void *a, const void *b) {
    unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
    return x < y ? -1 : x > y;
}

int main(void) {
    /* ---- strto* edge cases ---- */
    static const char *edge[] = {
        "", " ", "+", "-", "0", "-0", "+0", "00", "0x", "0X", "0xg", "0x1", "0X1f", "  \t\n\v\f\r 12abc", "12 34",
        "-12", "+12", "- 12", "0b101", "0777", "08", "0128", "9223372036854775807", "9223372036854775808",
        "-9223372036854775808", "-9223372036854775809", "18446744073709551615", "18446744073709551616",
        "-18446744073709551615", "-18446744073709551616", "-1", "0xffffffffffffffff", "0x10000000000000000",
        "-0x8000000000000000", "-0x8000000000000001", "zz", "ZZ", "z", "1e5", "1_000", "0x0x1", "--1", "+-1",
        "99999999999999999999999999999999", "000000000000000000000000000001", "\xff\xfe", "0x1p3", "  -  ",
        "1111111111111111111111111111111111111111111111111111111111111111", "0x", "0xx", "0 x1", 0 };
    for (int i = 0; edge[i]; i++)
        for (int base = -1; base <= 37; base++) compare_all(edge[i], base);
    CHECK(c2o_atoi("  -42xyz") == -42 && c2o_atol("123456789012") == 123456789012L && c2o_atoll("-9000000000000000000") == -9000000000000000000LL);
    CHECK(c2o_atoi("") == 0 && c2o_atoi("x") == 0 && c2o_atoi("+7") == 7);
    CHECK(c2o_atol("9223372036854775807") == LONG_MAX && c2o_atoll("99999999999999999999") == LLONG_MAX);
    CHECK(c2o_atoi("2147483648") == (int)2147483648LL);

    /* ---- strto* random ---- */
    static const char *ws = " \t\n\v\f\r";
    static const char *pre[] = { "", "", "", "0", "0x", "0X", "0b", "00", "0x0" };
    static const char *alpha = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (long it = 0; it < 500000; it++) {
        char buf[160];
        size_t n = 0;
        for (unsigned k = (unsigned)(rnd() % 4); k; k--) if (rnd() % 2) buf[n++] = ws[rnd() % 6];
        unsigned sg = (unsigned)(rnd() % 4);
        if (sg == 1) buf[n++] = '+';
        if (sg == 2) buf[n++] = '-';
        const char *p = pre[rnd() % 9];
        while (*p) buf[n++] = *p++;
        int base = rnd() % 8 == 0 ? 0 : (int)(rnd() % 35) + 2;
        if (rnd() % 100 == 0) base = (int)(rnd() % 3) - 1 + (rnd() % 2 ? 37 : 0);
        unsigned len = rnd() % 4 == 0 ? (unsigned)(rnd() % 90) : (unsigned)(rnd() % 22);
        int alpha_n = rnd() % 3 ? (base > 0 && base < 11 ? base : base > 10 && base <= 36 ? base : 10) : 62;
        for (unsigned k = 0; k < len; k++) {
            int c = (int)(rnd() % (unsigned)alpha_n);
            if (alpha_n < 36 && c >= 10) c = 10 + (c - 10) % 26;
            buf[n++] = alpha[alpha_n == 62 ? c : c];
            if (alpha_n != 62 && base > 10 && c >= 10 && rnd() % 2) buf[n - 1] = (char)(buf[n - 1] - 32);
        }
        if (rnd() % 3 == 0) { buf[n++] = " .-+xg\xe9"[rnd() % 7]; buf[n++] = '1'; }
        buf[n] = 0;
        compare_all(buf, base);
    }
    printf("strto*: %ld mismatches\n", parse_mismatch);

    /* ---- integer helpers ---- */
    CHECK(c2o_abs(-5) == 5 && c2o_abs(5) == 5 && c2o_abs(0) == 0 && c2o_abs(INT_MIN) == INT_MIN);
    CHECK(c2o_labs(-5L) == 5 && c2o_labs(LONG_MIN) == LONG_MIN && c2o_llabs(-5LL) == 5 && c2o_llabs(LLONG_MIN) == LLONG_MIN);
    CHECK(c2o_div(7, 2).quot == 3 && c2o_div(7, 2).rem == 1 && c2o_div(-7, 2).quot == -3 && c2o_div(-7, 2).rem == -1);
    CHECK(c2o_ldiv(-7, 2).quot == -3 && c2o_ldiv(-7, 2).rem == -1 && c2o_lldiv(-7, -2).quot == 3 && c2o_lldiv(-7, -2).rem == -1);
    CHECK(c2o_lldiv(1LL << 40, 3).quot == (1LL << 40) / 3 && c2o_lldiv(1LL << 40, 3).rem == (1LL << 40) % 3);

    /* ---- qsort, qsort_r, bsearch ---- */
    for (int mode = 0; mode < 5; mode++)
        for (int t = 0; t < 400; t++) {
            size_t n = t < 40 ? (size_t)t : rnd() % 2001;
            size_t size = rnd() % 40 + 1;
            check_sort(mode, n, size, (int[]){ 0, 3, 2, 1, 200 }[rnd() % 5]);
        }
    {   /* sizes the algorithms care about: 0, 1, 2, 13, big, all equal, huge elements */
        static const size_t ns[] = { 0, 1, 2, 3, 12, 13, 14, 100, 2000 };
        for (unsigned i = 0; i < sizeof ns / sizeof *ns; i++) for (int mode = 0; mode < 5; mode++) {
            check_sort(mode, ns[i], 1, 1);
            check_sort(mode, ns[i], 7, 1);
            check_sort(mode, ns[i], 40, 0);
        }
        c2o_qsort(0, 0, 4, cmp_int);
        int tiny[5] = { 3, 1, 2, 5, 4 };
        c2o_qsort(tiny, 5, 0, cmp_int);      /* size 0: nothing to do */
        CHECK(tiny[0] == 3 && tiny[4] == 4);
    }
    {   /* adversarial inputs: sorted, reverse, organ pipe, all equal at 100000 elements */
        enum { N = 100000 };
        unsigned *a = malloc(N * sizeof *a), *b = malloc(N * sizeof *b);
        for (int shape = 0; shape < 4; shape++) {
            for (unsigned i = 0; i < N; i++)
                a[i] = shape == 0 ? i : shape == 1 ? N - i : shape == 2 ? (i < N / 2 ? i : N - i) : 7;
            memcpy(b, a, N * sizeof *a);
            c2o_qsort(a, N, sizeof *a, cmp_u);
            qsort(b, N, sizeof *b, cmp_u);
            CHECK(memcmp(a, b, N * sizeof *a) == 0);
        }
        free(a);
        free(b);
    }
    {
        int arr[1000];
        for (int n = 0; n <= 1000; n += (n < 20 ? 1 : 37)) {
            for (int i = 0; i < n; i++) arr[i] = i * 2;           /* even numbers, sorted */
            for (int k = -1; k <= 2 * n + 1; k++) {
                int *f = c2o_bsearch(&k, arr, (size_t)n, sizeof arr[0], cmp_int);
                if (k >= 0 && k < 2 * n && k % 2 == 0) CHECK(f && *f == k && f == arr + k / 2);
                else CHECK(f == 0);
            }
        }
        int dup[9] = { 1, 2, 2, 2, 2, 2, 2, 2, 3 }, two = 2;
        int *f = c2o_bsearch(&two, dup, 9, sizeof dup[0], cmp_int);
        CHECK(f && *f == 2);
        CHECK(c2o_bsearch(&two, 0, 0, sizeof two, cmp_int) == 0);
    }

    /* ---- the environment ---- */
    {
        char a1[] = "A=1", b1[] = "B=two", c1[] = "EMPTY=", d1[] = "A2=x";
        char *envp[] = { a1, b1, c1, d1, 0 };
        char *argv[] = { "prog", 0 };
        c2o___ls_host_init(1, argv, envp);
        CHECK_STR(c2o_getenv("A"), "1");
        CHECK_STR(c2o_getenv("B"), "two");
        CHECK_STR(c2o_getenv("EMPTY"), "");
        CHECK_STR(c2o_getenv("A2"), "x");
        CHECK(c2o_getenv("C") == 0 && c2o_getenv("") == 0 && c2o_getenv(0) == 0 && c2o_getenv("A=") == 0 && c2o_getenv("AA") == 0);
        CHECK(c2o_getenv("A") == a1 + 2);
        CHECK(c2o_setenv("A", "9", 0) == 0 && strcmp(c2o_getenv("A"), "1") == 0);       /* no overwrite */
        CHECK(c2o_environ == envp);                                                       /* nothing changed yet */
        CHECK(c2o_setenv("A", "9", 1) == 0 && strcmp(c2o_getenv("A"), "9") == 0);
        CHECK(c2o_environ != envp && strcmp(a1, "A=1") == 0 && envp[0] == a1 && envp[4] == 0);   /* original left alone */
        CHECK(c2o_setenv("NEW", "val", 1) == 0 && strcmp(c2o_getenv("NEW"), "val") == 0);
        CHECK(c2o_setenv("NEW", "", 1) == 0 && strcmp(c2o_getenv("NEW"), "") == 0);
        CHECK(c2o_setenv("B", "v", 1) == 0 && strcmp(c2o_getenv("B"), "v") == 0 && strcmp(b1, "B=two") == 0);
        CHECK(c2o_setenv(0, "x", 1) == -1 && *c2o___error() == LS_EINVAL);
        CHECK(c2o_setenv("", "x", 1) == -1 && *c2o___error() == LS_EINVAL);
        CHECK(c2o_setenv("a=b", "x", 1) == -1 && *c2o___error() == LS_EINVAL);
        CHECK(c2o_setenv("X", 0, 1) == -1);
        CHECK(c2o_unsetenv("") == -1 && c2o_unsetenv("a=b") == -1 && c2o_unsetenv(0) == -1 && *c2o___error() == LS_EINVAL);
        CHECK(c2o_unsetenv("EMPTY") == 0 && c2o_getenv("EMPTY") == 0);
        CHECK(c2o_unsetenv("NOPE") == 0);
        CHECK_STR(c2o_getenv("A2"), "x");
        /* many variables force the array to grow */
        for (int i = 0; i < 200; i++) {
            char nm[16], v[16];
            snprintf(nm, sizeof nm, "VAR%d", i);
            snprintf(v, sizeof v, "v%d", i);
            CHECK(c2o_setenv(nm, v, 1) == 0);
        }
        for (int i = 0; i < 200; i++) {
            char nm[16], v[16];
            snprintf(nm, sizeof nm, "VAR%d", i);
            snprintf(v, sizeof v, "v%d", i);
            CHECK(c2o_getenv(nm) && strcmp(c2o_getenv(nm), v) == 0);
        }
        for (int i = 0; i < 200; i += 2) { char nm[16]; snprintf(nm, sizeof nm, "VAR%d", i); CHECK(c2o_unsetenv(nm) == 0); }
        size_t cnt = 0;
        while (c2o_environ[cnt]) cnt++;
        CHECK(cnt == 4 + 100);                                   /* A, B, NEW, A2 and the 100 odd VARs */
        /* putenv keeps the caller's string */
        char pe[] = "PUT=one";
        CHECK(c2o_putenv(pe) == 0 && c2o_getenv("PUT") == pe + 4);
        pe[4] = 'X';
        CHECK_STR(c2o_getenv("PUT"), "Xne");
        char pe2[] = "PUT=two";
        CHECK(c2o_putenv(pe2) == 0 && c2o_getenv("PUT") == pe2 + 4);
        CHECK(c2o_putenv("NOEQUALS") == -1 && *c2o___error() == LS_EINVAL);
        CHECK(c2o_putenv("=x") == -1 && c2o_putenv(0) == -1);
        CHECK(c2o_unsetenv("PUT") == 0 && c2o_getenv("PUT") == 0);
        CHECK(c2o_setenv("PUT", "again", 0) == 0 && strcmp(c2o_getenv("PUT"), "again") == 0 && strcmp(pe2, "PUT=two") == 0);
        /* an empty or missing environment */
        c2o___ls_host_init(0, 0, 0);
        CHECK(c2o_getenv("A") == 0);
        CHECK(c2o_setenv("Z", "1", 1) == 0 && strcmp(c2o_getenv("Z"), "1") == 0);
        CHECK(c2o_unsetenv("Z") == 0 && c2o_getenv("Z") == 0 && c2o_environ[0] == 0);
        c2o_environ = 0;
        CHECK(c2o_getenv("Z") == 0);
        CHECK(c2o_setenv("Y", "1", 1) == 0 && strcmp(c2o_getenv("Y"), "1") == 0);
    }
    CHECK_DONE("test_ls_stdlib");
}
