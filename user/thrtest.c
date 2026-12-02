/* K9: threads in a process. Our own code.
 *   thrtest            create/join/detach/ids, per-thread registers, clear_tid, the limit
 *   thrtest side-exit  a side thread calls exit(42) while the main thread sleeps   (status 42)
 *   thrtest last       the main thread ends first; the last thread's value ends it (status 7)
 *   thrtest fault      a side thread faults: the whole process is killed          (status -128)
 *   thrtest exec       exec with 4 other threads running                          (status 33)
 *   thrtest exec-side  a side thread execs while the main thread sleeps           (status 33)
 *   thrtest after      what exec runs: one thread, tid = pid                       (status 33)
 *   thrtest exit-race  9 threads (the main one too) call thread_exit at once: the
 *                      process must still end, with the value 7               (status 7)
 *   thrtest block      every thread blocks for good (futex, sleep, pipe read, console read, join); the
 *                      test kills it from outside                                  (status SIGKILL) */
#include "c2o.h"

#define N "thrtest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static uint8_t *stacks(long n, uint64_t each) {
    long r = sys_mmap(0, (uint64_t)n * each, RW, C2O_MAP_ANON, -1, 0);
    if (r < 0) fail(N, "mmap stacks", r);
    return (uint8_t *)r;
}

static uint64_t tpidr(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(v));
    return v;
}

/* d8 and x18 hold a value of this thread's through yields and sleeps
 * (other threads put their own values there meanwhile). */
static int worker(void *arg) {
    long id = (long)arg;
    if (tpidr() != 0x1000 + (uint64_t)id) return 100;
    if (read_tpidrro() != 0) return 102;
    for (int round = 0; round < 60; round++) {
        uint64_t want = (uint64_t)id * 1000 + (uint64_t)round, d8, x18;
        __asm__ volatile("fmov d8, %2\n mov x18, %2\n mov x8, %3\n svc #0xC2\n fmov %0, d8\n mov %1, x18"
                         : "=&r"(d8), "=&r"(x18) : "r"(want), "i"(SYS_YIELD) : "x0", "x8", "x18", "v8", "memory");
        if (d8 != want || x18 != want) return 101;
        if (round % 15 == 0) sys_sleep_ms(1);
    }
    if (sys_gettid() <= 0 || sys_gettid() == sys_getpid()) return 103;
    return (int)id;
}

static volatile uint32_t gate;

static int waiter(void *arg) {
    (void)arg;
    while (!gate) sys_futex_wait((const void *)&gate, 0, 4, C2O_FUTEX_FOREVER);
    return 5;
}

static int quick(void *arg) { return (int)(long)arg; }

static void basics(void) {
    enum { NT = 8 };
    uint8_t *st = stacks(NT, STK);
    long tid[NT];
    for (long i = 0; i < NT; i++) {
        tid[i] = thread_start(worker, (void *)i, st + i * STK, STK, 0x1000 + (uint64_t)i, 0, 0);
        if (tid[i] <= 0 || tid[i] == sys_getpid()) fail(N, "thread_create", tid[i]);
        for (long j = 0; j < i; j++) if (tid[j] == tid[i]) fail(N, "ids differ", tid[i]);
    }
    for (long i = 0; i < NT; i++) {
        uint32_t v = 999;
        long r = sys_thread_join(tid[i], &v, 0);
        if (r != tid[i] || v != (uint32_t)i) fail(N, "join value", (long)v);
    }
    if (sys_thread_join(tid[0], 0, 0) != C2O_ESRCH) fail(N, "joined twice", 0);
    if (sys_thread_join(sys_gettid(), 0, 0) != C2O_EDEADLK) fail(N, "join self", 0);
    if (sys_thread_join(0x7ffffff0, 0, 0) != C2O_ESRCH) fail(N, "join nobody", 0);
    if (sys_thread_join(-1, 0, 0) != C2O_ESRCH) fail(N, "join -1", 0);
    if (sys_gettid() != sys_getpid()) fail(N, "main tid = pid", sys_gettid());
    /* the bad pointer is refused before waiting */
    long t = thread_start(quick, (void *)3, st, STK, 0, 0, 0);
    if (sys_thread_join(t, (uint32_t *)0xffff000040200000ull, 0) != C2O_EFAULT) fail(N, "join value to the kernel", 0);
    if (sys_thread_join(t, 0, 0) != t) fail(N, "join after a refusal", 0);
    /* detached at birth: no join; its record goes by itself */
    volatile uint32_t ctid = 1;
    t = thread_start(quick, (void *)4, st, STK, 0, (uint32_t *)&ctid, C2O_THREAD_DETACHED);
    if (t <= 0) fail(N, "detached create", t);
    if (sys_thread_join(t, 0, 0) != C2O_EINVAL && sys_thread_join(t, 0, 0) != C2O_ESRCH) fail(N, "join a detached", 0);
    while (ctid) sys_futex_wait((const void *)&ctid, 1, 4, C2O_FUTEX_FOREVER);   /* clear_tid wakes us */
    /* detached later */
    t = thread_start(quick, (void *)6, st + STK, STK, 0, 0, 0);
    if (sys_thread_join(t, 0, C2O_JOIN_DETACH) != t) fail(N, "detach", 0);
    if (sys_thread_join(t, 0, C2O_JOIN_DETACH) == t) fail(N, "detach twice", 0);
    sys_sleep_ms(20);
    if (sys_thread_join(t, 0, 0) != C2O_ESRCH && sys_thread_join(t, 0, 0) != C2O_EINVAL) fail(N, "join detached", 0);
    /* bad requests */
    struct c2o_thread_req r;
    memset(&r, 0, sizeof r);
    r.pc = 0xffff000040200000ull;
    r.sp = (uint64_t)(uintptr_t)(st + STK);
    if (sys_thread_create(&r) != C2O_EINVAL) fail(N, "kernel pc", 0);
    r.pc = (uint64_t)(uintptr_t)c2o_thread_entry;
    r.flags = 2;
    if (sys_thread_create(&r) != C2O_EINVAL) fail(N, "unknown flag", 0);
    r.flags = 0;
    r.clear_tid = (uint64_t)(uintptr_t)&ctid + 1;
    if (sys_thread_create(&r) != C2O_EINVAL) fail(N, "misaligned clear_tid", 0);
    if (sys_thread_create((void *)8) != C2O_EFAULT) fail(N, "request at 8", 0);
    if (sys_munmap((uint64_t)(uintptr_t)st, NT * STK)) fail(N, "munmap", 0);
    print("c2o: user: thrtest: create, join, detach, ids ok\n");
    print("c2o: user: thrtest: per-thread TPIDR, FP and registers kept\n");
    print("c2o: user: thrtest: clear_tid wakes a waiter\n");
}

static void limit(void) {
    enum { MAX = C2O_THREAD_MAX, SMALL = 16 * 1024 };
    uint8_t *st = stacks(MAX, SMALL);
    long tid[MAX], n = 0;
    gate = 0;
    for (;;) {
        long t = thread_start(waiter, 0, st + n * SMALL, SMALL, 0, 0, 0);
        if (t == C2O_EAGAIN) break;
        if (t <= 0 || n == MAX) fail(N, "limit create", t);
        tid[n++] = t;
    }
    if (n != MAX - 1) fail(N, "threads before EAGAIN", n);   /* with the main one: 64 */
    gate = 1;
    if (sys_futex_wake((const void *)&gate, 1000) < 0) fail(N, "wake all", 0);
    for (long i = 0; i < n; i++) {
        uint32_t v;
        if (sys_thread_join(tid[i], &v, 0) != tid[i] || v != 5) fail(N, "limit join", i);
    }
    /* the records are free again */
    long t = thread_start(quick, (void *)1, st, SMALL, 0, 0, 0);
    if (t <= 0 || sys_thread_join(t, 0, 0) != t) fail(N, "create after the limit", t);
    sys_munmap((uint64_t)(uintptr_t)st, MAX * SMALL);
    print("c2o: user: thrtest: 64 threads, then EAGAIN\n");
}

static int side_exit(void *arg) {
    (void)arg;
    sys_sleep_ms(30);
    sys_exit(42);
}

static int side_last(void *arg) {
    (void)arg;
    sys_sleep_ms(50);
    sys_thread_exit(7);
}

static int side_fault(void *arg) {
    (void)arg;
    sys_sleep_ms(20);
    return *(volatile int *)8;
}

static int spinner(void *arg) {
    (void)arg;
    for (;;) sys_yield();
}

static const char *after_argv[] = { "thrtest", "after", 0 };

static int side_exec(void *arg) {
    (void)arg;
    sys_sleep_ms(20);
    long r = execv("/bin/thrtest", after_argv);
    fail(N, "exec from a side thread", r);
}

static volatile uint32_t go;
static int racer_exit(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&go, __ATOMIC_ACQUIRE)) {}
    sys_thread_exit(7);
}

static int blocker(void *arg) {
    long kind = (long)arg;
    static volatile uint32_t never;
    int32_t fds[2];
    if (kind == 0) for (;;) sys_futex_wait((const void *)&never, 0, 4, C2O_FUTEX_FOREVER);
    if (kind == 1) for (;;) sys_sleep_ms(3600 * 1000);
    if (kind == 2 && !sys_pipe(fds)) {
        char c;
        for (;;) sys_read(fds[0], &c, 1);   /* its own write end stays open: blocks for good */
    }
    if (kind == 3) {
        char line[64];
        for (;;) sys_read(0, line, sizeof line);   /* the console: nobody types */
    }
    for (;;) sys_thread_join(sys_getpid(), 0, 0);   /* the main thread never ends */
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    uint8_t *st = stacks(8, STK);
    if (is(mode, "side-exit")) {
        thread_start(side_exit, 0, st, STK, 0, 0, 0);
        for (;;) sys_sleep_ms(1000);
    }
    if (is(mode, "last")) {
        thread_start(side_last, 0, st, STK, 0, 0, 0);
        sys_thread_exit(0);
    }
    if (is(mode, "fault")) {
        thread_start(side_fault, 0, st, STK, 0, 0, 0);
        for (;;) sys_sleep_ms(1000);
    }
    if (is(mode, "exec")) {
        for (long i = 0; i < 4; i++) thread_start(spinner, 0, st + i * STK, STK, 0, 0, 0);
        sys_sleep_ms(10);
        long r = execv("/bin/thrtest", after_argv);
        fail(N, "exec with threads", r);
    }
    if (is(mode, "exec-side")) {
        thread_start(spinner, 0, st, STK, 0, 0, 0);
        thread_start(side_exec, 0, st + STK, STK, 0, 0, 0);
        for (;;) sys_sleep_ms(1000);
    }
    if (is(mode, "after")) {
        if (sys_gettid() != sys_getpid()) fail(N, "tid after exec", sys_gettid());
        long t = thread_start(quick, (void *)9, st, STK, 0, 0, 0);
        uint32_t v;
        if (t <= 0 || sys_thread_join(t, &v, 0) != t || v != 9) fail(N, "threads after exec", t);
        return 33;
    }
    if (is(mode, "exit-race")) {
        for (long i = 0; i < 8; i++) thread_start(racer_exit, 0, st + i * STK, STK, 0, 0, 0);
        sys_sleep_ms(5);
        __atomic_store_n(&go, 1, __ATOMIC_RELEASE);
        sys_thread_exit(7);
    }
    if (is(mode, "block")) {
        for (long i = 0; i < 5; i++) thread_start(blocker, (void *)i, st + i * STK, STK, 0, 0, 0);
        print("c2o: user: thrtest: blocked\n");
        print_flush();
        blocker((void *)0);
    }
    basics();
    limit();
    print("c2o: user: thrtest ok\n");
    return 0;
}
