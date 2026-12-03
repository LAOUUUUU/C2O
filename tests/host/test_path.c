/* Host tests for path names (kernel/fs/path.c): fixed cases, then a fuzzer
 * that checks every result is canonical and matches a second, independent
 * model (a component stack). Run under ASan/UBSan. Our own code. */
#define _POSIX_C_SOURCE 200809L   /* strtok_r */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "path.h"
#include <stdarg.h>

/* Kernel code linked into this test reports misuse through panic(); any
 * panic here is a bug. Linux's linker needs the definition even when no
 * test reaches the call. */
void panic(const char *fmt, ...);
void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("panic: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    abort();
}

static char out[C2O_PATH_MAX];

static const char *res(const char *cwd, const char *p) {
    static char buf[64];
    int r = path_resolve(cwd, p, strlen(p), out);
    if (r < 0) { snprintf(buf, sizeof buf, "error %d", r); return buf; }
    if ((size_t)r != strlen(out)) return "length wrong";
    return out;
}

/* Canonical: starts with '/', no "//", no "." or ".." component, no
 * trailing '/' unless it is "/", every component <= NAME_MAX. */
static int canonical(const char *s) {
    size_t n = strlen(s);
    if (!n || s[0] != '/' || n >= C2O_PATH_MAX) return 0;
    if (n == 1) return 1;
    if (s[n - 1] == '/') return 0;
    const char *c = s + 1;
    while (*c) {
        const char *e = strchr(c, '/');
        size_t l = e ? (size_t)(e - c) : strlen(c);
        if (l == 0 || l > C2O_NAME_MAX) return 0;
        if ((l == 1 && c[0] == '.') || (l == 2 && c[0] == '.' && c[1] == '.')) return 0;
        c += l;
        if (*c) c++;
    }
    return 1;
}

/* The model: split cwd and path into a stack of components. */
static int model(const char *cwd, const char *p, size_t len, char *o) {
    static char stack[C2O_PATH_MAX * 2][C2O_NAME_MAX + 2];
    int n = 0;
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    if (memchr(p, 0, len)) return C2O_EINVAL;
    static char all[3 * C2O_PATH_MAX];
    size_t k = 0;
    if (p[0] != '/') { strcpy(all, cwd); k = strlen(cwd); all[k++] = '/'; }
    memcpy(all + k, p, len);
    all[k + len] = 0;
    char *save = 0;
    for (char *t = strtok_r(all, "/", &save); t; t = strtok_r(0, "/", &save)) {
        if (strlen(t) > C2O_NAME_MAX) return C2O_ENAMETOOLONG;
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..")) { if (n) n--; continue; }
        strcpy(stack[n++], t);
    }
    o[0] = 0;
    size_t used = 0;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(stack[i]);
        if (used + 1 + l >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
        o[used++] = '/';
        memcpy(o + used, stack[i], l);
        used += l;
        o[used] = 0;
    }
    if (!used) strcpy(o, "/");
    return (int)strlen(o);
}

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
    CHECK_STR(res("/", "/"), "/");
    CHECK_STR(res("/", "a"), "/a");
    CHECK_STR(res("/x/y", "a/b"), "/x/y/a/b");
    CHECK_STR(res("/x/y", "/a//b/"), "/a/b");
    CHECK_STR(res("/x/y", ".."), "/x");
    CHECK_STR(res("/x/y", "../.."), "/");
    CHECK_STR(res("/x/y", "../../../.."), "/");
    CHECK_STR(res("/", "/.."), "/");
    CHECK_STR(res("/x", "./././"), "/x");
    CHECK_STR(res("/x", "a/../b/./c/.."), "/x/b");
    CHECK_STR(res("/", "..."), "/...");
    CHECK_STR(res("/", ".hidden"), "/.hidden");
    CHECK_STR(res("/", "a..b/..c"), "/a..b/..c");
    CHECK_STR(res("/", ""), "error -4");
    CHECK(path_resolve("/", "a\0b", 3, out) == C2O_EINVAL);
    CHECK(path_resolve("/", "abc", 2, out) == 3 - 1 + 1 && !strcmp(out, "/ab"));   /* len, not the NUL */

    /* K10: names up to 255 bytes, paths up to 4095 bytes plus the NUL. */
    CHECK(C2O_NAME_MAX == 255 && C2O_PATH_MAX == 4096);
    char name[C2O_NAME_MAX + 8];
    memset(name, 'n', C2O_NAME_MAX);
    name[C2O_NAME_MAX] = 0;
    CHECK(path_resolve("/", name, strlen(name), out) == C2O_NAME_MAX + 1);
    name[C2O_NAME_MAX] = 'n';
    name[C2O_NAME_MAX + 1] = 0;
    CHECK(path_resolve("/", name, strlen(name), out) == C2O_ENAMETOOLONG);
    /* A too-long component that ".." would remove is still refused. */
    char p2[C2O_NAME_MAX + 16];
    snprintf(p2, sizeof p2, "%s/..", name);
    CHECK(path_resolve("/", p2, strlen(p2), out) == C2O_ENAMETOOLONG);

    static char longp[C2O_PATH_MAX + 200];
    memset(longp, 'a', sizeof longp);
    for (int i = 10; i < (int)sizeof longp; i += 11) longp[i] = '/';
    CHECK(path_resolve("/", longp, C2O_PATH_MAX - 2, out) == C2O_PATH_MAX - 1);   /* "/" + 4094 bytes: fits */
    CHECK(path_resolve("/", longp, C2O_PATH_MAX - 1, out) == C2O_ENAMETOOLONG);   /* the result doesn't */
    CHECK(path_resolve("/", longp, C2O_PATH_MAX, out) == C2O_ENAMETOOLONG);       /* input too long */
    static char slashes[C2O_PATH_MAX + 1];
    memset(slashes, '/', sizeof slashes);
    CHECK(path_resolve("/", slashes, C2O_PATH_MAX - 1, out) == 1);                /* 4,095 slashes: "/" */
    CHECK(path_resolve("/", slashes, C2O_PATH_MAX, out) == C2O_ENAMETOOLONG);    /* 4,096: the input itself is too long */
    /* cwd + path that overflows together. */
    static char cwd[C2O_PATH_MAX];
    int cl = path_resolve("/", longp, C2O_PATH_MAX - 6, cwd);
    CHECK(cl > C2O_PATH_MAX - 10);
    CHECK(path_resolve(cwd, "abcdefghij", 10, out) == C2O_ENAMETOOLONG);
    CHECK(path_resolve(cwd, "..", 2, out) > 0);
    /* Deep: 2,000 one-letter components. */
    static char deep[C2O_PATH_MAX];
    for (int i = 0; i < 2000; i++) { deep[2 * i] = '/'; deep[2 * i + 1] = 'd'; }
    CHECK(path_resolve("/", deep, 4000, out) == 4000);

    /* path_get/path_put: page-sized buffers off the kernel stack. */
    char *pb = path_get();
    CHECK(pb != 0);
    memset(pb, 'x', C2O_PATH_MAX);
    path_put(pb);
    path_put(0);

    /* path_split */
    char parent[C2O_PATH_MAX];
    const char *nm;
    CHECK(path_split("/", parent, &nm) == C2O_EINVAL);
    CHECK(path_split("/a", parent, &nm) == 1 && !strcmp(parent, "/") && !strcmp(nm, "a"));
    CHECK(path_split("/a/bc", parent, &nm) == 2 && !strcmp(parent, "/a") && !strcmp(nm, "bc"));

    /* --- fuzz: random paths from a small alphabet that hits every case --- */
    static char n255[C2O_NAME_MAX + 1], n256[C2O_NAME_MAX + 2], n100[101];
    memset(n255, 'n', C2O_NAME_MAX);
    memset(n256, 'm', C2O_NAME_MAX + 1);
    memset(n100, 'k', 100);
    /* The two refused pieces (a NUL, a 256-byte name) are rare, so most
     * inputs resolve; long ones still overflow 4 KiB often enough. */
    const char *pieces[] = { "/", "//", ".", "..", "a", "bb", "...", ".x", "x.", "/", "..", "a", "/", "/",
                             n255, n100, n100, n100, "/", "a", "bb", "/", ".", "/", "..", "/", "a", "/",
                             "/", "bb", "/", "a", "/", "..", "/", "x.", "/", "a", "/", "..", "/", n100,
                             "\0", n256 };
    int ok = 0, errs = 0;
    for (int i = 0; i < 300000; i++) {
        static char cwdb[C2O_PATH_MAX];
        strcpy(cwdb, "/");
        static char in[C2O_PATH_MAX + 600];
        size_t len = 0;
        int parts = (int)(next() % 64);
        for (int k = 0; k < parts; k++) {
            size_t np = sizeof pieces / sizeof pieces[0], pick = next() % (np * 8);
            const char *pc = pieces[pick < np * 8 - 2 ? pick % (np - 2) : np - 2 + pick % 2];
            size_t l = pc[0] ? strlen(pc) : 1;
            if (len + l >= sizeof in) break;
            memcpy(in + len, pc, l);
            len += l;
        }
        if (next() % 3 == 0) {                   /* a random canonical cwd */
            static char tmp[C2O_PATH_MAX];
            size_t tl = 0;
            int d = (int)(next() % 8), wide = next() % 2;
            for (int k = 0; k < d; k++) {
                if (wide) tl += (size_t)snprintf(tmp + tl, sizeof tmp - tl, "/%.200s%d", n255, (int)(next() % 100));
                else tl += (size_t)snprintf(tmp + tl, sizeof tmp - tl, "/d%d", (int)(next() % 100));
            }
            if (tl) path_resolve("/", tmp, tl, cwdb);
        }
        static char want[C2O_PATH_MAX + 8];
        int r = path_resolve(cwdb, in, len, out);
        int m = model(cwdb, in, len, want);
        if (r != m) {
            CHECK(r == m);
            fprintf(stderr, "  cwd %s, %zu bytes: got %d want %d\n", cwdb, len, r, m);
            if (check_failures > 10) break;
            continue;
        }
        if (r >= 0) {
            ok++;
            CHECK(!strcmp(out, want));
            CHECK(canonical(out));
            CHECK((size_t)r == strlen(out));
        } else {
            errs++;
        }
    }
    printf("path fuzz: 300000 inputs, %d resolved, %d refused\n", ok, errs);
    CHECK(ok > 30000 && errs > 1000);
    CHECK_DONE("path");
}
