/* System call wrappers and a few helpers for native C2O programs. */
#ifndef C2O_USER_H
#define C2O_USER_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"

static inline long c2o_syscall(long nr, long a0, long a1, long a2) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    __asm__ volatile("svc #0xC2" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

static inline __attribute__((noreturn)) void sys_exit(int code) {
    c2o_syscall(SYS_EXIT, code, 0, 0);
    __builtin_unreachable();
}
static inline long sys_write(int fd, const void *buf, size_t len) { return c2o_syscall(SYS_WRITE, fd, (long)buf, (long)len); }
static inline long sys_yield(void) { return c2o_syscall(SYS_YIELD, 0, 0, 0); }
static inline long sys_sleep_ms(long ms) { return c2o_syscall(SYS_SLEEP_MS, ms, 0, 0); }
static inline long sys_getpid(void) { return c2o_syscall(SYS_GETPID, 0, 0, 0); }
static inline long sys_spawn(const char *name, size_t len, long arg) { return c2o_syscall(SYS_SPAWN, (long)name, (long)len, arg); }
static inline long sys_wait(long pid, int *status) { return c2o_syscall(SYS_WAIT, pid, (long)status, 0); }
static inline long sys_clock_ms(void) { return c2o_syscall(SYS_CLOCK_MS, 0, 0, 0); }

size_t strlen(const char *s);
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void print(const char *s);
void print_num(long v);
void print_flush(void);   /* write out a partial line (crt0 does this at exit) */
/* "c2o: user: <name>: FAIL <what> (<got>)" and exit 1. */
__attribute__((noreturn)) void fail(const char *name, const char *what, long got);
#define spawn_str(s, arg) sys_spawn((s), sizeof(s) - 1, (arg))
#endif
