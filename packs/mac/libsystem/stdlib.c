/* libSystem v0 (Mac track M2): the stdlib.h part that is not memory.
 * The environment (getenv, setenv, unsetenv, putenv), number parsing
 * (ato*, strto*), integer helpers (abs, div and friends) and the searching
 * and sorting functions (qsort, qsort_r, bsearch).
 *
 * Knowledge: the C standard and POSIX for the contracts, the public SDK
 * header stdlib.h for prototypes (qsort_r takes the thunk first, as on
 * Apple systems), and behaviour seen by running small programs on macOS
 * (no digits at all or a bad base sets EINVAL, putenv without '=' fails with EINVAL, setenv with an empty name or a
 * '=' in it fails with EINVAL, a bad strtol base gives EINVAL and endptr =
 * nptr). Our own code.
 *
 * rand and strtod are not here on purpose. */
#include <limits.h>
#include "ls.h"

/* ---- the environment ----
 * The first change copies the array of pointers into memory we own
 * (the strings are never written). Strings we make are never freed:
 * POSIX allows that, and callers may still hold the old pointers. */
static char **own_env;                    /* the array we manage, once copied */
static size_t own_n, own_cap;             /* entries used (without the NULL) / room */

static int name_ok(const char *name) {
    if (!name || !*name) return 0;
    for (const char *p = name; *p; p++)
        if (*p == '=') return 0;
    return 1;
}

/* Does entry e start with name followed by '='? (len = length of name) */
static int entry_is(const char *e, const char *name, size_t len) {
    for (size_t i = 0; i < len; i++)
        if (e[i] != name[i]) return 0;
    return e[len] == '=';
}

static size_t cstrlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static char **env_array(void) { return LS(environ); }

LS_API char *LS(getenv)(const char *name) {
    char **e = env_array();
    if (!e || !name || !*name) return 0;
    size_t len = cstrlen(name);
    for (; *e; e++)
        if (entry_is(*e, name, len)) return *e + len + 1;
    return 0;
}

/* Make LS(environ) an array we own, with room for one more entry. */
static int env_own(void) {
    if (own_env && LS(environ) == own_env && own_n + 1 < own_cap) return 1;
    size_t n = 0;
    char **old = env_array();
    if (old) while (old[n]) n++;
    size_t cap = n + 16;
    char **a = LS(malloc)(cap * sizeof *a);
    if (!a) return 0;
    for (size_t i = 0; i < n; i++) a[i] = old[i];
    a[n] = 0;
    /* Arrays we replaced are not freed: a caller may still hold environ. */
    own_env = a;
    own_n = n;
    own_cap = cap;
    LS(environ) = a;
    return 1;
}

/* Index of name in the environment, or -1. */
static long env_find(const char *name, size_t len) {
    char **e = env_array();
    if (!e) return -1;
    for (long i = 0; e[i]; i++)
        if (entry_is(e[i], name, len)) return i;
    return -1;
}

LS_API int LS(setenv)(const char *name, const char *value, int overwrite) {
    if (!name_ok(name) || !value) { LS_ERRNO = LS_EINVAL; return -1; }
    size_t nl = cstrlen(name), vl = cstrlen(value);
    long at = env_find(name, nl);
    if (at >= 0 && !overwrite) return 0;
    if (!env_own()) { LS_ERRNO = LS_ENOMEM; return -1; }
    char *s = LS(malloc)(nl + vl + 2);
    if (!s) { LS_ERRNO = LS_ENOMEM; return -1; }
    for (size_t i = 0; i < nl; i++) s[i] = name[i];
    s[nl] = '=';
    for (size_t i = 0; i <= vl; i++) s[nl + 1 + i] = value[i];
    if (at < 0) {
        at = (long)own_n++;
        own_env[own_n] = 0;
    }
    own_env[at] = s;
    return 0;
}

LS_API int LS(unsetenv)(const char *name) {
    if (!name_ok(name)) { LS_ERRNO = LS_EINVAL; return -1; }
    size_t nl = cstrlen(name);
    if (env_find(name, nl) < 0) return 0;
    if (!env_own()) { LS_ERRNO = LS_ENOMEM; return -1; }
    size_t out = 0;
    for (size_t i = 0; i < own_n; i++)
        if (!entry_is(own_env[i], name, nl)) own_env[out++] = own_env[i];
    own_n = out;
    own_env[out] = 0;
    return 0;
}

/* putenv keeps the caller's string itself: later changes to it show. */
LS_API int LS(putenv)(char *string) {
    if (!string) { LS_ERRNO = LS_EINVAL; return -1; }
    size_t nl = 0;
    while (string[nl] && string[nl] != '=') nl++;
    if (!string[nl] || nl == 0) { LS_ERRNO = LS_EINVAL; return -1; }
    long at = env_find(string, nl);
    if (!env_own()) { LS_ERRNO = LS_ENOMEM; return -1; }
    if (at < 0) {
        at = (long)own_n++;
        own_env[own_n] = 0;
    }
    own_env[at] = string;
    return 0;
}

/* ---- number parsing ---- */
static int is_space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

static int digit_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

/* The one parser. Returns the magnitude; *neg = a '-' sign was read;
 * *status: 0 ok, 1 magnitude does not fit 64 bits, 2 bad base, 3 no digits
 * (macOS sets EINVAL then, which C does not ask for; programs may see it). */
static unsigned long long parse_int(const char *s, char **end, int base, int *neg, int *status) {
    const char *p = s;
    *neg = 0;
    *status = 0;
    if (base < 0 || base == 1 || base > 36) {
        *status = 2;
        if (end) *end = (char *)s;
        return 0;
    }
    while (is_space((unsigned char)*p)) p++;
    if (*p == '-' || *p == '+') *neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit_value((unsigned char)p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = p[0] == '0' ? 8 : 10;
    }
    unsigned long long v = 0, limit = ~0ull / (unsigned)base;
    int any = 0;
    for (;; p++) {
        int d = digit_value((unsigned char)*p);
        if (d >= base) break;
        any = 1;
        if (v > limit || (v == limit && (unsigned)d > ~0ull % (unsigned)base)) *status = 1;
        else v = v * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char *)(any ? p : s);
    if (!any) { *neg = 0; *status = 3; return 0; }
    return v;
}

static long long conv_signed(const char *s, char **end, int base) {
    int neg, st;
    unsigned long long v = parse_int(s, end, base, &neg, &st);
    if (st == 2 || st == 3) { LS_ERRNO = LS_EINVAL; return 0; }
    if (st == 0 && (neg ? v <= (unsigned long long)LLONG_MAX + 1 : v <= (unsigned long long)LLONG_MAX))
        return neg ? (long long)(0ull - v) : (long long)v;
    LS_ERRNO = LS_ERANGE;
    return neg ? LLONG_MIN : LLONG_MAX;
}

static unsigned long long conv_unsigned(const char *s, char **end, int base) {
    int neg, st;
    unsigned long long v = parse_int(s, end, base, &neg, &st);
    if (st == 2 || st == 3) { LS_ERRNO = LS_EINVAL; return 0; }
    if (st == 1) { LS_ERRNO = LS_ERANGE; return ULLONG_MAX; }
    return neg ? 0ull - v : v;
}

/* long, long long and intmax_t are all 64 bits on arm64 Darwin. */
LS_API long LS(strtol)(const char *s, char **end, int base) { return (long)conv_signed(s, end, base); }
LS_API long long LS(strtoll)(const char *s, char **end, int base) { return conv_signed(s, end, base); }
LS_API long long LS(strtoimax)(const char *s, char **end, int base) { return conv_signed(s, end, base); }
LS_API unsigned long LS(strtoul)(const char *s, char **end, int base) { return (unsigned long)conv_unsigned(s, end, base); }
LS_API unsigned long long LS(strtoull)(const char *s, char **end, int base) { return conv_unsigned(s, end, base); }
LS_API unsigned long long LS(strtoumax)(const char *s, char **end, int base) { return conv_unsigned(s, end, base); }

LS_API int LS(atoi)(const char *s) { return (int)conv_signed(s, 0, 10); }
LS_API long LS(atol)(const char *s) { return (long)conv_signed(s, 0, 10); }
LS_API long long LS(atoll)(const char *s) { return conv_signed(s, 0, 10); }

/* ---- integer helpers ---- */
typedef struct { int quot, rem; } ls_div_t;
typedef struct { long quot, rem; } ls_ldiv_t;
typedef struct { long long quot, rem; } ls_lldiv_t;

/* abs of the most negative value wraps to itself (no trap). */
LS_API int LS(abs)(int x) { return x < 0 ? (int)(0u - (unsigned)x) : x; }
LS_API long LS(labs)(long x) { return x < 0 ? (long)(0ul - (unsigned long)x) : x; }
LS_API long long LS(llabs)(long long x) { return x < 0 ? (long long)(0ull - (unsigned long long)x) : x; }
LS_API ls_div_t LS(div)(int a, int b) { ls_div_t r = { a / b, a % b }; return r; }
LS_API ls_ldiv_t LS(ldiv)(long a, long b) { ls_ldiv_t r = { a / b, a % b }; return r; }
LS_API ls_lldiv_t LS(lldiv)(long long a, long long b) { ls_lldiv_t r = { a / b, a % b }; return r; }

/* ---- sorting ----
 * Introsort: quicksort (median of three, Hoare-style scan that stops on
 * equal keys), always recursing into the smaller side so the depth is at
 * most log2 n; heapsort when the depth budget runs out; insertion sort
 * for short ranges. The comparator only ever sees pointers inside the
 * array. Not stable. */
typedef int (*thunk_cmp)(void *, const void *, const void *);
typedef struct { size_t size; thunk_cmp cmp; void *thunk; } sorter;

static void swap_elems(unsigned char *a, unsigned char *b, size_t n) {
    if (a == b) return;
    while (n--) {
        unsigned char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

#define EL(s, base, i) ((base) + (size_t)(i) * (s)->size)
#define LESS(s, a, b) ((s)->cmp((s)->thunk, (a), (b)) < 0)

static void insertion(const sorter *s, unsigned char *base, size_t n) {
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && s->cmp(s->thunk, EL(s, base, j - 1), EL(s, base, j)) > 0; j--)
            swap_elems(EL(s, base, j - 1), EL(s, base, j), s->size);
}

static void sift_down(const sorter *s, unsigned char *base, size_t root, size_t n) {
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= n) return;
        if (child + 1 < n && LESS(s, EL(s, base, child), EL(s, base, child + 1))) child++;
        if (!LESS(s, EL(s, base, root), EL(s, base, child))) return;
        swap_elems(EL(s, base, root), EL(s, base, child), s->size);
        root = child;
    }
}

static void heapsort_range(const sorter *s, unsigned char *base, size_t n) {
    for (size_t i = n / 2; i-- > 0;) sift_down(s, base, i, n);
    for (size_t end = n; end-- > 1;) {
        swap_elems(base, EL(s, base, end), s->size);
        sift_down(s, base, 0, end);
    }
}

static void introsort(const sorter *s, unsigned char *base, size_t n, int budget) {
    while (n > 12) {
        if (budget-- <= 0) {
            heapsort_range(s, base, n);
            return;
        }
        /* median of first, middle, last goes to the front as the pivot */
        size_t last = n - 1, mid = n / 2;
        if (LESS(s, EL(s, base, mid), base)) swap_elems(base, EL(s, base, mid), s->size);
        if (LESS(s, EL(s, base, last), base)) swap_elems(base, EL(s, base, last), s->size);
        if (LESS(s, EL(s, base, last), EL(s, base, mid))) swap_elems(EL(s, base, mid), EL(s, base, last), s->size);
        swap_elems(base, EL(s, base, mid), s->size);
        size_t i = 1, j = last;
        for (;;) {
            while (i <= j && s->cmp(s->thunk, EL(s, base, i), base) < 0) i++;
            while (i <= j && s->cmp(s->thunk, EL(s, base, j), base) > 0) j--;
            if (i >= j) break;
            swap_elems(EL(s, base, i), EL(s, base, j), s->size);
            i++;
            j--;
        }
        swap_elems(base, EL(s, base, j), s->size);      /* the pivot lands at j */
        size_t left = j, right = n - j - 1;
        if (left < right) {
            introsort(s, base, left, budget);
            base = EL(s, base, j + 1);
            n = right;
        } else {
            introsort(s, EL(s, base, j + 1), right, budget);
            n = left;
        }
    }
    insertion(s, base, n);
}

static void sort_with(void *base, size_t n, size_t size, void *thunk, thunk_cmp cmp) {
    if (n < 2 || size == 0) return;
    sorter s = { size, cmp, thunk };
    int budget = 0;
    for (size_t k = n; k > 1; k >>= 1) budget += 2;
    introsort(&s, base, n, budget);
}

LS_API void LS(qsort_r)(void *base, size_t n, size_t size, void *thunk, int (*cmp)(void *, const void *, const void *)) {
    sort_with(base, n, size, thunk, cmp);
}

/* qsort calls the plain comparator through a small adapter. */
typedef int (*plain_cmp)(const void *, const void *);
static int adapt(void *thunk, const void *a, const void *b) { return (*(plain_cmp *)thunk)(a, b); }

LS_API void LS(qsort)(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    sort_with(base, n, size, &cmp, adapt);
}

LS_API void *LS(bsearch)(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    const unsigned char *b = base;
    while (n > 0) {
        size_t half = n / 2;
        const unsigned char *mid = b + half * size;
        int c = cmp(key, mid);
        if (c == 0) return (void *)mid;
        if (c > 0) {
            b = mid + size;
            n -= half + 1;
        } else {
            n = half;
        }
    }
    return 0;
}
