/* K11b boot tests (c2o.test=...). Our own code. "deadlines": sleeps end
 * between ticks, many sleepers at once cost one interrupt each rather than
 * one per CPU, and an idle machine takes only its ticks. */
#include "kernel.h"
#include "ktest.h"
#include "percpu.h"
#include "thread.h"
#include "timer.h"

static uint64_t us_now(void) { return counter_now() * 1000000 / counter_freq(); }

static uint64_t all_timer_irqs(void) {
    uint64_t n = 0;
    for (unsigned i = 0; i < cpus_online(); i++) n += cpu_by_id(i)->timer_irqs;
    return n;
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
    if (took > 120000) panic("deadlines: sleeps wait for the tick");

    /* A blocked wait with a deadline, as futexes use. */
    struct waitq q = WAITQ_INIT;
    t0 = us_now();
    for (int i = 0; i < 20; i++) {
        uint32_t seq = waitq_seq(&q);
        if (sched_block(&q, seq, sched_deadline_ns(1000000), 0) != SCHED_TIMEOUT)
            panic("deadlines: a wait nobody wakes didn't time out");
    }
    took = us_now() - t0;
    if (took < 20000 || took > 120000) panic("deadlines: 20 timed waits of 1 ms took %lu us", (unsigned long)took);

    /* Interrupts: 8 threads x 50 sleeps end at most once each, plus ticks. */
    uint64_t ticks0 = timer_ticks(), irqs0 = all_timer_irqs();
    struct thread *t[8];
    for (int i = 0; i < 8; i++)
        if (!(t[i] = thread_create("napper", napper, 0, THREAD_ANY_CPU))) panic("deadlines: can't create");
    for (int i = 0; i < 8; i++) thread_join(t[i], 0);
    uint64_t extra = all_timer_irqs() - irqs0, ticks = (timer_ticks() - ticks0 + 2) * cpus_online();
    kprintf("c2o: test: 400 sleeps cost %lu timer interrupts (at most %lu of them ticks)\n", (unsigned long)extra,
            (unsigned long)ticks);
    if (extra > ticks + 400 + 200) panic("deadlines: too many timer interrupts");

    /* Idle: nothing but the ticks (one sleeper, half a second). */
    ticks0 = timer_ticks();
    irqs0 = all_timer_irqs();
    thread_sleep_ms(500);
    extra = all_timer_irqs() - irqs0;
    ticks = (timer_ticks() - ticks0 + 2) * cpus_online();
    if (extra > ticks + 4) panic("deadlines: idle took %lu timer interrupts, %lu ticks", (unsigned long)extra, (unsigned long)ticks);
    kprintf("c2o: test: deadlines ok\n");
}

void ktest_k11b(const char *name) {
    (void)name;
    test_deadlines();
}
