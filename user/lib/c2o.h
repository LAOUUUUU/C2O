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
static inline long sys_getcred(struct c2o_cred *c) { return c2o_syscall(SYS_GETCRED, (long)c, 0, 0); }   /* U1 */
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
static inline long sys_mkdir_mode(const char *path, size_t len, long mode) {   /* U1 */
    return c2o_syscall(SYS_MKDIR, (long)path, (long)len, mode);
}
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

/* K9: threads, waits on addresses, signals, pipes. */
static inline long sys_thread_create(const struct c2o_thread_req *r) { return c2o_syscall(SYS_THREAD_CREATE, (long)r, 0, 0); }
static inline __attribute__((noreturn)) void sys_thread_exit(long value) {
    c2o_syscall(SYS_THREAD_EXIT, value, 0, 0);
    __builtin_unreachable();
}
static inline long sys_thread_join(long tid, uint32_t *value, long flags) {
    return c2o_syscall(SYS_THREAD_JOIN, tid, (long)value, flags);
}
static inline long sys_gettid(void) { return c2o_syscall(SYS_GETTID, 0, 0, 0); }
static inline long sys_futex_wait(const void *addr, uint64_t expected, long size, uint64_t timeout_ns) {
    return c2o_syscall4(SYS_FUTEX_WAIT, (long)addr, (long)expected, size, (long)timeout_ns);
}
static inline long sys_futex_wake(const void *addr, long n) { return c2o_syscall(SYS_FUTEX_WAKE, (long)addr, n, 0); }
static inline long sys_sigaction(long sig, const struct c2o_sigaction *a, struct c2o_sigaction *old) {
    return c2o_syscall(SYS_SIGACTION, sig, (long)a, (long)old);
}
static inline long sys_sigmask(long how, uint64_t set, uint64_t *old) { return c2o_syscall(SYS_SIGMASK, how, (long)set, (long)old); }
static inline long sys_sigreturn(const struct c2o_ucontext *uc) { return c2o_syscall(SYS_SIGRETURN, (long)uc, 0, 0); }
static inline long sys_kill(long pid, long sig) { return c2o_syscall(SYS_KILL, pid, sig, 0); }
static inline long sys_tkill(long tid, long sig) { return c2o_syscall(SYS_TKILL, tid, sig, 0); }
static inline long sys_sigaltstack(uint64_t base, uint64_t size) { return c2o_syscall(SYS_SIGALTSTACK, (long)base, (long)size, 0); }
static inline long sys_pipe(int32_t fds[2]) { return c2o_syscall(SYS_PIPE, (long)fds, 0, 0); }
static inline long sys_dup2(long fd, long newfd) { return c2o_syscall(SYS_DUP2, fd, newfd, 0); }
/* K11a: shared-memory objects. */
static inline long sys_shm_create(uint64_t size, long flags) { return c2o_syscall(SYS_SHM_CREATE, (long)size, flags, 0); }
static inline long sys_shm_restrict(long fd) { return c2o_syscall(SYS_SHM_RESTRICT, fd, 0, 0); }
static inline long sys_vm_stats(long pid, struct c2o_vmstats *st) { return c2o_syscall(SYS_VM_STATS, pid, (long)st, 0); }
/* K10 */
static inline long sys_open_mode(const char *path, size_t len, long flags, long mode) {
    return c2o_syscall4(SYS_OPEN, (long)path, (long)len, flags, mode);
}
static inline long sys_statx(const char *path, size_t len, long flags, struct c2o_statx *st) {
    return c2o_syscall4(SYS_STATX, (long)path, (long)len, flags, (long)st);
}
static inline long sys_fstatx(long fd, struct c2o_statx *st) { return c2o_syscall(SYS_FSTATX, fd, (long)st, 0); }
static inline long sys_setattr(const char *path, size_t len, long flags, const struct c2o_setattr *a) {
    return c2o_syscall4(SYS_SETATTR, (long)path, (long)len, flags, (long)a);
}
static inline long sys_fsetattr(long fd, const struct c2o_setattr *a) { return c2o_syscall(SYS_FSETATTR, fd, (long)a, 0); }
static inline long sys_rename(const char *a, size_t al, const char *b, size_t bl, long flags) {
    return c2o_syscall6(SYS_RENAME, (long)a, (long)al, (long)b, (long)bl, flags, 0);
}
static inline long sys_symlink(const char *target, size_t tl, const char *path, size_t pl) {
    return c2o_syscall4(SYS_SYMLINK, (long)target, (long)tl, (long)path, (long)pl);
}
static inline long sys_link(const char *old, size_t ol, const char *path, size_t pl) {
    return c2o_syscall4(SYS_LINK, (long)old, (long)ol, (long)path, (long)pl);
}
static inline long sys_fsync(long fd, long flags) { return c2o_syscall(SYS_FSYNC, fd, flags, 0); }
static inline long sys_sync(void) { return c2o_syscall(SYS_SYNC, 0, 0, 0); }
static inline long sys_mount(const char *src, size_t sl, const char *path, size_t pl, long kind, long flags) {
    return c2o_syscall6(SYS_MOUNT, (long)src, (long)sl, (long)path, (long)pl, kind, flags);
}
static inline long sys_umount(const char *path, size_t pl, long flags) {
    return c2o_syscall(SYS_UMOUNT, (long)path, (long)pl, flags);
}
static inline long sys_readlink(const char *path, size_t len, char *buf, size_t cap) {
    return c2o_syscall4(SYS_READLINK, (long)path, (long)len, (long)buf, (long)cap);
}
static inline long sys_statfs(const char *path, size_t len, struct c2o_statfs *st) {
    return c2o_syscall(SYS_STATFS, (long)path, (long)len, (long)st);
}
static inline long sys_ftruncate(long fd, uint64_t size) { return c2o_syscall(SYS_FTRUNCATE, fd, (long)size, 0); }
static inline long sys_clock_ns(long clock) { return c2o_syscall(SYS_CLOCK_NS, clock, 0, 0); }
static inline long sys_getentropy(void *buf, size_t len, long flags) {
    return c2o_syscall(SYS_GETENTROPY, (long)buf, (long)len, flags);
}
/* K11b: channels, wait_many, timers, classes. */
static inline long sys_thread_class(long tid, long cls) { return c2o_syscall(SYS_THREAD_CLASS, tid, cls, 0); }
static inline long sys_channel_create(int32_t fds[2]) { return c2o_syscall(SYS_CHANNEL_CREATE, (long)fds, 0, 0); }
static inline long sys_channel_write(long fd, const struct c2o_msg *m, long flags) {
    return c2o_syscall(SYS_CHANNEL_WRITE, fd, (long)m, flags);
}
static inline long sys_channel_read(long fd, struct c2o_msg *m, long flags) {
    return c2o_syscall(SYS_CHANNEL_READ, fd, (long)m, flags);
}
static inline long sys_wait_many(const struct c2o_wait *w, long n, uint64_t deadline, long flags) {
    return c2o_syscall4(SYS_WAIT_MANY, (long)w, n, (long)deadline, flags);
}
static inline long sys_timer_create(long flags) { return c2o_syscall(SYS_TIMER_CREATE, flags, 0, 0); }
static inline long sys_timer_set(long fd, uint64_t deadline, uint64_t period, long flags) {
    return c2o_syscall4(SYS_TIMER_SET, fd, (long)deadline, (long)period, flags);
}
/* G5: device control (decision 025). */
static inline long sys_devctl(long fd, uint32_t op, void *arg, size_t len) {
    return c2o_syscall4(SYS_DEVCTL, fd, (long)op, (long)arg, (long)len);
}

/* N1: sockets (decision 034). */
static inline long sys_socket(long family, long type, long proto, long flags) {
    return c2o_syscall4(SYS_SOCKET, family, type, proto, flags);
}
static inline long sys_bind(long fd, const struct c2o_sockaddr *a, size_t len) {
    return c2o_syscall(SYS_BIND, fd, (long)a, (long)len);
}
static inline long sys_connect(long fd, const struct c2o_sockaddr *a, size_t len) {
    return c2o_syscall(SYS_CONNECT, fd, (long)a, (long)len);
}
static inline long sys_send_batch(long fd, struct c2o_sockmsg *m, long n, long flags) {
    return c2o_syscall4(SYS_SEND_BATCH, fd, (long)m, n, flags);
}
static inline long sys_recv_batch(long fd, struct c2o_sockmsg *m, long n, long flags) {
    return c2o_syscall4(SYS_RECV_BATCH, fd, (long)m, n, flags);
}
static inline long sys_sock_name(long fd, long which, struct c2o_sockaddr *a, size_t len) {
    return c2o_syscall4(SYS_SOCK_NAME, fd, which, (long)a, (long)len);
}
static inline long sys_sock_opt(long fd, long opt, void *buf, size_t len, long set) {
    return c2o_syscall6(SYS_SOCK_OPT, fd, opt, (long)buf, (long)len, set, 0);
}
/* N2b: TCP (decision 037). The _until forms: flags C2O_MSG_* and, with
 * C2O_MSG_DEADLINE, a deadline (monotonic ns). */
static inline long sys_connect_until(long fd, const struct c2o_sockaddr *a, size_t len, long flags, uint64_t deadline) {
    return c2o_syscall6(SYS_CONNECT, fd, (long)a, (long)len, flags, (long)deadline, 0);
}
static inline long sys_send_batch_until(long fd, struct c2o_sockmsg *m, long n, long flags, uint64_t deadline) {
    return c2o_syscall6(SYS_SEND_BATCH, fd, (long)m, n, flags, (long)deadline, 0);
}
static inline long sys_recv_batch_until(long fd, struct c2o_sockmsg *m, long n, long flags, uint64_t deadline) {
    return c2o_syscall6(SYS_RECV_BATCH, fd, (long)m, n, flags, (long)deadline, 0);
}
static inline long sys_listen(long fd, long backlog) { return c2o_syscall(SYS_LISTEN, fd, backlog, 0); }
static inline long sys_accept(long fd, struct c2o_sockaddr *peer, size_t len, long flags, uint64_t deadline) {
    return c2o_syscall6(SYS_ACCEPT, fd, (long)peer, (long)len, flags, (long)deadline, 0);
}
static inline long sys_shutdown(long fd, long how) { return c2o_syscall(SYS_SHUTDOWN, fd, how, 0); }
static inline long sys_net_config(long op, void *arg, size_t len) {
    return c2o_syscall(SYS_NET_CONFIG, op, (long)arg, (long)len);
}

/* thr.S: new threads start here with x0 = fn, x1 = arg and end with
 * thread_exit(fn(arg)); handlers return to c2o_sigrestorer, which calls
 * sigreturn on the frame's context. */
void c2o_thread_entry(void);
void c2o_sigrestorer(void);
/* A thread running fn(arg) on [stack, stack + size) (16-byte aligned top),
 * TPIDR_EL0 = tpidr, flags C2O_THREAD_*: its id or an error. */
static inline long thread_start(int (*fn)(void *), void *arg, void *stack, uint64_t size, uint64_t tpidr,
                                uint32_t *clear_tid, long flags) {
    struct c2o_thread_req r = { 0, 0, { 0 }, 0, 0, 0 };
    r.pc = (uint64_t)(uintptr_t)c2o_thread_entry;
    r.sp = ((uint64_t)(uintptr_t)stack + size) & ~15ull;
    r.x[0] = (uint64_t)(uintptr_t)fn;
    r.x[1] = (uint64_t)(uintptr_t)arg;
    r.tpidr = tpidr;
    r.clear_tid = (uint64_t)(uintptr_t)clear_tid;
    r.flags = (uint64_t)flags;
    return sys_thread_create(&r);
}
/* A handler for sig with the library's restorer: 0 or an error. */
static inline long set_handler(int sig, void (*h)(int, struct c2o_siginfo *, struct c2o_ucontext *), uint64_t mask,
                               long flags) {
    struct c2o_sigaction a = { (uint64_t)(uintptr_t)h, mask, (uint64_t)flags, (uint64_t)(uintptr_t)c2o_sigrestorer };
    return sys_sigaction(sig, &a, 0);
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
