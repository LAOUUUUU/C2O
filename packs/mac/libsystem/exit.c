/* libSystem v0 (Mac track M2): exit, atexit, abort, open (variadic) and the
 * fatal-error path. Our own code. */
#include "ls.h"

#define ATEXIT_MAX 64
static void (*handlers[ATEXIT_MAX])(void);
static int nhandlers;

LS_API int LS(atexit)(void (*fn)(void)) {
    if (!fn || nhandlers == ATEXIT_MAX) {
        LS_ERRNO = LS_ENOMEM;
        return -1;
    }
    handlers[nhandlers++] = fn;
    return 0;
}

LS_API LS_NORETURN void LS(exit)(int status) {
    /* Last registered first; a handler may register more (they run too). */
    while (nhandlers > 0) handlers[--nhandlers]();
    __ls_stdio_flushall();
    LS(_exit)(status);
}

/* No signals until M4: abort ends the process with the status a shell
 * shows for SIGABRT (128 + 6), without flushing stdio (as abort does). */
LS_API LS_NORETURN void LS(abort)(void) { LS(_exit)(134); }

static size_t len0(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

LS_NORETURN void __ls_fatal(const char *msg) {
    static const char pre[] = "libSystem: ";
    LS(write)(2, pre, sizeof pre - 1);
    LS(write)(2, msg, len0(msg));
    LS(write)(2, "\n", 1);
    LS(abort)();
}

#ifndef LS_HOST_TEST
int __ls_sys_open(const char *path, int flags, int mode);

void *__ls_sys_mmap(void *addr, size_t len, int prot, int flags, int fd, ls_off_t off);

/* The kernel maps nothing for length 0 and returns 0; the C function says
 * EINVAL, as macOS's does (measured). */
LS_API void *LS(mmap)(void *addr, size_t len, int prot, int flags, int fd, ls_off_t off) {
    if (!len) {
        LS_ERRNO = LS_EINVAL;
        return LS_MAP_FAILED;
    }
    return __ls_sys_mmap(addr, len, prot, flags, fd, off);
}

int __ls_sys_sysctlbyname(const char *name, size_t namelen, void *old, size_t *oldlenp, void *new, size_t newlen);

/* The kernel call takes the name's length too. */
LS_API int LS(sysctlbyname)(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen) {
    return __ls_sys_sysctlbyname(name, LS(strlen)(name), oldp, oldlenp, newp, newlen);
}

/* open's mode is variadic: on Apple arm64 it is on the stack, not in x2. */
LS_API int LS(open)(const char *path, int flags, ...) {
    int mode = 0;
    if (flags & LS_O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    return __ls_sys_open(path, flags, mode);
}
#endif
