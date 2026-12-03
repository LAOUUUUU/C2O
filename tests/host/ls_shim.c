/* Host tests of libSystem v0 (Mac track M2): the system calls of ls.h on
 * the host's own C library, so our libSystem files (built with
 * -DLS_HOST_TEST, every name prefixed c2o_) run under ASan next to the
 * host's functions. Darwin flag values are translated to the host's (the
 * box is Linux). errno goes into our own errno (c2o___error). Our own code. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ls.h"

static long ret(long r) {
    if (r < 0) *c2o___error() = errno == ENOENT ? LS_ENOENT : errno == EBADF ? LS_EBADF : errno == EEXIST ? LS_EEXIST
                                 : errno == ENOMEM ? LS_ENOMEM : errno == EACCES ? LS_EACCES : LS_EINVAL;
    return r;
}

ls_ssize_t c2o_read(int fd, void *buf, size_t n) { return ret(read(fd, buf, n)); }
ls_ssize_t c2o_write(int fd, const void *buf, size_t n) { return ret(write(fd, buf, n)); }
ls_ssize_t c2o_pread(int fd, void *buf, size_t n, ls_off_t off) { return ret(pread(fd, buf, n, off)); }
int c2o_close(int fd) { return (int)ret(close(fd)); }
ls_off_t c2o_lseek(int fd, ls_off_t off, int whence) {
    int w = whence == LS_SEEK_SET ? SEEK_SET : whence == LS_SEEK_CUR ? SEEK_CUR : SEEK_END;
    return ret(lseek(fd, off, w));
}

int c2o_open(const char *path, int flags, ...) {
    int h = (flags & LS_O_ACCMODE) == LS_O_WRONLY ? O_WRONLY : (flags & LS_O_ACCMODE) == LS_O_RDWR ? O_RDWR : O_RDONLY;
    if (flags & LS_O_CREAT) h |= O_CREAT;
    if (flags & LS_O_TRUNC) h |= O_TRUNC;
    if (flags & LS_O_EXCL) h |= O_EXCL;
    if (flags & LS_O_APPEND) h |= O_APPEND;
    if (flags & LS_O_CLOEXEC) h |= O_CLOEXEC;
    va_list ap;
    va_start(ap, flags);
    int mode = flags & LS_O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    return (int)ret(open(path, h, mode));
}

void *c2o_mmap(void *addr, size_t len, int prot, int flags, int fd, ls_off_t off) {
    int hp = (prot & LS_PROT_READ ? PROT_READ : 0) | (prot & LS_PROT_WRITE ? PROT_WRITE : 0) |
             (prot & LS_PROT_EXEC ? PROT_EXEC : 0);
    int hf = (flags & LS_MAP_SHARED ? MAP_SHARED : MAP_PRIVATE) | (flags & LS_MAP_FIXED ? MAP_FIXED : 0) |
             (flags & LS_MAP_ANON ? MAP_ANON : 0);
    void *p = mmap(addr, len, hp, hf, fd, off);
    if (p == MAP_FAILED) {
        ret(-1);
        return LS_MAP_FAILED;
    }
    return p;
}
int c2o_munmap(void *addr, size_t len) { return (int)ret(munmap(addr, len)); }
int c2o_mprotect(void *addr, size_t len, int prot) {
    int hp = (prot & LS_PROT_READ ? PROT_READ : 0) | (prot & LS_PROT_WRITE ? PROT_WRITE : 0) |
             (prot & LS_PROT_EXEC ? PROT_EXEC : 0);
    return (int)ret(mprotect(addr, len, hp));
}
int c2o_getpid(void) { return getpid(); }
int c2o_issetugid(void) { return 0; }
int c2o_getentropy(void *buf, size_t n) {
    for (size_t i = 0; i < n; i++) ((unsigned char *)buf)[i] = (unsigned char)rand();
    return 0;
}
int c2o_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen) {
    (void)newp;
    (void)newlen;
    if (strcmp(name, "hw.pagesize") || !oldlenp) {
        *c2o___error() = LS_ENOENT;
        return -1;
    }
    long long v = LS_PAGE;
    if (oldp && *oldlenp < sizeof v) {
        *c2o___error() = LS_ENOMEM;
        return -1;
    }
    if (oldp) memcpy(oldp, &v, sizeof v);
    *oldlenp = sizeof v;
    return 0;
}
int c2o_fstat(int fd, struct ls_stat *st) {
    struct stat h;
    if (ret(fstat(fd, &h)) < 0) return -1;
    memset(st, 0, sizeof *st);
    st->st_mode = (uint16_t)(S_ISDIR(h.st_mode) ? LS_S_IFDIR : S_ISREG(h.st_mode) ? LS_S_IFREG : LS_S_IFCHR) |
                  (h.st_mode & 0777);
    st->st_size = h.st_size;
    st->st_blksize = 4096;
    st->st_nlink = 1;
    return 0;
}
void c2o__exit(int status) { _exit(status); }
