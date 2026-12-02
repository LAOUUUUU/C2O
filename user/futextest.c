/* K9: waits on user addresses. Our own code. A mutex and a condition
 * variable are built on futex_wait/futex_wake and hammered by 8 threads;
 * every count must come out exact. */
#include "c2o.h"

#define N "futextest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)
#define MS 1000000ull

/* A three-state mutex: 0 free, 1 taken, 2 taken with waiters. */
static void lock(volatile uint32_t *m) {
    uint32_t c = 0;
    if (__atomic_compare_exchange_n(m, &c, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    if (c != 2) c = __atomic_exchange_n(m, 2, __ATOMIC_ACQUIRE);
    while (c != 0) {
        sys_futex_wait((const void *)m, 2, 4, C2O_FUTEX_FOREVER);
        c = __atomic_exchange_n(m, 2, __ATOMIC_ACQUIRE);
    }
}

static void unlock(volatile uint32_t *m) {
    if (__atomic_exchange_n(m, 0, __ATOMIC_RELEASE) == 2) sys_futex_wake((const void *)m, 1);
}

/* A condition variable: a sequence number to wait on. */
static void cond_wait(volatile uint32_t *cv, volatile uint32_t *m) {
    uint32_t seq = __atomic_load_n(cv, __ATOMIC_ACQUIRE);
    unlock(m);
    sys_futex_wait((const void *)cv, seq, 4, C2O_FUTEX_FOREVER);
    lock(m);
}

static void cond_broadcast(volatile uint32_t *cv) {
    __atomic_add_fetch(cv, 1, __ATOMIC_RELEASE);
    sys_futex_wake((const void *)cv, 1000);
}

enum { NT = 8, ROUNDS = 5000 };
static volatile uint32_t mtx, cv;
static volatile long counter;
static volatile long turn;           /* threads take turns in order through the condition variable */
static long turns_seen[NT];

static int hammer(void *arg) {
    long id = (long)arg;
    for (int i = 0; i < ROUNDS; i++) {
        lock(&mtx);
        long c = counter;
        if (i % 64 == 0) sys_yield();   /* hold the lock across a switch now and then */
        counter = c + 1;
        unlock(&mtx);
    }
    /* turns: thread id goes when turn % NT == id, 20 times */
    for (int k = 0; k < 20; k++) {
        lock(&mtx);
        while (turn % NT != id) cond_wait(&cv, &mtx);
        turns_seen[id]++;
        turn++;
        cond_broadcast(&cv);
        unlock(&mtx);
    }
    return 0;
}

static volatile uint32_t flag;

static int wake_later(void *arg) {
    (void)arg;
    sys_sleep_ms(30);
    flag = 1;
    return (int)sys_futex_wake((const void *)&flag, 1);
}

int main(void) {
    long r;
    /* the value differs: no sleep */
    volatile uint64_t word = 0x1122334455667788ull;
    if ((r = sys_futex_wait((const void *)&word, 0, 8, C2O_FUTEX_FOREVER)) != C2O_EAGAIN) fail(N, "differs", r);
    if ((r = sys_futex_wait((const void *)&word, 0x1122334455667788ull, 8, 0)) != C2O_ETIMEDOUT) fail(N, "no sleep", r);
    /* sizes compare only their bytes */
    if ((r = sys_futex_wait((const void *)&word, 0x88, 1, 0)) != C2O_ETIMEDOUT) fail(N, "size 1", r);
    if ((r = sys_futex_wait((const void *)&word, 0xff88, 1, 0)) != C2O_ETIMEDOUT) fail(N, "size 1 masks", r);
    if ((r = sys_futex_wait((const void *)&word, 0x7788, 2, 0)) != C2O_ETIMEDOUT) fail(N, "size 2", r);
    if ((r = sys_futex_wait((const void *)&word, 0x55667788, 4, 0)) != C2O_ETIMEDOUT) fail(N, "size 4", r);
    if ((r = sys_futex_wait((const void *)&word, 0x55667789, 4, 0)) != C2O_EAGAIN) fail(N, "size 4 differs", r);
    /* bad arguments */
    if ((r = sys_futex_wait((const char *)&word + 1, 0, 4, 0)) != C2O_EINVAL) fail(N, "misaligned", r);
    if ((r = sys_futex_wait((const void *)&word, 0, 3, 0)) != C2O_EINVAL) fail(N, "size 3", r);
    if ((r = sys_futex_wait((const void *)&word, 0, 16, 0)) != C2O_EINVAL) fail(N, "size 16", r);
    if ((r = sys_futex_wait((const void *)0x500000000ull, 0, 4, 0)) != C2O_EFAULT) fail(N, "a hole", r);
    if ((r = sys_futex_wait((const void *)0xffff000040200000ull, 0, 4, 0)) != C2O_EINVAL) fail(N, "kernel", r);
    if ((r = sys_futex_wake((const void *)&word, -1)) != C2O_EINVAL) fail(N, "wake -1", r);
    if ((r = sys_futex_wake((const void *)&word, 5)) != 0) fail(N, "wake nobody", r);
    /* a timeout: 50 ms, give or take a tick */
    volatile uint32_t z = 0;
    long t0 = sys_clock_ms();
    if ((r = sys_futex_wait((const void *)&z, 0, 4, 50 * MS)) != C2O_ETIMEDOUT) fail(N, "timeout", r);
    long took = sys_clock_ms() - t0;
    if (took < 40 || took > 1000) fail(N, "timeout length", took);
    print("c2o: user: futextest: compare, sizes, timeouts ok\n");

    long sr = sys_mmap(0, (NT + 1) * STK, RW, C2O_MAP_ANON, -1, 0);
    if (sr < 0) fail(N, "mmap", sr);
    uint8_t *st = (uint8_t *)sr;
    /* a wake from another thread ends a long wait, and counts */
    long t = thread_start(wake_later, 0, st + NT * STK, STK, 0, 0, 0);
    t0 = sys_clock_ms();
    while (!flag) sys_futex_wait((const void *)&flag, 0, 4, 10000 * MS);
    if (sys_clock_ms() - t0 > 5000) fail(N, "woken late", sys_clock_ms() - t0);
    uint32_t woke;
    if (sys_thread_join(t, &woke, 0) != t || woke > 1) fail(N, "wake count", (long)woke);
    /* mutex and condition variable */
    long tid[NT];
    for (long i = 0; i < NT; i++)
        if ((tid[i] = thread_start(hammer, (void *)i, st + i * STK, STK, 0, 0, 0)) <= 0) fail(N, "create", tid[i]);
    for (long i = 0; i < NT; i++)
        if (sys_thread_join(tid[i], 0, 0) != tid[i]) fail(N, "join", i);
    if (counter != NT * ROUNDS) fail(N, "mutex count", counter);
    if (turn != NT * 20) fail(N, "turns", turn);
    for (long i = 0; i < NT; i++) if (turns_seen[i] != 20) fail(N, "turns each", i);
    print("c2o: user: futextest: a mutex and a condition variable over 8 threads ok\n");
    print("c2o: user: futextest ok\n");
    return 0;
}
