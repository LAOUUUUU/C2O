/* K9: threads racing each other and being ended from outside. Our own
 * code.
 *   k9stress [rounds]   runs children, 4 at a time; some are killed at random moments
 *   k9stress child S    7 busy threads (memory, futex ping-pong, pipes, signals, thread
 *                       churn, reads into memory another thread unmaps), then exit(0)
 *                       with all of them still running */
#include "c2o.h"

#define N "k9stress"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)

static uint64_t rng;
static uint64_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static int is(const char *a, const char *b) { return !strcmp(a, b); }

/* ---- the child's threads ---- */
static volatile uint32_t pp;          /* futex ping-pong */
static int32_t pfd[2];
static volatile uint64_t shared_buf;  /* a page that comes and goes */
static volatile long sig_hits;

static int mem(void *arg) {
    (void)arg;
    for (;;) {
        long a = sys_mmap(0, 16 * 4096, RW, C2O_MAP_ANON, -1, 0);
        if (a < 0) return 1;
        for (int i = 0; i < 16; i++) *(volatile uint64_t *)(uintptr_t)(a + i * 4096) = (uint64_t)i;
        sys_mprotect((uint64_t)a, 4096, C2O_PROT_READ);
        if (sys_munmap((uint64_t)a, 16 * 4096)) return 2;
    }
}

static int ping(void *arg) {
    uint32_t me = (uint32_t)(long)arg;
    for (;;) {
        while (__atomic_load_n(&pp, __ATOMIC_ACQUIRE) != me)
            sys_futex_wait((const void *)&pp, 1 - me, 4, 5000000ull);   /* 5 ms: the other may be gone */
        __atomic_store_n(&pp, 1 - me, __ATOMIC_RELEASE);
        sys_futex_wake((const void *)&pp, 1);
    }
}

static int piper(void *arg) {
    char buf[256];
    if ((long)arg) {
        for (;;) sys_read(pfd[0], buf, sizeof buf);
    }
    memset(buf, 'p', sizeof buf);
    for (;;) sys_write(pfd[1], buf, (size_t)(rnd() % sizeof buf) + 1);
}

static void hit(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    (void)sig; (void)si; (void)uc;
    sig_hits++;
}

static int signaller(void *arg) {
    long target = (long)arg;
    for (;;) {
        sys_tkill(target, C2O_SIGUSR1);
        sys_kill(sys_getpid(), C2O_SIGUSR2);
        sys_yield();
    }
}

static int quick(void *arg) { return (int)(long)arg; }

static int churn(void *arg) {
    uint8_t *st = arg;
    for (;;) {
        long t = thread_start(quick, (void *)1, st, STK, 0, 0, (rnd() & 1) ? C2O_THREAD_DETACHED : 0);
        if (t > 0 && !(rnd() & 1)) sys_thread_join(t, 0, 0);
        else if (t > 0) sys_thread_join(t, 0, C2O_JOIN_DETACH);
        sys_sleep_ms(1);
    }
}

/* Reads from the pipe into a page another thread maps and unmaps. */
static int racer(void *arg) {
    (void)arg;
    for (;;) {
        long a = sys_mmap(0x6000000000ull, 4096, RW, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0);
        if (a > 0) shared_buf = (uint64_t)a;
        sys_yield();
        sys_munmap(0x6000000000ull, 4096);
    }
}

static int reader(void *arg) {
    (void)arg;
    for (;;) {
        long r = sys_read(pfd[0], (void *)0x6000000000ull, 64);   /* EFAULT or bytes: never a kernel fault */
        (void)r;
        sys_yield();
    }
}

static int child(long seed) {
    rng = (uint64_t)seed * 0x9e3779b97f4a7c15ull + 1;
    long sr = sys_mmap(0, 10 * STK, RW, C2O_MAP_ANON, -1, 0);
    if (sr < 0) return 10;
    uint8_t *st = (uint8_t *)sr;
    if (sys_pipe(pfd)) return 11;
    if (set_handler(C2O_SIGUSR1, hit, 0, 0) || set_handler(C2O_SIGUSR2, hit, 0, 0)) return 12;
    int (*fns[])(void *) = { mem, ping, ping, piper, piper, churn, racer, reader };
    void *args[] = { 0, (void *)0, (void *)1, (void *)0, (void *)1, st + 9 * STK, 0, 0 };
    long ids[8];
    for (int i = 0; i < 8; i++)
        if ((ids[i] = thread_start(fns[i], args[i], st + i * STK, STK, 0, 0, 0)) <= 0) return 13;
    long s = thread_start(signaller, (void *)ids[0], st + 8 * STK, STK, 0, 0, 0);
    if (s <= 0) return 14;
    sys_sleep_ms(50 + (long)(rnd() % 150));
    return 0;   /* exit with every thread busy */
}

int main(int argc, char **argv) {
    if (argc > 2 && is(argv[1], "child")) return child(arg_num(argc - 1, argv + 1));
    long rounds = argc > 1 ? arg_num(argc, argv) : 24;
    rng = 12345;
    enum { PAR = 4 };
    long pids[PAR] = { 0 }, started = 0, done = 0, killed = 0;
    while (done < rounds) {
        for (int k = 0; k < PAR; k++) {
            if (!pids[k] && started < rounds) {
                char num[24], args[48];
                long v = started, n = 0;
                char tmp[24];
                do tmp[n++] = (char)('0' + v % 10); while ((v /= 10));
                for (long i = 0; i < n; i++) num[i] = tmp[n - 1 - i];
                num[n] = 0;
                memcpy(args, "k9stress\0child\0", 15);
                memcpy(args + 15, num, (size_t)n + 1);
                pids[k] = sys_spawn(P("/bin/k9stress"), args, 15 + (size_t)n + 1);
                if (pids[k] <= 0) fail(N, "spawn", pids[k]);
                started++;
            }
        }
        sys_sleep_ms((long)(rnd() % 60));
        int k = (int)(rnd() % PAR);
        if (pids[k] && rnd() % 3 == 0) {
            sys_kill(pids[k], rnd() & 1 ? C2O_SIGKILL : C2O_SIGTERM);
            killed++;
        }
        for (int j = 0; j < PAR; j++) {
            if (!pids[j]) continue;
            int st;
            long r = sys_wait(pids[j], &st, C2O_WNOHANG);
            if (r == 0) continue;
            if (r != pids[j]) fail(N, "wait", r);
            if (st != 0 && st != C2O_STATUS_SIGNAL(C2O_SIGKILL) && st != C2O_STATUS_SIGNAL(C2O_SIGTERM))
                fail(N, "child status", st);
            pids[j] = 0;
            done++;
        }
    }
    print("c2o: user: k9stress: ");
    print_num(rounds);
    print(" children with 9 racing threads each, ");
    print_num(killed);
    print(" kills sent\n");
    print("c2o: user: k9stress ok\n");
    return 0;
}
