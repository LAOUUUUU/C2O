/* Boot-time tests for user processes (c2o.test=user-...). Our own code.
 * Each prints "c2o: test: ..." lines that tests/boot/run.sh looks for, or
 * panics. A test checks that every page comes back once its processes are
 * gone. */
#include "c2o_abi.h"
#include "kernel.h"
#include "ktest.h"
#include "percpu.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"
#include "timer.h"

static int spawn(const char *name, uint64_t arg) {
    int pid = process_spawn(name, arg, 0);
    if (pid <= 0) panic("user test: can't start %s (%d)", name, pid);
    return pid;
}

static int run(const char *name, uint64_t arg) {
    int status, pid = spawn(name, arg);
    if (process_wait(pid, &status) != pid) panic("user test: can't wait for %s", name);
    return status;
}

static void expect(const char *what, int status, int want) {
    if (status != want) panic("user test: %s ended with %d, want %d", what, status, want);
}

static uint64_t free0;
static void begin(void) { free0 = pmm_free_pages(); }
static void end(const char *name) {
    int orphans = process_reap_kernel_children();
    if (process_count()) panic("user test %s: %d processes left", name, process_count());
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("user test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back%s\n", name, orphans ? " (orphans reaped)" : "");
}

static void test_hello(void) {
    begin();
    expect("hello", run("hello", 0), 0);
    kprintf("c2o: test: user hello exit 0\n");
    end("user-hello");
}

static void test_syscalls(void) {
    begin();
    expect("syscalls", run("syscalls", 0), 0);
    kprintf("c2o: test: user syscalls ok\n");
    end("user-syscalls");
}

/* A wrong gate, a fault: only that process ends; a bystander running at
 * the same time finishes normally. */
static void test_gate(void) {
    begin();
    for (uint64_t k = 0; k < 3; k++) {
        int spin = spawn("spin", 60), gate = spawn("gate", k), st;
        if (process_wait(gate, &st) != gate) panic("gate: wait");
        expect("gate", st, C2O_STATUS_GATE);
        if (process_wait(spin, &st) != spin) panic("gate: wait spin");
        expect("bystander", st, 0);
    }
    kprintf("c2o: test: wrong gates killed only their processes\n");
    end("user-gate");
}

#define FAULT_CASES 12
static void test_fault(void) {
    begin();
    for (uint64_t k = 0; k < FAULT_CASES; k++) {
        int spin = spawn("spin", 30), fault = spawn("fault", k), st;
        if (process_wait(fault, &st) != fault) panic("fault: wait");
        expect("fault", st, C2O_STATUS_FAULT);
        if (process_wait(spin, &st) != spin) panic("fault: wait spin");
        expect("bystander", st, 0);
    }
    kprintf("c2o: test: %d user faults killed only their processes\n", FAULT_CASES);
    end("user-fault");
}

static void test_badptr(void) {
    begin();
    expect("badptr", run("badptr", 0), 0);
    kprintf("c2o: test: user bad pointers refused\n");
    end("user-badptr");
}

/* Three processes with different FP/SIMD state keep switching. */
static void test_fp(void) {
    begin();
    int pid[3], st;
    for (int i = 0; i < 3; i++) pid[i] = spawn("fp", (uint64_t)i + 1);
    for (int i = 0; i < 3; i++) {
        if (process_wait(pid[i], &st) != pid[i]) panic("fp: wait");
        expect("fp", st, 0);
    }
    kprintf("c2o: test: fp state kept across switches (3 processes)\n");
    end("user-fp");
}

/* Two processes on two CPUs at the same moment. */
static void test_two(void) {
    begin();
    int a = spawn("spin", 300), b = spawn("spin", 300), st;
    int seen = 0, ca = -1, cb = -1;
    uint64_t stop = counter_now() + counter_freq() / 4;
    while (!seen && counter_now() < stop) {
        int pa = -1, pb = -1;
        for (unsigned c = 0; c < MAX_CPUS; c++) {
            struct thread *t = cpu_by_id(c)->current;
            struct process *p = t ? t->proc : 0;
            if (p && p->pid == a && t->state == T_RUNNING) pa = (int)c;
            if (p && p->pid == b && t->state == T_RUNNING) pb = (int)c;
        }
        if (pa >= 0 && pb >= 0 && pa != pb) { seen = 1; ca = pa; cb = pb; }
    }
    if (process_wait(a, &st) != a || st) panic("two: a");
    if (process_wait(b, &st) != b || st) panic("two: b");
    if (cpus_online() > 2) {
        if (!seen) panic("two: never saw both processes running at once");
        kprintf("c2o: test: 2 processes ran at once (cpus %d and %d)\n", ca, cb);
    } else {
        kprintf("c2o: test: 2 processes ran\n");
    }
    end("user-two");
}

/* On one CPU, a process that never makes a system call is still
 * preempted: another one starts and ends while it runs. */
static void test_preempt(void) {
    begin();
    int hog = spawn("hog", 400), st;
    expect("hello", run("hello", 1), 1);
    int hog_alive = process_alive(hog);
    if (process_wait(hog, &st) != hog || st) panic("preempt: hog");
    if (cpus_online() == 1 && !hog_alive) panic("preempt: the busy process ran to the end first");
    kprintf("c2o: test: a busy process was preempted%s\n", hog_alive ? "" : " (not checked: other cpus)");
    end("user-preempt");
}

/* Two processes hold known values in every register through system calls
 * and preemption. */
static void test_regs(void) {
    begin();
    int a = spawn("regs", 0), b = spawn("regs", 1), st;
    if (process_wait(a, &st) != a) panic("regs: wait");
    expect("regs", st, 0);
    if (process_wait(b, &st) != b) panic("regs: wait");
    expect("regs", st, 0);
    kprintf("c2o: test: user registers kept\n");
    end("user-regs");
}

/* PROC_MAX processes (ended, not yet waited for) fill the table; one more
 * is refused, and everything comes back once they are reaped. */
static int fill_table(void) {
    int n = 0, r;
    while ((r = process_spawn("hello", 0, 0)) > 0) n++;
    if (r != C2O_ENOMEM || n != PROC_MAX) panic("limit: %d processes, then %d", n, r);
    if (process_reap_kernel_children() != n) panic("limit: reaped too few");
    return n;
}

static void test_limit(void) {
    /* The first round may add kernel page tables for thread stack slots
     * (64 slots per table), which stay: count pages from the second. */
    fill_table();
    begin();
    int n = fill_table();
    kprintf("c2o: test: process table full at %d, then ENOMEM\n", n);
    end("user-limit");
}

/* The native and the test personality side by side; each one's gate kills
 * a program of the other. */
static void test_pers(void) {
    begin();
    int h = spawn("hello", 9), t = spawn("tpers", 0), st;
    if (process_wait(t, &st) != t) panic("pers: wait");
    expect("tpers", st, 5);
    if (process_wait(h, &st) != h) panic("pers: wait hello");
    expect("hello", st, 9);
    expect("tpers using the native gate", run("tpers", 1), C2O_STATUS_GATE);
    expect("native using the test gate", run("gate", 2), C2O_STATUS_GATE);
    kprintf("c2o: test: two personalities side by side\n");
    end("user-pers");
}

/* Many short processes in a row: new code each time (I-cache sync). */
static void test_repeat(void) {
    begin();
    for (int i = 0; i < 30; i++) expect("hello", run("hello", (uint64_t)i), i);
    expect("fp", run("fp", 4), 0);
    kprintf("c2o: test: 30 processes in a row\n");
    end("user-repeat");
}

void ktest_user(const char *name) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "user-hello", test_hello }, { "user-syscalls", test_syscalls }, { "user-gate", test_gate },
        { "user-fault", test_fault }, { "user-badptr", test_badptr },     { "user-fp", test_fp },
        { "user-two", test_two },     { "user-pers", test_pers },         { "user-repeat", test_repeat },
        { "user-preempt", test_preempt }, { "user-regs", test_regs }, { "user-limit", test_limit },
    };
    int all = !strcmp(name, "user-all");
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++)
        if (all || !strcmp(name, tests[i].name)) tests[i].fn();
    if (all) kprintf("c2o: test: user-all ok\n");
}
