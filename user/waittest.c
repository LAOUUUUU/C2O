/* K11b: wait_many. Our own code.
 *   waittest        every check below
 *   waittest nap N  child: sleep N ms, exit with 7
 *   waittest devices  the console and /dev/input/0, typed at by the harness */
#include "c2o.h"

#define N "waittest"
#define MS 1000000ull
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)
#define NEVER (~0ull)
#define OK(s) print("c2o: user: waittest: " s "\n")

static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }

static struct c2o_wait on_fd(long fd, uint32_t want) {
    struct c2o_wait w = { C2O_WAIT_FD, want, (uint64_t)fd, 0, 0, 99 };
    return w;
}

static char *stack(int i) {
    static long a;
    if (!a && (a = sys_mmap(0, 16 * STK, RW, C2O_MAP_ANON, -1, 0)) <= 0) fail(N, "stacks", a);
    return (char *)a + i * STK;
}

static long start(int (*fn)(void *), void *arg, int i) {
    long t = thread_start(fn, arg, stack(i), STK, 0, 0, 0);
    if (t <= 0) fail(N, "thread", t);
    return t;
}

static void join(long t) {
    uint32_t v = 99;
    if (sys_thread_join(t, &v, 0) != t || v) fail(N, "a thread failed", v);
}

static void basics(void) {
    int32_t p[2];
    long r;
    if ((r = sys_pipe(p))) fail(N, "pipe", r);
    struct c2o_wait w[3] = { on_fd(p[0], C2O_WAIT_READ), on_fd(p[1], C2O_WAIT_WRITE), on_fd(1, C2O_WAIT_WRITE) };
    if ((r = sys_wait_many(w, 1, 0, 0)) != 0 || w[0].got) fail(N, "an empty pipe isn't readable", r);
    if ((r = sys_wait_many(w, 3, NEVER, 0)) != 2) fail(N, "two of three", r);
    if (w[0].got || w[1].got != C2O_WAIT_WRITE || w[2].got != C2O_WAIT_WRITE) fail(N, "which two", w[1].got);
    uint64_t t0 = now();
    if ((r = sys_wait_many(w, 1, t0 + 5 * MS, 0)) != 0) fail(N, "deadline", r);
    if (now() < t0 + 5 * MS) fail(N, "deadline: early", 0);
    t0 = now();
    if ((r = sys_wait_many(w, 1, 1, 0)) != 0 || now() - t0 > 500 * MS) fail(N, "a deadline long gone", r);
    t0 = now();
    if ((r = sys_wait_many(0, 0, t0 + 3 * MS, 0)) != 0 || now() < t0 + 3 * MS) fail(N, "no items: a sleep", r);
    sys_write(p[1], "x", 1);
    for (int i = 0; i < 2; i++)   /* state, not edges: still ready */
        if ((r = sys_wait_many(w, 1, NEVER, 0)) != 1 || w[0].got != C2O_WAIT_READ) fail(N, "readable", r);
    /* the same fd twice, wanting different things */
    struct c2o_wait d[2] = { on_fd(p[0], C2O_WAIT_READ), on_fd(p[0], 0) };
    if ((r = sys_wait_many(d, 2, 0, 0)) != 1 || !d[0].got || d[1].got) fail(N, "the same fd twice", r);
    /* a full pipe isn't writable, until read */
    static char big[C2O_PIPE_SIZE];
    sys_write(p[1], big, C2O_PIPE_SIZE - 1);
    if ((r = sys_wait_many(&w[1], 1, 0, 0)) != 0) fail(N, "a full pipe", r);
    if (sys_read(p[0], big, C2O_PIPE_ATOMIC) != C2O_PIPE_ATOMIC) fail(N, "drain", 0);
    if ((r = sys_wait_many(&w[1], 1, 0, 0)) != 1) fail(N, "room again", r);
    /* the other end closed: told without asking */
    sys_close(p[1]);
    struct c2o_wait h = on_fd(p[0], 0);
    if ((r = sys_wait_many(&h, 1, NEVER, 0)) != 1 || h.got != C2O_WAIT_HUP) fail(N, "hang-up", h.got);
    sys_close(p[0]);
    if (sys_pipe(p)) fail(N, "pipe", 0);
    sys_close(p[0]);
    h = on_fd(p[1], 0);
    if ((r = sys_wait_many(&h, 1, NEVER, 0)) != 1 || h.got != C2O_WAIT_HUP) fail(N, "no readers", h.got);
    sys_close(p[1]);
    /* a file is always ready */
    long f = sys_open("/bin/hello", 10, C2O_O_READ);
    w[0] = on_fd(f, C2O_WAIT_READ);
    if ((r = sys_wait_many(w, 1, NEVER, 0)) != 1) fail(N, "a file", r);
    sys_close(f);
    /* a timer */
    f = sys_timer_create(0);
    sys_timer_set(f, 4 * MS, 0, C2O_TIMER_REL);
    w[0] = on_fd(f, C2O_WAIT_READ);
    if ((r = sys_wait_many(w, 1, 0, 0)) != 0) fail(N, "timer: not yet", r);
    if ((r = sys_wait_many(w, 1, NEVER, 0)) != 1 || w[0].got != C2O_WAIT_READ) fail(N, "timer", r);
    sys_close(f);
    OK("pipes, files, timers, deadlines ok");
}

static void refusals(void) {
    long r;
    static struct c2o_wait many[C2O_WAIT_MAX + 1];
    struct c2o_wait w = on_fd(1, C2O_WAIT_WRITE);
    if ((r = sys_wait_many(many, C2O_WAIT_MAX + 1, 0, 0)) != C2O_EINVAL) fail(N, "too many", r);
    if ((r = sys_wait_many(&w, 1, 0, 1)) != C2O_EINVAL) fail(N, "unknown flag", r);
    if ((r = sys_wait_many((void *)8, 1, 0, 0)) != C2O_EFAULT) fail(N, "bad items", r);
    if ((r = sys_wait_many((const void *)"0123456789012345678901234567890123456789", 1, 0, 0)) != C2O_EFAULT)
        fail(N, "read-only items", r);
    w = on_fd(200, C2O_WAIT_READ);
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EBADF) fail(N, "a closed fd", r);
    w = on_fd(1, 0x80);
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EINVAL) fail(N, "unknown event", r);
    w.kind = 77;
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EINVAL) fail(N, "unknown kind", r);
    long s = sys_shm_create(4096, 0);
    w = on_fd(s, C2O_WAIT_READ);
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EINVAL) fail(N, "shared memory can't be waited on", r);
    sys_close(s);
    w = (struct c2o_wait){ C2O_WAIT_FUTEX, 0, 8, 0, 4, 0 };
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EFAULT) fail(N, "futex: bad address", r);
    w.size = 3;
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_EINVAL) fail(N, "futex: bad size", r);
    w = (struct c2o_wait){ C2O_WAIT_CHILD, 0, (uint64_t)-1, 0, 0, 0 };
    if ((r = sys_wait_many(&w, 1, 0, 0)) != C2O_ECHILD) fail(N, "no children", r);
    /* many items, all valid */
    for (int i = 0; i < C2O_WAIT_MAX; i++) many[i] = on_fd(1, C2O_WAIT_WRITE);
    if ((r = sys_wait_many(many, C2O_WAIT_MAX, 0, 0)) != C2O_WAIT_MAX) fail(N, "64 ready items", r);
    OK("refusals ok");
}

static uint32_t word, gate;

static int sleeper(void *arg) {
    (void)arg;
    __atomic_add_fetch(&gate, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&word, __ATOMIC_SEQ_CST) == 5) sys_futex_wait(&word, 5, 4, C2O_FUTEX_FOREVER);
    return 0;
}

static int watcher(void *arg) {
    (void)arg;
    struct c2o_wait w = { C2O_WAIT_FUTEX, C2O_WAIT_READ, (uint64_t)(uintptr_t)&word, 5, 4, 0 };
    __atomic_add_fetch(&gate, 1, __ATOMIC_SEQ_CST);
    long r = sys_wait_many(&w, 1, NEVER, 0);
    return r == 1 && w.got == C2O_WAIT_READ && __atomic_load_n(&word, __ATOMIC_SEQ_CST) != 5 ? 0 : 1;
}

static void futexes(void) {
    word = 5;
    long a = start(watcher, 0, 0), b = start(sleeper, 0, 1);
    while (__atomic_load_n(&gate, __ATOMIC_SEQ_CST) != 2) sys_yield();
    sys_sleep_ms(10);
    /* a wake while the value still holds: the watcher stays asleep, and
     * it isn't counted: one real sleeper, one wake. */
    long r = sys_futex_wake(&word, 1);
    if (r != 1) fail(N, "futex_wake counts sleepers, not watchers", r);
    sys_sleep_ms(5);
    __atomic_store_n(&word, 6, __ATOMIC_SEQ_CST);
    sys_futex_wake(&word, 10);
    join(a);
    join(b);
    OK("futex items ok");
}

static void children(void) {
    static const char args[] = "waittest\0nap\0" "20";
    long pid = sys_spawn("/bin/waittest", 13, args, sizeof args);
    if (pid <= 0) fail(N, "spawn", pid);
    struct c2o_wait w = { C2O_WAIT_CHILD, C2O_WAIT_READ, (uint64_t)pid, 0, 0, 0 };
    long r = sys_wait_many(&w, 1, 0, 0);
    if (r != 0) fail(N, "a running child", r);
    if ((r = sys_wait_many(&w, 1, NEVER, 0)) != 1 || w.got != C2O_WAIT_READ) fail(N, "the child ended", r);
    w.id = (uint64_t)-1;
    if ((r = sys_wait_many(&w, 1, 0, 0)) != 1) fail(N, "any child", r);
    int st = 0;
    if ((r = sys_wait(pid, &st, C2O_WNOHANG)) != pid || st != 7) fail(N, "still there to be waited for", r);
    OK("children ok");
}

/* Two threads bat a byte through two pipes, each sleeping only in
 * wait_many on several things: a lost wakeup ends in the deadline. */
static int32_t ping[2], pong[2];
#define ROUNDS 3000

static long bat(long rd, long wr, int first) {
    char c = 1;
    if (first && sys_write((int)wr, &c, 1) != 1) return 1;
    for (int i = 0; i < ROUNDS; i++) {
        struct c2o_wait w[2] = { on_fd(rd, C2O_WAIT_READ),
                                 { C2O_WAIT_FUTEX, C2O_WAIT_READ, (uint64_t)(uintptr_t)&gate, gate, 4, 0 } };
        long r = sys_wait_many(w, 2, now() + 10000 * MS, 0);
        if (r != 1 || w[0].got != C2O_WAIT_READ) return 2;
        if (sys_read((int)rd, &c, 1) != 1) return 3;
        if ((!first || i + 1 < ROUNDS) && sys_write((int)wr, &c, 1) != 1) return 4;
    }
    return 0;
}

static int other(void *arg) {
    (void)arg;
    return (int)bat(ping[0], pong[1], 0);
}

static void races(void) {
    if (sys_pipe(ping) || sys_pipe(pong)) fail(N, "pipes", 0);
    long t = start(other, 0, 0);
    long r = bat(pong[0], ping[1], 1);
    if (r) fail(N, "ping-pong", r);
    join(t);
    OK("3000 rounds, no wakeup lost");
}

static int closer(void *arg) {
    sys_sleep_ms(10);
    return sys_close((long)arg) ? 1 : 0;
}

static int poker(void *arg) {
    sys_sleep_ms(30);
    return sys_write((int)(long)arg, "x", 1) == 1 ? 0 : 1;
}

/* An fd closed (by another thread) during the wait: the wait goes on. */
static void close_during(void) {
    int32_t p[2];
    if (sys_pipe(p)) fail(N, "pipe", 0);
    long a = start(closer, (void *)(long)p[0], 0), b = start(poker, (void *)(long)p[1], 1);
    struct c2o_wait w = on_fd(p[0], C2O_WAIT_READ);
    long r = sys_wait_many(&w, 1, now() + 5000 * MS, 0);
    if (r != 1 || w.got != C2O_WAIT_READ) fail(N, "closed during the wait", r);
    join(a);
    join(b);
    sys_close(p[1]);
    OK("close during a wait ok");
}

/* Classes: refusals, and a wake while urgent is as good as any. */
static void classes(void) {
    long r;
    if ((r = sys_thread_class(1, 0)) != C2O_EINVAL) fail(N, "another thread's class", r);
    if ((r = sys_thread_class(0, 2)) != C2O_EINVAL) fail(N, "unknown class", r);
    if ((r = sys_thread_class(0, C2O_CLASS_URGENT)) != C2O_CLASS_NORMAL) fail(N, "was normal", r);
    if ((r = sys_thread_class(0, C2O_CLASS_URGENT)) != C2O_CLASS_URGENT) fail(N, "was urgent", r);
    races();
    if ((r = sys_thread_class(0, C2O_CLASS_NORMAL)) != C2O_CLASS_URGENT) fail(N, "back to normal", r);
    OK("classes ok");
}

/* The prompt comes from another thread once this one is blocked in the
 * wait, so the harness's typing can't be there before it. */
static int prompt(void *arg) {
    sys_sleep_ms(50);
    print((const char *)arg);
    print_flush();
    return 0;
}

/* Wait on the console and an owned keyboard together; each of them in turn
 * is the one that becomes ready. Before anything came: not ready. */
static int devices(void) {
    long r, in = sys_open("/dev/input/0", 12, C2O_O_READ | C2O_O_WRITE);
    if (in < 0) fail(N, "open /dev/input/0", in);
    struct c2o_wait w[2] = { on_fd(0, C2O_WAIT_READ | C2O_WAIT_WRITE), on_fd(in, C2O_WAIT_READ) };
    if ((r = sys_wait_many(w, 2, 0, 0)) != 1 || w[0].got != C2O_WAIT_WRITE || w[1].got) fail(N, "nothing came yet", r);
    w[0].want = C2O_WAIT_READ;
    long t = start(prompt, "c2o: user: waittest: type a line\n", 0);
    if ((r = sys_wait_many(w, 1, NEVER, 0)) != 1 || w[0].got != C2O_WAIT_READ) fail(N, "the console", r);   /* alone: only its own wake counts */
    char b[16];
    if ((r = sys_read(0, b, sizeof b)) != 3 || memcmp(b, "hi\n", 3)) fail(N, "the line", r);
    join(t);
    t = start(prompt, "c2o: user: waittest: press a key\n", 0);
    if ((r = sys_wait_many(w, 2, NEVER, 0)) != 1 || w[0].got || w[1].got != C2O_WAIT_READ) fail(N, "the keyboard", r);
    struct c2o_input_event ev[8];
    if ((r = sys_read((int)in, ev, sizeof ev)) < (long)sizeof ev[0] || ev[0].type != C2O_INPUT_KEY) fail(N, "the event", r);
    join(t);
    OK("console and input items ok");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2) return devices();
    if (argc == 3) {
        sys_sleep_ms(20);
        return 7;
    }
    (void)argv;
    basics();
    refusals();
    futexes();
    children();
    races();
    classes();
    close_during();
    /* left blocked in a wait when the process ends */
    gate = 0;
    word = 5;
    start(watcher, 0, 0);
    while (!__atomic_load_n(&gate, __ATOMIC_SEQ_CST)) sys_yield();
    sys_sleep_ms(5);
    sys_exit(0);
}
