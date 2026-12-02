/* System call wrappers and a few helpers for native C2O programs. */
#ifndef C2O_USER_H
#define C2O_USER_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"

/* The gate this library calls: the native one, unless built for another
 * personality with the same numbering (-DC2O_USER_SVC=0x7D for pktest). */
#ifndef C2O_USER_SVC
#define C2O_USER_SVC 0xC2
#endif
#define C2O_STR2(x) #x
#define C2O_STR(x) C2O_STR2(x)

static inline long c2o_syscall4(long nr, long a0, long a1, long a2, long a3) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    __asm__ volatile("svc #" C2O_STR(C2O_USER_SVC) : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}
static inline long c2o_syscall(long nr, long a0, long a1, long a2) { return c2o_syscall4(nr, a0, a1, a2, 0); }
static inline long c2o_syscall6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #" C2O_STR(C2O_USER_SVC) : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory");
    return x0;
}

static inline __attribute__((noreturn)) void sys_exit(int code) {
    c2o_syscall(SYS_EXIT, code, 0, 0);
    __builtin_unreachable();
}
static inline long sys_write(int fd, const void *buf, size_t len) { return c2o_syscall(SYS_WRITE, fd, (long)buf, (long)len); }
static inline long sys_read(int fd, void *buf, size_t len) { return c2o_syscall(SYS_READ, fd, (long)buf, (long)len); }
static inline long sys_yield(void) { return c2o_syscall(SYS_YIELD, 0, 0, 0); }
static inline long sys_sleep_ms(long ms) { return c2o_syscall(SYS_SLEEP_MS, ms, 0, 0); }
static inline long sys_getpid(void) { return c2o_syscall(SYS_GETPID, 0, 0, 0); }
static inline long sys_spawn(const char *path, size_t len, const char *args, size_t args_len) {
    return c2o_syscall4(SYS_SPAWN, (long)path, (long)len, (long)args, (long)args_len);
}
static inline long sys_exec(const char *path, size_t len, const char *args, size_t args_len) {
    return c2o_syscall4(SYS_EXEC, (long)path, (long)len, (long)args, (long)args_len);
}
static inline long sys_wait(long pid, int *status, long flags) { return c2o_syscall(SYS_WAIT, pid, (long)status, flags); }
static inline long sys_clock_ms(void) { return c2o_syscall(SYS_CLOCK_MS, 0, 0, 0); }
static inline long sys_open(const char *path, size_t len, long flags) { return c2o_syscall(SYS_OPEN, (long)path, (long)len, flags); }
static inline long sys_close(long fd) { return c2o_syscall(SYS_CLOSE, fd, 0, 0); }
static inline long sys_seek(long fd, long off, long whence) { return c2o_syscall(SYS_SEEK, fd, off, whence); }
static inline long sys_stat(const char *path, size_t len, struct c2o_stat *st) { return c2o_syscall(SYS_STAT, (long)path, (long)len, (long)st); }
static inline long sys_fstat(long fd, struct c2o_stat *st) { return c2o_syscall(SYS_FSTAT, fd, (long)st, 0); }
static inline long sys_readdir(long fd, struct c2o_dirent *e) { return c2o_syscall(SYS_READDIR, fd, (long)e, 0); }
static inline long sys_mkdir(const char *path, size_t len) { return c2o_syscall(SYS_MKDIR, (long)path, (long)len, 0); }
static inline long sys_unlink(const char *path, size_t len) { return c2o_syscall(SYS_UNLINK, (long)path, (long)len, 0); }
static inline long sys_chdir(const char *path, size_t len) { return c2o_syscall(SYS_CHDIR, (long)path, (long)len, 0); }
static inline long sys_getcwd(char *buf, size_t len) { return c2o_syscall(SYS_GETCWD, (long)buf, (long)len, 0); }
static inline long sys_pack_install(const char *path, size_t len) { return c2o_syscall(SYS_PACK_INSTALL, (long)path, (long)len, 0); }
static inline long sys_pack_remove(const char *name, size_t len) { return c2o_syscall(SYS_PACK_REMOVE, (long)name, (long)len, 0); }
static inline long sys_pack_list(struct c2o_packinfo *buf, long max) { return c2o_syscall(SYS_PACK_LIST, (long)buf, max, 0); }
static inline long sys_spawnx(const struct c2o_spawnx *req) { return c2o_syscall(SYS_SPAWNX, (long)req, 0, 0); }
static inline long sys_execx(const struct c2o_spawnx *req) { return c2o_syscall(SYS_EXECX, (long)req, 0, 0); }
static inline long sys_mmap(uint64_t addr, uint64_t len, long prot, long flags, long fd, uint64_t off) {
    return c2o_syscall6(SYS_MMAP, (long)addr, (long)len, prot, flags, fd, (long)off);
}
static inline long sys_munmap(uint64_t addr, uint64_t len) { return c2o_syscall(SYS_MUNMAP, (long)addr, (long)len, 0); }
static inline long sys_mprotect(uint64_t addr, uint64_t len, long prot) {
    return c2o_syscall(SYS_MPROTECT, (long)addr, (long)len, prot);
}
static inline uint64_t read_tpidrro(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(v));
    return v;
}

size_t strlen(const char *s);
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int strcmp(const char *a, const char *b);
void print(const char *s);
void print_num(long v);
void print_flush(void);   /* write out a partial line (crt0 does this at exit) */
/* "c2o: user: <name>: FAIL <what> (<got>)" and exit 1. */
__attribute__((noreturn)) void fail(const char *name, const char *what, long got);
/* A path literal as (pointer, length). */
#define P(s) (s), sizeof(s) - 1
/* argv[1] as a decimal number (0 if missing). */
long arg_num(int argc, char **argv);
/* Pack argv (NULL-terminated) into the spawn/exec format; length or -1. */
long pack_args(const char *const *argv, char *buf, size_t cap);
/* spawn/exec a path with an argv list. */
long spawnv(const char *path, const char *const *argv);
long execv(const char *path, const char *const *argv);
/* spawn /bin/<name> with argv = { name, num } and wait: its status, or
 * the spawn error. */
long run_num(const char *name, long num);
#endif
