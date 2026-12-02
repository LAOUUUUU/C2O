/* libSystem v0 (Mac track M2): the internal header every libSystem file
 * includes. Our own declarations of the C library surface Mac programs
 * bind to, with the layouts the macOS SDK inlines into programs (FILE's
 * first fields, struct stat, the ctype table), written from measurements
 * and the public headers read as documentation (docs/CLEANROOM.md).
 *
 * One source, two builds:
 *   - the dylib (mk/mac.mk): clang -target arm64-apple-macos13, freestanding,
 *     LS(name) is the plain C name, LS_API exports it;
 *   - host tests (-DLS_HOST_TEST): LS(name) is c2o_name so our functions
 *     sit next to the host's C library and can be compared with it; the
 *     system calls come from tests/host/ls_shim.c.
 * Everything not marked LS_API stays inside the dylib (-fvisibility=hidden). */
#ifndef C2O_LS_H
#define C2O_LS_H
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef LS_HOST_TEST
#define LS(n) c2o_##n
#define LS_API
#else
#define LS(n) n
#define LS_API __attribute__((visibility("default")))
#endif
#define LS_HIDDEN __attribute__((visibility("hidden")))
#define LS_NORETURN __attribute__((noreturn))

typedef long ls_ssize_t;
typedef long long ls_off_t;

/* ---- errno (positive Darwin values; ___error is per thread in M5) ---- */
LS_API int *LS(__error)(void);
#define LS_ERRNO (*LS(__error)())
#define LS_EPERM 1
#define LS_ENOENT 2
#define LS_EIO 5
#define LS_EBADF 9
#define LS_ENOMEM 12
#define LS_EACCES 13
#define LS_EFAULT 14
#define LS_EEXIST 17
#define LS_EINVAL 22
#define LS_EMFILE 24
#define LS_ENOSPC 28
#define LS_ERANGE 34
#define LS_ENOSYS 78
#define LS_EOVERFLOW 84

/* ---- system calls (sys.S: svc #0x80; host: ls_shim.c) ---- */
/* Darwin open flags (fcntl.h values). */
#define LS_O_RDONLY 0x0
#define LS_O_WRONLY 0x1
#define LS_O_RDWR 0x2
#define LS_O_ACCMODE 0x3
#define LS_O_NONBLOCK 0x4
#define LS_O_APPEND 0x8
#define LS_O_CREAT 0x200
#define LS_O_TRUNC 0x400
#define LS_O_EXCL 0x800
#define LS_O_CLOEXEC 0x1000000
#define LS_SEEK_SET 0
#define LS_SEEK_CUR 1
#define LS_SEEK_END 2
/* Darwin mmap values (sys/mman.h). */
#define LS_PROT_NONE 0
#define LS_PROT_READ 1
#define LS_PROT_WRITE 2
#define LS_PROT_EXEC 4
#define LS_MAP_SHARED 0x1
#define LS_MAP_PRIVATE 0x2
#define LS_MAP_FIXED 0x10
#define LS_MAP_ANON 0x1000
#define LS_MAP_FAILED ((void *)-1)
#define LS_PAGE 16384                     /* what Darwin programs believe (hw.pagesize) */

LS_API ls_ssize_t LS(read)(int fd, void *buf, size_t n);
LS_API ls_ssize_t LS(write)(int fd, const void *buf, size_t n);
LS_API int LS(open)(const char *path, int flags, ...);
LS_API int LS(close)(int fd);
LS_API ls_off_t LS(lseek)(int fd, ls_off_t off, int whence);
LS_API ls_ssize_t LS(pread)(int fd, void *buf, size_t n, ls_off_t off);
LS_API void *LS(mmap)(void *addr, size_t len, int prot, int flags, int fd, ls_off_t off);
LS_API int LS(munmap)(void *addr, size_t len);
LS_API int LS(mprotect)(void *addr, size_t len, int prot);
LS_API int LS(getpid)(void);
LS_API int LS(issetugid)(void);
LS_API int LS(getentropy)(void *buf, size_t n);
LS_API int LS(sysctlbyname)(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
LS_API LS_NORETURN void LS(_exit)(int status);

/* Darwin struct stat (64-bit inodes; 144 bytes, measured on macOS 27.2). */
struct ls_timespec { long tv_sec; long tv_nsec; };
struct ls_stat {
    int32_t st_dev;                       /* 0 */
    uint16_t st_mode;                     /* 4: S_IF* | permissions */
    uint16_t st_nlink;                    /* 6 */
    uint64_t st_ino;                      /* 8 */
    uint32_t st_uid, st_gid;              /* 16, 20 */
    int32_t st_rdev;                      /* 24 */
    struct ls_timespec st_atim, st_mtim, st_ctim, st_birthtim;   /* 32, 48, 64, 80 */
    int64_t st_size;                      /* 96 */
    int64_t st_blocks;                    /* 104 */
    int32_t st_blksize;                   /* 112 */
    uint32_t st_flags, st_gen;            /* 116, 120 */
    int32_t st_lspare;                    /* 124 */
    int64_t st_qspare[2];                 /* 128 */
};
_Static_assert(sizeof(struct ls_stat) == 144, "Darwin struct stat is 144 bytes");
#define LS_S_IFMT 0170000
#define LS_S_IFCHR 0020000
#define LS_S_IFDIR 0040000
#define LS_S_IFREG 0100000
LS_API int LS(fstat)(int fd, struct ls_stat *st);

/* ---- start-up and exit (init.c, exit.c) ---- */
LS_API extern char **LS(environ);
LS_API LS_NORETURN void LS(exit)(int status);
LS_API LS_NORETURN void LS(abort)(void);
LS_API int LS(atexit)(void (*fn)(void));
/* stdio.c: flush every open FILE; exit() calls it after the atexit functions. */
LS_HIDDEN void __ls_stdio_flushall(void);
/* Write a message to fd 2 and abort (no stdio, no malloc). */
LS_HIDDEN LS_NORETURN void __ls_fatal(const char *msg);
/* Read-only memory of the loaded images (init.c: the program's and our
 * own segments that are never writable once dyld is done): printf's %n is
 * only allowed with a format there. Host tests add ranges themselves. */
LS_HIDDEN void __ls_add_readonly(uintptr_t lo, uintptr_t hi);
LS_HIDDEN int __ls_readonly(const void *p);

/* ---- memory (malloc.c) ---- */
LS_API void *LS(malloc)(size_t n);
LS_API void LS(free)(void *p);
LS_API void *LS(calloc)(size_t n, size_t size);
LS_API void *LS(realloc)(void *p, size_t n);
LS_API void *LS(reallocf)(void *p, size_t n);
LS_API int LS(posix_memalign)(void **out, size_t align, size_t n);
LS_API void *LS(aligned_alloc)(size_t align, size_t n);
LS_API size_t LS(malloc_size)(const void *p);

/* ---- strings and memory (string.c) ---- */
LS_API size_t LS(strlen)(const char *s);
LS_API size_t LS(strnlen)(const char *s, size_t max);
LS_API void *LS(memcpy)(void *d, const void *s, size_t n);
LS_API void *LS(memmove)(void *d, const void *s, size_t n);
LS_API void *LS(memset)(void *d, int c, size_t n);
LS_API int LS(memcmp)(const void *a, const void *b, size_t n);
LS_API void *LS(memchr)(const void *s, int c, size_t n);
LS_API char *LS(strcpy)(char *d, const char *s);
LS_API char *LS(strncpy)(char *d, const char *s, size_t n);
LS_API char *LS(strcat)(char *d, const char *s);
LS_API char *LS(strncat)(char *d, const char *s, size_t n);
LS_API int LS(strcmp)(const char *a, const char *b);
LS_API int LS(strncmp)(const char *a, const char *b, size_t n);
LS_API char *LS(strchr)(const char *s, int c);
LS_API char *LS(strrchr)(const char *s, int c);
LS_API char *LS(strstr)(const char *h, const char *n);
LS_API char *LS(strdup)(const char *s);
LS_API char *LS(strerror)(int e);
LS_API char *LS(getenv)(const char *name);

/* ---- formatting (printf.c) ---- */
/* A sink takes n bytes (not NUL-terminated); 0, or -1 to stop. */
typedef int (*ls_sink)(void *ctx, const char *s, size_t n);
/* printf-style formatting into a sink: the number of bytes produced
 * (also when a sink stopped early, counting what it was given), or -1
 * with errno set (EOVERFLOW past INT_MAX, EINVAL for a bad conversion). */
LS_HIDDEN int __ls_vformat(ls_sink put, void *ctx, const char *fmt, va_list ap);
LS_API int LS(vsnprintf)(char *s, size_t n, const char *fmt, va_list ap);

/* ---- stdio (stdio.c): FILE as the SDK's inline macros see it ----
 * Programs reach FILE fields through SDK macros (getc_unlocked,
 * putc_unlocked via __sgetc/__sputc, feof_unlocked, fileno_unlocked).
 * Those macros read _p at 0, _r at 8, _w at 12, _flags at 16 (EOF 0x20,
 * ERR 0x40), _file at 18 and _lbfsize at 40. We keep r = w = lbfsize = 0
 * at all times (every entry point resets r and w, which the macros
 * decrement), so an inline get or put always falls through to __srget or
 * __swbuf, and the rest of the 152 bytes is ours. */
#define LS_FILE_SIZE 152
#define LS_F_EOF 0x20
#define LS_F_ERR 0x40
typedef struct ls_file {
    unsigned char *p;                     /* 0: unused by us (inline paths are off) */
    int r, w;                             /* 8, 12: always 0 on return to the program */
    short flags;                          /* 16: LS_F_EOF / LS_F_ERR (+ our own bits above 0x40) */
    short fd;                             /* 18 */
    uint32_t pad0;                        /* 20 */
    unsigned char *bf_base;               /* 24: unused (SDK's _bf._base) */
    int bf_size;                          /* 32 */
    int pad1;                             /* 36 */
    int lbfsize;                          /* 40: always 0 */
    int pad2;                             /* 44 */
    unsigned char priv[LS_FILE_SIZE - 48];   /* 48-151: stdio.c's own state */
} LS_FILE;
_Static_assert(sizeof(LS_FILE) == LS_FILE_SIZE, "FILE must be 152 bytes");
_Static_assert(offsetof(LS_FILE, flags) == 16 && offsetof(LS_FILE, fd) == 18 && offsetof(LS_FILE, lbfsize) == 40,
               "FILE fields where the SDK's macros look");

LS_API extern LS_FILE *LS(__stdinp);
LS_API extern LS_FILE *LS(__stdoutp);
LS_API extern LS_FILE *LS(__stderrp);
#endif
