/* Host tests for path names (kernel/fs/path.c): fixed cases, then a fuzzer
 * that checks every result is canonical and matches a second, independent
 * model (a component stack). Run under ASan/UBSan. Our own code. */
#define _POSIX_C_SOURCE 200809L   /* strtok_r */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "path.h"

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
    char stack[600][70];
    int n = 0;
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    if (memchr(p, 0, len)) return C2O_EINVAL;
    char all[1024];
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

    char name[200];
    memset(name, 'n', C2O_NAME_MAX);
    name[C2O_NAME_MAX] = 0;
    CHECK(path_resolve("/", name, strlen(name), out) == C2O_NAME_MAX + 1);
    name[C2O_NAME_MAX] = 'n';
    name[C2O_NAME_MAX + 1] = 0;
    CHECK(path_resolve("/", name, strlen(name), out) == C2O_ENAMETOOLONG);
    /* A too-long component that ".." would remove is still refused. */
    char p2[300];
    snprintf(p2, sizeof p2, "%s/..", name);
    CHECK(path_resolve("/", p2, strlen(p2), out) == C2O_ENAMETOOLONG);

    char longp[400];
    memset(longp, 'a', sizeof longp);
    for (int i = 10; i < 400; i += 11) longp[i] = '/';
    CHECK(path_resolve("/", longp, 254, out) == 255);                /* "/" + 254 bytes: fits */
    CHECK(path_resolve("/", longp, 255, out) == C2O_ENAMETOOLONG);   /* the result doesn't */
    CHECK(path_resolve("/", longp, 256, out) == C2O_ENAMETOOLONG);   /* input too long */
    /* cwd + path that overflows together. */
    char cwd[C2O_PATH_MAX];
    int cl = path_resolve("/", longp, 250, cwd);
    CHECK(cl > 200);
    CHECK(path_resolve(cwd, "abcdefghij", 10, out) == C2O_ENAMETOOLONG);
    CHECK(path_resolve(cwd, "..", 2, out) > 0);

    /* path_split */
    char parent[C2O_PATH_MAX];
    const char *nm;
    CHECK(path_split("/", parent, &nm) == C2O_EINVAL);
    CHECK(path_split("/a", parent, &nm) == 1 && !strcmp(parent, "/") && !strcmp(nm, "a"));
    CHECK(path_split("/a/bc", parent, &nm) == 2 && !strcmp(parent, "/a") && !strcmp(nm, "bc"));

    /* --- fuzz: random paths from a small alphabet that hits every case --- */
    static const char *pieces[] = { "/", "//", ".", "..", "a", "bb", "...", ".x", "x.", "\0",
                                    "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn",
                                    "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn" };
    int ok = 0, errs = 0;
    for (int i = 0; i < 300000; i++) {
        char cwdb[C2O_PATH_MAX] = "/";
        char in[600];
        size_t len = 0;
        int parts = (int)(next() % 24);
        for (int k = 0; k < parts; k++) {
            const char *pc = pieces[next() % (sizeof pieces / sizeof pieces[0])];
            size_t l = pc[0] ? strlen(pc) : 1;
            if (len + l >= sizeof in) break;
            memcpy(in + len, pc, l);
            len += l;
        }
        if (next() % 3 == 0) {                   /* a random canonical cwd */
            char tmp[300];
            size_t tl = 0;
            int d = (int)(next() % 8);
            for (int k = 0; k < d; k++) {
                tl += (size_t)snprintf(tmp + tl, sizeof tmp - tl, "/d%d", (int)(next() % 100));
            }
            if (tl) path_resolve("/", tmp, tl, cwdb);
        }
        char want[C2O_PATH_MAX + 8];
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
