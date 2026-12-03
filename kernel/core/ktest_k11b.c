/* K11b boot tests (c2o.test=...). Our own code. "deadlines": sleeps end
 * between ticks, many sleepers at once cost one interrupt each rather than
 * one per CPU, and an idle machine takes only its ticks. */
#include "chan.h"
#include "kernel.h"
#include "ktest.h"
#include "percpu.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"
#include "timer.h"

/* Timing limits are checked only with c2o.timing=strict (runs under
 * Apple's hypervisor, and the mutation checks): an emulated CPU on a busy
 * machine misses them without any fault of the kernel's. Results that are
 * wrong whatever the load (woke early, too many interrupts) always fail. */
static int strict;
void ktest_k11b_strict(void) { strict = 1; }
static void slow(const char *what, unsigned long v) {
    if (strict) panic("%s (%lu)", what, v);
    kprintf("c2o: test: timing not checked here: %s (%lu)\n", what, v);
}

static uint64_t us_now(void) { return counter_now() * 1000000 / counter_freq(); }

static uint64_t all_timer_irqs(void) {
    uint64_t n = 0;
    for (unsigned i = 0; i < cpus_online(); i++) n += cpu_by_id(i)->timer_irqs;
    return n;
}

/* Sleepers queued together with different deadlines: each wakes on time
 * (the CPU that fires for one arms for the next). */
static volatile uint64_t stair_base;
static uint64_t stair_late[8];
static int stair(void *arg) {
    int i = (int)(uintptr_t)arg;
    struct waitq q = WAITQ_INIT;
    uint64_t due = stair_base + (uint64_t)(i + 1) * 2 * counter_freq() / 1000;
    sched_block(&q, waitq_seq(&q), due, 0);
    stair_late[i] = (counter_now() - due) * 1000000 / counter_freq();
    return 0;
}

static int napper(void *arg) {
    (void)arg;
    for (int i = 0; i < 50; i++) thread_sleep_ms(1 + (uint64_t)i % 3);
    return 0;
}

static void test_deadlines(void) {
    /* 20 sleeps of 1 ms: about 200 ms when only ticks wake sleepers. */
    uint64_t t0 = us_now();
    for (int i = 0; i < 20; i++) thread_sleep_ms(1);
    uint64_t took = us_now() - t0;
    kprintf("c2o: test: 20 sleeps of 1 ms took %lu us\n", (unsigned long)took);
    if (took < 20000) panic("deadlines: woke early");
    if (took > 120000) slow("deadlines: sleeps wait for the tick", (unsigned long)took);

    /* A blocked wait with a deadline, as futexes use. */
    struct waitq q = WAITQ_INIT;
    t0 = us_now();
    for (int i = 0; i < 20; i++) {
        uint32_t seq = waitq_seq(&q);
        if (sched_block(&q, seq, sched_deadline_ns(1000000), 0) != SCHED_TIMEOUT)
            panic("deadlines: a wait nobody wakes didn't time out");
    }
    took = us_now() - t0;
    if (took < 20000) panic("deadlines: 20 timed waits of 1 ms took %lu us", (unsigned long)took);
    if (took > 120000) slow("deadlines: 20 timed waits of 1 ms took us", (unsigned long)took);

    static uint64_t all[40];
    for (int round = 0; round < 5; round++) {
        struct thread *s[8];
        stair_base = counter_now() + counter_freq() / 20;    /* all of them asleep by then */
        for (int i = 0; i < 8; i++)
            if (!(s[i] = thread_create("stair", stair, (void *)(uintptr_t)i, THREAD_ANY_CPU))) panic("deadlines: can't create");
        for (int i = 0; i < 8; i++) thread_join(s[i], 0);
        for (int i = 0; i < 8; i++) all[round * 8 + i] = stair_late[i];
    }
    for (int i = 1; i < 40; i++)
        for (int j = i; j > 0 && all[j] < all[j - 1]; j--) {
            uint64_t x = all[j];
            all[j] = all[j - 1];
            all[j - 1] = x;
        }
    kprintf("c2o: test: 8 sleepers 2 ms apart, 5 rounds: late by %lu us (median), %lu (worst)\n", (unsigned long)all[20],
            (unsigned long)all[39]);
    if (all[20] > 3000) slow("deadlines: queued sleepers waited for the tick", (unsigned long)all[20]);

    /* Interrupts: 8 threads x 50 sleeps end at most once each, plus ticks. */
    uint64_t ticks0 = timer_ticks(), irqs0 = all_timer_irqs(), n0 = us_now();
    struct thread *t[8];
    for (int i = 0; i < 8; i++)
        if (!(t[i] = thread_create("napper", napper, 0, THREAD_ANY_CPU))) panic("deadlines: can't create");
    for (int i = 0; i < 8; i++) thread_join(t[i], 0);
    /* sleepers of different deadlines at once: each one woken on time,
     * not at the tick (50 sleeps of 1-3 ms: about 100 ms; ticks: 500) */
    if (us_now() - n0 > 300000) slow("deadlines: many sleepers took us", (unsigned long)(us_now() - n0));
    uint64_t extra = all_timer_irqs() - irqs0, ticks = (timer_ticks() - ticks0 + 2) * cpus_online();
    kprintf("c2o: test: 400 sleeps cost %lu timer interrupts (at most %lu of them ticks)\n", (unsigned long)extra,
            (unsigned long)ticks);
    if (extra > ticks + 400 + 200) panic("deadlines: too many timer interrupts");

    /* Ticks are still counted as time passes, not per interrupt. */
    uint64_t c0 = counter_now(), k0 = timer_ticks();
    for (int i = 0; i < 100; i++) thread_sleep_ms(1);
    uint64_t want = (counter_now() - c0) / (counter_freq() / TIMER_HZ), got = timer_ticks() - k0;
    if (got + 2 < want || got > want + 2) panic("deadlines: %lu ticks counted, %lu passed", (unsigned long)got, (unsigned long)want);

    /* Idle: nothing but the ticks (one sleeper, half a second). */
    ticks0 = timer_ticks();
    irqs0 = all_timer_irqs();
    thread_sleep_ms(500);
    extra = all_timer_irqs() - irqs0;
    ticks = (timer_ticks() - ticks0 + 2) * cpus_online();
    if (extra > ticks + 4) panic("deadlines: idle took %lu timer interrupts, %lu ticks", (unsigned long)extra, (unsigned long)ticks);
    kprintf("c2o: test: deadlines ok\n");
}

/* The urgent class: woken on time with a hog on every CPU, and unable to
 * starve a normal thread. */
static volatile int stop_hogs;
static volatile uint64_t spins[2];   /* counter ticks each class ran */

static int hog(void *arg) {
    (void)arg;
    while (!stop_hogs) __asm__ volatile("" ::: "memory");
    return 0;
}

/* arg: the class. A gap over 0.2 ms: it wasn't running (preempted, or the
 * host took the CPU: the same for both classes, so they are compared with
 * each other). */
static int counting_hog(void *arg) {
    int cls = (int)(uintptr_t)arg;
    thread_set_class(cls);
    uint64_t used = 0, last = counter_now();
    while (!stop_hogs) {
        uint64_t now = counter_now();
        if (now - last < counter_freq() / 5000) used += now - last;
        last = now;
    }
    __atomic_add_fetch(&spins[cls], used, __ATOMIC_RELAXED);
    return 0;
}

static uint64_t late[200];

static int sleeper(void *arg) {
    if (arg) thread_set_class(THREAD_URGENT);
    for (unsigned i = 0; i < 200; i++) {
        uint64_t due = sched_deadline_ns(2000000);
        struct waitq q = WAITQ_INIT;
        sched_block(&q, waitq_seq(&q), due, 0);
        late[i] = (counter_now() - due) * 1000000 / counter_freq();
    }
    return 0;
}

static void latency(const char *what, int urgent) {
    unsigned n = cpus_online();
    struct thread *h[MAX_CPUS], *s;
    stop_hogs = 0;
    for (unsigned i = 0; i < n; i++)
        if (!(h[i] = thread_create("hog", hog, 0, (int)i))) panic("urgent: can't create");
    if (!(s = thread_create("sleeper", sleeper, (void *)(uintptr_t)urgent, THREAD_ANY_CPU))) panic("urgent: can't create");
    thread_join(s, 0);
    stop_hogs = 1;
    for (unsigned i = 0; i < n; i++) thread_join(h[i], 0);
    for (int i = 1; i < 200; i++)                     /* sort */
        for (int j = i; j > 0 && late[j] < late[j - 1]; j--) {
            uint64_t x = late[j];
            late[j] = late[j - 1];
            late[j - 1] = x;
        }
    kprintf("c2o: test: %s woke late by (us): half %lu, 95%% %lu, worst %lu\n", what, (unsigned long)late[100],
            (unsigned long)late[190], (unsigned long)late[199]);
}

/* Two urgent threads woken at once by a thread on CPU 0, with one CPU idle
 * and a hog on every other: both must run soon, not at the next tick. */
static struct waitq pair_q = WAITQ_INIT;
static volatile uint64_t pair_t0;
static volatile int pair_ready, pair_done;
static uint64_t pair_late[2][100];

static int pair_waiter(void *arg) {
    int me = (int)(uintptr_t)arg;
    thread_set_class(THREAD_URGENT);
    for (int i = 0; i < 100; i++) {
        uint32_t seq = waitq_seq(&pair_q);
        __atomic_add_fetch(&pair_ready, 1, __ATOMIC_SEQ_CST);
        waitq_wait(&pair_q, seq);
        pair_late[me][i] = (counter_now() - pair_t0) * 1000000 / counter_freq();
        __atomic_add_fetch(&pair_done, 1, __ATOMIC_SEQ_CST);
        for (uint64_t e = counter_now() + counter_freq() / 200; counter_now() < e;) {}   /* keep the CPU 5 ms */
    }
    return 0;
}

static int pair_waker(void *arg) {
    (void)arg;
    for (int i = 0; i < 100; i++) {
        while (__atomic_load_n(&pair_ready, __ATOMIC_SEQ_CST) != 2 * (i + 1)) {}
        uint64_t f = counter_now() + counter_freq() / 50;   /* they are asleep, and have their share again */
        while (counter_now() < f) {}
        pair_t0 = counter_now();
        waitq_wake_all(&pair_q);
        while (__atomic_load_n(&pair_done, __ATOMIC_SEQ_CST) != 2 * (i + 1)) {}
    }
    return 0;
}

static void test_pair(void) {
    unsigned n = cpus_online();
    if (n < 4) return;
    struct thread *h[MAX_CPUS], *a, *b, *w;
    stop_hogs = 0;
    for (unsigned i = 1; i + 1 < n; i++)
        if (!(h[i] = thread_create("hog", hog, 0, (int)i))) panic("urgent: can't create");
    a = thread_create("pair0", pair_waiter, (void *)0, THREAD_ANY_CPU);
    b = thread_create("pair1", pair_waiter, (void *)1, THREAD_ANY_CPU);
    w = thread_create("waker", pair_waker, 0, 0);
    if (!a || !b || !w) panic("urgent: can't create");
    thread_join(w, 0);
    thread_join(a, 0);
    thread_join(b, 0);
    stop_hogs = 1;
    for (unsigned i = 1; i + 1 < n; i++) thread_join(h[i], 0);
    int late_rounds = 0;
    for (int i = 0; i < 100; i++) late_rounds += pair_late[0][i] > 2500 || pair_late[1][i] > 2500;
    kprintf("c2o: test: two urgent threads woken at once: %d of 100 rounds slow\n", late_rounds);
    if (late_rounds > 20) slow("urgent: the second of two waited for a tick", (unsigned long)late_rounds);
}

/* An urgent thread alone on its CPU keeps it, past its share. */
static int alone(void *arg) {
    (void)arg;
    thread_set_class(THREAD_URGENT);
    /* 50 ms of running (gaps over 0.2 ms don't count), yielding every
     * millisecond: nobody else wants this CPU, so it comes straight back */
    uint64_t want = counter_freq() / 20, gap = counter_freq() / 5000, used = 0, since = 0, last = counter_now();
    while (used < want) {
        uint64_t now = counter_now();
        if (now - last < gap) {
            used += now - last;
            since += now - last;
        }
        last = now;
        if (since >= counter_freq() / 1000) {
            since = 0;
            thread_yield();
            last = counter_now();
        }
    }
    return 0;
}

static void test_alone(void) {
    unsigned n = cpus_online();
    struct thread *t = thread_create("alone", alone, 0, (int)n - 1);
    int ms = -1;
    uint64_t t0 = counter_now();
    if (!t || thread_join(t, &ms)) panic("urgent: can't create");
    uint64_t took = (counter_now() - t0) * 1000 / counter_freq();
    kprintf("c2o: test: an urgent thread alone ran for 50 ms in %lu ms\n", (unsigned long)took);
    if (took > 80) slow("urgent: a lone urgent thread waited past its share", (unsigned long)took);
}

static void test_urgent(void) {
    test_alone();
    test_pair();
    latency("normal thread", 0);
    latency("urgent thread", 1);
    if (late[100] > 2000) slow("urgent: woke late", (unsigned long)late[100]);

    unsigned n = cpus_online();
    struct thread *u[MAX_CPUS], *c[MAX_CPUS];
    stop_hogs = 0;
    spins[0] = spins[1] = 0;
    for (unsigned i = 0; i < n; i++) {
        c[i] = thread_create("normal", counting_hog, (void *)(uintptr_t)THREAD_NORMAL, (int)i);
        u[i] = thread_create("urgent", counting_hog, (void *)(uintptr_t)THREAD_URGENT, (int)i);
        if (!c[i] || !u[i]) panic("urgent: can't create");
    }
    thread_sleep_ms(600);
    stop_hogs = 1;
    for (unsigned i = 0; i < n; i++) {
        thread_join(u[i], 0);
        thread_join(c[i], 0);
    }
    unsigned long share = (unsigned long)(spins[THREAD_NORMAL] * 100 / (spins[0] + spins[1] + 1));
    kprintf("c2o: test: normal threads got %lu%% beside urgent ones\n", share);
    if (share < 30) slow("urgent: normal threads starve", share);
    if (share > 70) slow("urgent: urgent threads got too little", share);
    kprintf("c2o: test: urgent ok\n");
}

static int nap(void *arg) {
    (void)arg;
    thread_sleep_ms(30);
    return 0;
}

/* Stack tables stay once made: make them before counting pages. */
static void warm_stack_tables(void) {
    enum { WARM = 128 };
    static struct thread *t[WARM];
    for (int i = 0; i < WARM; i++)
        if (!(t[i] = thread_create("warm", nap, 0, THREAD_ANY_CPU))) panic("k11b test: warm-up thread %d", i);
    for (int i = 0; i < WARM; i++) thread_join(t[i], 0);
}

/* Run /bin/prog; its status must be 0 and every page must come back. */
static void run(const char *path) {
    uint64_t free0 = pmm_free_pages();
    char args[40];
    size_t n = strlen(path), base = 0;
    for (size_t i = 0; i < n; i++)
        if (path[i] == '/') base = i + 1;
    memcpy(args, path + base, n - base + 1);               /* argv[0], then "strict" */
    size_t len = n - base + 1;
    if (strict) {
        memcpy(args + len, "strict", 7);
        len += 7;
    }
    int st = 999, pid = process_spawn(path, args, len, 0);
    if (pid <= 0) panic("k11b test: can't start %s (%d)", path, pid);
    if (process_wait(pid, &st, 0) != pid || st) panic("k11b test: %s ended with %d", path, st);
    process_reap_kernel_children();
    if (process_count()) panic("k11b test: %d processes left", process_count());
    if (pmm_free_pages() != free0) panic("k11b test: %s: %ld pages lost", path, (long)(free0 - pmm_free_pages()));
    kprintf("c2o: test: %s: all pages back\n", path);
}

void ktest_k11b(const char *name) {
    if (!strcmp(name, "deadlines")) test_deadlines();
    if (!strcmp(name, "urgent")) test_urgent();
    if (!strcmp(name, "timer-fds")) {
        warm_stack_tables();
        run("/bin/timertest");
        run("/bin/timertest");
        test_deadlines();   /* whatever it set, sleeps are still exact */
    }
    if (!strcmp(name, "channels")) {
        uint64_t chans, bytes;
        warm_stack_tables();
        run("/bin/chantest");
        run("/bin/chantest");
        chan_totals(&chans, &bytes);
        if (chans || bytes || chan_makers()) panic("k11b test: %ld channels, %ld bytes left", (long)chans, (long)bytes);
    }
    if (!strcmp(name, "wait-many")) {
        warm_stack_tables();
        run("/bin/waittest");
        run("/bin/waittest");
    }
}
