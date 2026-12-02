/* Boot-time tests for K9 (threads, futex waits, signals, pipes):
 * c2o.test=uthreads, futex, signals, pipes, k9-stress, k9-all. Our own
 * code. Each runs the user test programs, checks how every one ended,
 * prints "c2o: test: ..." lines for tests/boot/run.sh (or panics), and
 * checks that every page and every process slot comes back. */
#include "c2o_abi.h"
#include "exec.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmodule.h"
#include "ktest.h"
#include "pmm.h"
#include "process.h"
#include "signal.h"
#include "thread.h"
#include "vfs.h"

static uint64_t free0;

static void begin(void) { free0 = pmm_free_pages(); }

static void end(const char *name) {
    process_reap_kernel_children();
    if (process_count()) panic("k9 test %s: %d processes left", name, process_count());
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("k9 test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

/* Run /bin/prog with argv = { prog, mode }; its status must be want. */
static int start(const char *prog, const char *mode) {
    char path[32] = "/bin/", args[64];
    size_t pl = strlen(prog), ml = mode ? strlen(mode) : 0;
    memcpy(path + 5, prog, pl + 1);
    memcpy(args, prog, pl + 1);
    if (mode) memcpy(args + pl + 1, mode, ml + 1);
    int pid = process_spawn(path, args, pl + 1 + (mode ? ml + 1 : 0), 0);
    if (pid <= 0) panic("k9 test: can't start %s %s (%d)", prog, mode ? mode : "", pid);
    return pid;
}

static void expect(int pid, int want, const char *what) {
    int st = 999;
    if (process_wait(pid, &st, 0) != pid) panic("k9 test: can't wait for %s", what);
    if (st != want) panic("k9 test: %s ended with %d, want %d", what, st, want);
}

/* Each program must give back every page it took. */
static void run(const char *prog, const char *mode, int want) {
    uint64_t before = pmm_free_pages();
    expect(start(prog, mode), want, mode ? mode : prog);
    uint64_t after = pmm_free_pages();
    if (after != before) panic("k9 test: %s %s kept %ld pages", prog, mode ? mode : "", (long)(before - after));
}

static void test_threads(void) {
    begin();
    run("thrtest", 0, 0);
    run("thrtest", "side-exit", 42);
    run("thrtest", "last", 7);
    run("thrtest", "fault", C2O_STATUS_FAULT);
    run("thrtest", "exec", 33);
    run("thrtest", "exec-side", 33);
    for (int i = 0; i < 20; i++) run("thrtest", "exit-race", 7);   /* the last threads end together */
    kprintf("c2o: test: exit, fault and exec with threads running\n");
    /* every thread blocked for good: a kill from outside still ends it */
    int pid = start("thrtest", "block");
    thread_sleep_ms(300);
    if (signal_send(pid, 0, C2O_SIGKILL)) panic("k9 test: kill");
    expect(pid, C2O_STATUS_SIGNAL(C2O_SIGKILL), "thrtest block");
    if (signal_send(pid, 0, 0) != C2O_ESRCH) panic("k9 test: a reaped pid still found");
    kprintf("c2o: test: kill from outside ends a process blocked in every kind of wait\n");
    end("uthreads");
}

static void test_futex(void) {
    begin();
    run("futextest", 0, 0);
    end("futex");
}

static void test_signals(void) {
    begin();
    run("sigtest", 0, 0);
    run("sigtest", "overflow", 77);
    run("sigtest", "overflow-noalt", C2O_STATUS_FAULT);
    run("sigtest", "badpc", 99);
    run("sigtest", "exec-handler", C2O_STATUS_SIGNAL(C2O_SIGUSR1));   /* exec: caught back to default, ignored stays */
    kprintf("c2o: test: stack overflow handled on the alternate stack; bad frames refused\n");
    end("signals");
}

static void test_pipes(void) {
    begin();
    run("pipetest", 0, 0);
    end("pipes");
}

/* The k9test module's hooks (version 2 ops) through the service table. */
static void test_hooks(void) {
    void *obj;
    size_t len;
    struct kmodule *m;
    if (vfs_read_file("/", "/share/modules/k9test.o", 23, kmalloc_max(), &obj, &len)) panic("k9 test: read k9test.o");
    /* The module window keeps its page tables once made: warm it first. */
    if (kmodule_load(obj, len, 0, 0, &m) || kmodule_unload(m)) panic("k9 test: warm-up load");
    kfree(obj);
    begin();
    if (vfs_read_file("/", "/share/modules/k9test.o", 23, kmalloc_max(), &obj, &len)) panic("k9 test: read k9test.o");
    if (kmodule_load(obj, len, 0, 0, &m)) panic("k9 test: load k9test.o");
    run("k9pers", "brk", 0);
    run("k9pers", "access", 0);
    kprintf("c2o: test: k9test: BRK and a data abort went to the program's handler and back (frame_restore)\n");
    run("k9pers", "illegal", C2O_STATUS_FAULT);
    run("k9pers", "badpc", C2O_STATUS_FAULT);
    kprintf("c2o: test: k9test: a refused fault and a kernel pc from the hook were killed\n");
    run("k9pers", "signal", 0);
    run("k9pers", "capture", 0);
    run("k9pers", "threads", 0);
    run("k9pers", "guard", 0);
    run("k9pers", "terminate", 0x66);
    kprintf("c2o: test: k9test: its own signal frame, frame_capture, per-thread data in x18, guard hits\n");
    if (kmodule_unload(m)) panic("k9 test: unload k9test");
    kfree(obj);
    end("k9-hooks");
}

static void test_stress(void) {
    begin();
    run("k9stress", 0, 0);
    end("k9-stress");
}

/* Kernel stacks are mapped into page tables made the first time a range
 * of stack slots is used (64 slots per table), and those tables stay. The
 * tests run many threads at once (64 in one process, more under stress),
 * so the tables are made here first: the page counts then see only what
 * the programs themselves take and give back. */
static int nap(void *arg) {
    (void)arg;
    thread_sleep_ms(30);
    return 0;
}

static void warm_stack_tables(void) {
    enum { WARM = 200 };
    static struct thread *t[WARM];
    for (int i = 0; i < WARM; i++)
        if (!(t[i] = thread_create("warm", nap, 0, THREAD_ANY_CPU))) panic("k9 test: warm-up thread %d", i);
    for (int i = 0; i < WARM; i++) thread_join(t[i], 0);
}

void ktest_k9(const char *name) {
    int all = !strcmp(name, "k9-all");
    warm_stack_tables();
    if (all || !strcmp(name, "uthreads")) test_threads();
    if (all || !strcmp(name, "futex")) test_futex();
    if (all || !strcmp(name, "signals")) test_signals();
    if (all || !strcmp(name, "pipes")) test_pipes();
    if (all || !strcmp(name, "k9-hooks")) test_hooks();
    if (all || !strcmp(name, "k9-stress")) test_stress();
    if (all) kprintf("c2o: test: k9-all ok\n");
}
