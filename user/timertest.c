/* K11b: timer descriptors. Our own code. */
#include "c2o.h"

#define N "timertest"
static int strict;   /* argv[1] "strict": timing limits fail the test */
#define MS 1000000ull
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)

static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }

static uint64_t expiries(long fd) {
    uint64_t n = 0;
    long r = sys_read((int)fd, &n, sizeof n);
    if (r != 8) fail(N, "read", r);
    return n;
}

static int later(void *arg) {
    sys_sleep_ms(20);
    return (int)sys_timer_set((long)arg, 0, 0, C2O_TIMER_REL);   /* due now */
}

int main(int argc, char **argv) {
    strict = argc > 1 && !strcmp(argv[1], "strict");
    long r, fd = sys_timer_create(0);
    if (fd < 3) fail(N, "create", fd);
    uint64_t n = 0, t0;
    struct c2o_stat st;
    if (sys_fstat(fd, &st) || st.type != C2O_T_TIMER || !st.ino) fail(N, "fstat", st.type);
    if ((r = sys_timer_create(1)) != C2O_EINVAL) fail(N, "unknown create flag", r);
    if ((r = sys_timer_set(fd, 0, 0, 2)) != C2O_EINVAL) fail(N, "unknown set flag", r);
    if ((r = sys_timer_set(fd, 0, C2O_TIMER_PERIOD_MIN - 1, 0)) != C2O_EINVAL) fail(N, "period too short", r);
    if ((r = sys_timer_set(1, 0, 0, 0)) != C2O_EINVAL) fail(N, "set the console", r);
    if ((r = sys_timer_set(200, 0, 0, 0)) != C2O_EBADF) fail(N, "set a closed fd", r);
    if ((r = sys_read((int)fd, &n, 7)) != C2O_EINVAL) fail(N, "short read", r);
    if ((r = sys_write((int)fd, &n, 8)) >= 0) fail(N, "write", r);

    /* once, relative and absolute: never early */
    t0 = now();
    if ((r = sys_timer_set(fd, 5 * MS, 0, C2O_TIMER_REL))) fail(N, "set", r);
    if (expiries(fd) != 1) fail(N, "one expiry", 0);
    if (now() - t0 < 5 * MS) fail(N, "relative: early", (long)(now() - t0));
    t0 = now() + 3 * MS;
    sys_timer_set(fd, t0, 0, 0);
    expiries(fd);
    if (now() < t0) fail(N, "absolute: early", (long)(t0 - now()));
    if ((r = sys_timer_set(fd, 0, 0, 0))) fail(N, "set in the past", r);
    if (expiries(fd) != 1) fail(N, "past: due at once", 0);
    t0 = now();
    for (int i = 0; i < 20; i++) {
        sys_timer_set(fd, MS, 0, C2O_TIMER_REL);
        expiries(fd);
    }
    if (now() - t0 > 120 * MS) {
        if (strict) fail(N, "20 timers of 1 ms waited for the tick", (long)((now() - t0) / MS));
        print("c2o: user: timertest: timing not checked here: 20 timers of 1 ms took ms ");
        print_num((long)((now() - t0) / MS));
        print("\n");
    }
    print("c2o: user: timertest: once, relative and absolute ok\n");

    /* periodic: missed expiries are counted, the grid doesn't drift */
    t0 = now();
    sys_timer_set(fd, 2 * MS, 2 * MS, C2O_TIMER_REL);
    sys_sleep_ms(21);
    n = expiries(fd);
    if (n < 9) fail(N, "missed expiries", (long)n);
    for (int i = 0; i < 20; i++) n += expiries(fd);
    uint64_t span = now() - t0;
    if (span < n * 2 * MS) fail(N, "more expiries than time", (long)n);
    if (n < 20) fail(N, "expiries", (long)n);
    print("c2o: user: timertest: periodic ok\n");

    /* a bad buffer takes nothing */
    sys_timer_set(fd, 0, 0, 0);
    if ((r = sys_read((int)fd, (void *)8, 8)) != C2O_EFAULT) fail(N, "bad buffer", r);
    if (expiries(fd) != 1) fail(N, "the expiry was kept", 0);

    /* set from another thread wakes a blocked reader; disarmed never fires */
    long a = sys_mmap(0, STK, RW, C2O_MAP_ANON, -1, 0);
    if (a <= 0) fail(N, "stack", a);
    sys_timer_set(fd, C2O_TIMER_NEVER, 0, 0);
    long t = thread_start(later, (void *)fd, (void *)a, STK, 0, 0, 0);
    if (t <= 0) fail(N, "thread", t);
    if (expiries(fd) != 1) fail(N, "woken by set", 0);
    uint32_t v = 9;
    if (sys_thread_join(t, &v, 0) != t || v) fail(N, "the other thread's set", v);
    print("c2o: user: timertest: set wakes a reader, disarm ok\n");

    /* the per-process limit; closing gives the place back */
    long f[C2O_TIMER_PROC];
    for (int i = 1; i < C2O_TIMER_PROC; i++)
        if ((f[i] = sys_timer_create(0)) < 0) fail(N, "create up to the limit", f[i]);
    if ((r = sys_timer_create(0)) != C2O_EAGAIN) fail(N, "over the limit", r);
    sys_timer_set(f[1], 50 * MS, 0, C2O_TIMER_REL);
    sys_close(f[1]);                                     /* closed while armed */
    if ((f[1] = sys_timer_create(0)) < 0) fail(N, "create after a close", f[1]);
    for (int i = 2; i < C2O_TIMER_PROC; i++) sys_timer_set(f[i], (uint64_t)(i % 7) * MS, 0, C2O_TIMER_REL);
    for (int i = 2; i < C2O_TIMER_PROC; i++)
        if (expiries(f[i]) != 1) fail(N, "each of many", i);
    sys_timer_set(f[2], 1, C2O_TIMER_PERIOD_MIN, C2O_TIMER_REL);   /* left running: exit closes it */
    print("c2o: user: timertest: limits, close while armed, many at once ok\n");
    return 0;
}
