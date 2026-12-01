/* Boot-time tests for threads, the scheduler and SMP (c2o.test=...).
 * Our own code. Each prints "c2o: test: ..." lines that tests/boot/run.sh
 * looks for, or panics. */
#include "kernel.h"
#include "ktest.h"
#include "percpu.h"
#include "pmm.h"
#include "spinlock.h"
#include "thread.h"
#include "timer.h"
#include "vm.h"

static volatile uint32_t seen_cpus, roamer_cpus;
static volatile int stop;

static uint64_t ms_now(void) { return counter_now() * 1000 / counter_freq(); }

static void spin_ms(uint64_t ms) {
    uint64_t end = ms_now() + ms;
    while (ms_now() < end) __atomic_or_fetch(&seen_cpus, 1u << cpu_id(), __ATOMIC_RELAXED);
}

/* Pinned: must always find itself on its CPU, across yields and sleeps. */
static int pinned(void *arg) {
    int want = (int)(uintptr_t)arg;
    for (int i = 0; i < 20; i++) {
        if (cpu_id() != want) return -1;
        __atomic_or_fetch(&seen_cpus, 1u << want, __ATOMIC_RELAXED);
        if (i % 2) thread_yield();
        else thread_sleep_ms(1);
    }
    return 100 + want;
}

static int roamer(void *arg) {
    spin_ms(30);
    __atomic_or_fetch(&roamer_cpus, 1u << cpu_id(), __ATOMIC_RELAXED);
    thread_sleep_ms(5);
    spin_ms(30);
    __atomic_or_fetch(&roamer_cpus, 1u << cpu_id(), __ATOMIC_RELAXED);
    return (int)(uintptr_t)arg;
}

static int sleeper(void *arg) {
    (void)arg;
    uint64_t t0 = ms_now();
    thread_sleep_ms(50);
    return (int)(ms_now() - t0);
}

static void test_threads(void) {
    unsigned n = cpus_online();
    uint64_t free0 = pmm_free_pages(), ipis0 = 0, ipis1 = 0;
    for (unsigned i = 0; i < n; i++) ipis0 += cpu_by_id(i)->ipis;
    struct thread *t[MAX_CPUS + 9];
    int k = 0, code, sum = 0, want = 0;
    for (unsigned i = 0; i < n; i++) {
        t[k] = thread_create("pinned", pinned, (void *)(uintptr_t)i, (int)i);
        if (!t[k++]) panic("threads: can't create");
        want += 100 + (int)i;
    }
    for (int i = 0; i < 8; i++) {
        t[k] = thread_create("roamer", roamer, (void *)(uintptr_t)i, THREAD_ANY_CPU);
        if (!t[k++]) panic("threads: can't create");
        want += i;
    }
    struct thread *s = thread_create("sleeper", sleeper, 0, THREAD_ANY_CPU);
    if (!s || thread_create("bad", roamer, 0, MAX_CPUS) || thread_create("bad", roamer, 0, (int)n))
        panic("threads: create checks");
    for (int i = 0; i < k; i++) {
        if (thread_join(t[i], &code)) panic("threads: join failed");
        if (code < 0) panic("threads: a pinned thread ran on the wrong cpu");
        sum += code;
    }
    if (thread_join(s, &code)) panic("threads: join failed");
    if (code < 50 || code > 1000) panic("threads: sleep(50 ms) took %d ms", code);
    kprintf("c2o: test: sleep 50 ms took %d ms\n", code);
    if (sum != want) panic("threads: exit codes add up to %d, want %d", sum, want);
    unsigned ran = 0;
    for (unsigned i = 0; i < n; i++) ran += (seen_cpus >> i) & 1;
    for (unsigned i = 0; i < n; i++) ipis1 += cpu_by_id(i)->ipis;
    kprintf("c2o: test: threads ran on %u of %u cpus, %d joined\n", ran, n, k + 1);
    unsigned spread = 0;
    for (unsigned i = 0; i < n; i++) spread += (roamer_cpus >> i) & 1;
    if (n > 1 && spread < 2) panic("threads: unpinned threads all stayed on one cpu");
    kprintf("c2o: test: unpinned threads used %u cpus\n", spread);
    if (n > 1 && ipis1 == ipis0) panic("threads: no wake-up IPI arrived");
    if (n > 1) kprintf("c2o: test: wake ipis %lu\n", (unsigned long)(ipis1 - ipis0));
    if (pmm_free_pages() != free0) panic("threads: %ld pages not freed", (long)(free0 - pmm_free_pages()));
    kprintf("c2o: test: thread stacks freed\n");
}

static volatile uint64_t spins[3];

/* Never yields or sleeps: only the timer can take the CPU away. */
static int hog(void *arg) {
    volatile uint64_t *mine = &spins[(uintptr_t)arg];
    while (!stop) *mine = *mine + 1;
    return 0;
}

int irq_frame_selftest(volatile uint64_t *counter, uint64_t until);
static volatile uint64_t release_regs;

int callee_saved_selftest(void (*fn)(void));

/* Yields many times holding values in x19-x28: each yield really switches
 * (the hogs share its CPU), so cpu_switch must give them back. */
static int yielder(void *arg) {
    (void)arg;
    int bad = 0;
    for (int i = 0; i < 50; i++) bad += callee_saved_selftest(thread_yield);
    return bad;
}

/* Holds known values in every register while being preempted (and, when
 * not pinned, moved between CPUs); returns how many changed. */
static int regkeeper(void *arg) {
    (void)arg;
    return irq_frame_selftest(&release_regs, 1);
}

static void test_preempt(void) {
    int cpu = cpus_online() > 1 ? 1 : 0;
    struct cpu *c = cpu_by_id((unsigned)cpu);
    struct thread *t[3];
    stop = 0;
    for (int i = 0; i < 3; i++)
        if (!(t[i] = thread_create("hog", hog, (void *)(uintptr_t)i, cpu))) panic("preempt: can't create");
    struct thread *keep[4], *yl;
    release_regs = 0;
    for (int i = 0; i < 4; i++)
        if (!(keep[i] = thread_create("regs", regkeeper, 0, i % 2 ? cpu : THREAD_ANY_CPU)))
            panic("preempt: can't create");
    if (!(yl = thread_create("yielder", yielder, 0, cpu))) panic("preempt: can't create");
    uint64_t sw0 = c->switches;
    thread_sleep_ms(300);
    release_regs = 1;
    int ybad;
    thread_join(yl, &ybad);
    if (ybad) panic("preempt: %d callee-saved registers changed across thread_yield", ybad);
    for (int i = 0; i < 4; i++) {
        int bad;
        thread_join(keep[i], &bad);
        if (bad) panic("preempt: %d registers changed across a preemption", bad);
    }   /* on one CPU this also needs preemption to come back */
    uint64_t sw = c->switches - sw0;
    stop = 1;
    for (int i = 0; i < 3; i++) thread_join(t[i], 0);
    for (int i = 0; i < 3; i++)
        if (!spins[i]) panic("preempt: hog %d never ran", i);
    if (sw < 10) panic("preempt: only %lu switches in 300 ms", (unsigned long)sw);
    kprintf("c2o: test: registers kept across preemption and yields\n");
    kprintf("c2o: test: preempt ok on cpu %d (%lu switches in 300 ms)\n", cpu, (unsigned long)sw);
}

static struct spinlock shared_lock = SPINLOCK_INIT("smp-test", LOCK_RANK_SMP_TEST);
static uint64_t shared_count;
#define SMP_ROUNDS 20000

static int locker(void *arg) {
    (void)arg;
    for (int i = 0; i < SMP_ROUNDS; i++) {
        uint64_t f = spin_lock_irqsave(&shared_lock);
        uint64_t v = shared_count;     /* a torn update shows as a lost count */
        __asm__ volatile("" : : : "memory");
        shared_count = v + 1;
        spin_unlock_irqrestore(&shared_lock, f);
        /* Allocate and free on every CPU at once: the allocator lock. */
        unsigned order = (unsigned)i & 3;
        uint64_t p = pmm_alloc(order);
        if (!p) return -1;
        *(volatile uint64_t *)(uintptr_t)phys_to_virt(p) = p;
        if (*(volatile uint64_t *)(uintptr_t)phys_to_virt(p) != p) return -2;
        if (pmm_free(p, order)) return -3;
    }
    return 0;
}

static void test_smp_lock(void) {
    unsigned n = cpus_online();
    uint64_t free0 = pmm_free_pages();
    struct thread *t[MAX_CPUS];
    for (unsigned i = 0; i < n; i++)
        if (!(t[i] = thread_create("locker", locker, 0, (int)i))) panic("smp-lock: can't create");
    for (unsigned i = 0; i < n; i++) {
        int code;
        thread_join(t[i], &code);
        if (code) panic("smp-lock: allocator check %d failed", code);
    }
    if (shared_count != (uint64_t)n * SMP_ROUNDS)
        panic("smp-lock: count %lu, want %lu", (unsigned long)shared_count, (unsigned long)n * SMP_ROUNDS);
    kprintf("c2o: test: smp lock ok (%lu increments on %u cpus)\n", (unsigned long)shared_count, n);
    if (pmm_free_pages() != free0) panic("smp-lock: allocator lost pages");
    kprintf("c2o: test: smp pmm ok\n");
}

static void test_lock_order(void) {
    static struct spinlock low = SPINLOCK_INIT("test-low", LOCK_RANK_TEST_LOW);
    static struct spinlock high = SPINLOCK_INIT("test-high", LOCK_RANK_TEST_HIGH);
    uint64_t a = spin_lock_irqsave(&low), b = spin_lock_irqsave(&high);   /* right order: fine */
    spin_unlock_irqrestore(&high, b);
    spin_unlock_irqrestore(&low, a);
    kprintf("c2o: test: lock order: taking test-low inside test-high\n");
    b = spin_lock_irqsave(&high);
    a = spin_lock_irqsave(&low);   /* must panic */
    kprintf("c2o: test: lock order violation NOT caught\n");
    spin_unlock_irqrestore(&low, a);
    spin_unlock_irqrestore(&high, b);
}

static volatile int depth_limit = 1 << 30;

static int recurse(int depth) {
    volatile char buf[256];
    buf[0] = (char)depth;
    if (depth >= depth_limit) return buf[0];
    return recurse(depth + 1) + buf[0];
}

static int overflower(void *arg) {
    (void)arg;
    return recurse(0);
}

static void test_stack_overflow(void) {
    kprintf("c2o: test: stack overflow in a thread\n");
    struct thread *t = thread_create("overflow", overflower, 0, cpus_online() > 1 ? 1 : 0);
    if (!t) panic("stack-overflow: can't create");
    thread_join(t, 0);
    kprintf("c2o: test: stack overflow NOT caught\n");
}

void ktest_sched(const char *name) {
    if (!strcmp(name, "threads")) test_threads();
    else if (!strcmp(name, "preempt")) test_preempt();
    else if (!strcmp(name, "smp-lock")) test_smp_lock();
    else if (!strcmp(name, "lock-order")) test_lock_order();
    else if (!strcmp(name, "stack-overflow")) test_stack_overflow();
}
