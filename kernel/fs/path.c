/* Path names (path.h). Our own code. One pass over the input: each
 * component is checked, then appended, dropped (".", empty) or pops the
 * last one ("..") from the output, which therefore stays canonical. */
#include "c2o_abi.h"
#include "path.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "pmm.h"
#include "vm.h"

_Static_assert(C2O_PATH_MAX == 4096, "a path buffer is one page");
char *path_get(void) {
    uint64_t pa = pmm_alloc(0);
    return pa ? (char *)pmm_va(pa) : 0;
}
void path_put(char *p) {
    if (p && pmm_free(virt_to_phys((uint64_t)(uintptr_t)p), 0)) panic("path_put: %p wasn't a path buffer", (void *)p);
}
#else
#include <stdlib.h>
#include <string.h>
char *path_get(void) { return malloc(C2O_PATH_MAX); }
void path_put(char *p) { free(p); }
#endif

int path_resolve(const char *cwd, const char *path, size_t len, char *out) {
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    for (size_t i = 0; i < len; i++)
        if (!path[i]) return C2O_EINVAL;
    size_t n = 0;                       /* out holds n bytes, "" meaning "/" */
    int over = 0;                       /* the result outgrew out; ".." may still shrink it */
    if (path[0] != '/') {
        n = strlen(cwd);
        if (n >= C2O_PATH_MAX) return C2O_EINVAL;
        memcpy(out, cwd, n);
        if (n == 1) n = 0;              /* "/" */
    }
    size_t i = 0;
    while (i < len) {
        while (i < len && path[i] == '/') i++;
        size_t start = i;
        while (i < len && path[i] != '/') i++;
        size_t l = i - start;
        const char *c = path + start;
        if (l == 0 || (l == 1 && c[0] == '.')) continue;
        if (l > C2O_NAME_MAX) return C2O_ENAMETOOLONG;
        if (l == 2 && c[0] == '.' && c[1] == '.') {
            if (over) { over--; continue; }
            while (n > 0 && out[n - 1] != '/') n--;
            if (n > 0) n--;             /* the slash before it */
            continue;
        }
        if (over || n + 1 + l >= C2O_PATH_MAX) { over++; continue; }
        out[n++] = '/';
        memcpy(out + n, c, l);
        n += l;
    }
    if (over) return C2O_ENAMETOOLONG;
    if (n == 0) out[n++] = '/';
    out[n] = 0;
    return (int)n;
}

int path_split(const char *abs, char *parent, const char **name) {
    size_t n = strlen(abs);
    if (n <= 1) return C2O_EINVAL;
    size_t k = n;
    while (k > 0 && abs[k - 1] != '/') k--;
    *name = abs + k;
    size_t pl = k > 1 ? k - 1 : 1;      /* "/a" -> "/" */
    memcpy(parent, abs, pl);
    parent[pl] = 0;
    return (int)(n - k);
}
