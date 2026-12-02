/* Boot-time tests for K11a (shared-memory objects): c2o.test=shm-objects,
 * shm-stress, k11a-all. Our own code. Each runs user/shmtest, checks how
 * it ended, prints "c2o: test: ..." lines for tests/boot/run.sh (or
 * panics), and checks that every page, process slot and object comes back. */
#include "c2o_abi.h"
#include "kernel.h"
#include "ktest.h"
#include "pmm.h"
#include "process.h"
#include "shm.h"
#include "thread.h"
#include "vfs.h"

static uint64_t free0;

static void begin(void) { free0 = pmm_free_pages(); }

static void end(const char *name) {
    process_reap_kernel_children();
    shm_flush();
    if (process_count()) panic("k11a test %s: %d processes left", name, process_count());
    uint64_t objs, pages;
    shm_totals(&objs, &pages);
    if (objs || pages) panic("k11a test %s: %ld objects (%ld pages) left", name, (long)objs, (long)pages);
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("k11a test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

/* Run /bin/shmtest with argv = { shmtest, mode }; its status must be 0. */
static void run(const char *mode) {
    static const char path[] = "/bin/shmtest";
    char args[32] = "shmtest";
    size_t ml = mode ? strlen(mode) : 0;
    if (mode) memcpy(args + 8, mode, ml + 1);
    int pid = process_spawn(path, args, 8 + (mode ? ml + 1 : 0), 0);
    if (pid <= 0) panic("k11a test: can't start shmtest %s (%d)", mode ? mode : "", pid);
    int st = 999;
    if (process_wait(pid, &st, 0) != pid) panic("k11a test: can't wait for shmtest");
    if (st) panic("k11a test: shmtest %s ended with %d", mode ? mode : "", st);
}

/* A driver's pages as an object (G5's path): released once, never freed
 * by the object, and a file made from it is a shared-memory fd. */
static int released;
static void on_release(void *arg) {
    if (vfs_lock_held()) panic("k11a test: a driver's release ran under the VFS lock");
    released += arg == &released;
}

static void test_phys(void) {
    uint64_t pa = pmm_alloc(1);
    if (!pa) panic("k11a test: no pages");
    struct shm *o;
    if (shm_create_phys(pa, 2, on_release, &released, &o)) panic("k11a test: shm_create_phys");
    struct file *f;
    if (shm_file(o, C2O_O_READ, &f) || shm_of_file(f) != o) panic("k11a test: shm_file");
    shm_put(o);
    if (released) panic("k11a test: released while a file holds it");
    vfs_close(f);
    shm_flush();
    if (released != 1) panic("k11a test: driver object not released");
    pmm_free(pa, 1);
    kprintf("c2o: test: a driver's pages as an object: released once, never freed by it\n");
}

/* Kernel stack tables are made the first time a range of stack slots is
 * used and stay (see ktest_k9.c): made here first, so the page counts see
 * only what the programs take and give back. */
static int nap(void *arg) {
    (void)arg;
    thread_sleep_ms(30);
    return 0;
}

static void warm_stack_tables(void) {
    enum { WARM = 128 };
    static struct thread *t[WARM];
    for (int i = 0; i < WARM; i++)
        if (!(t[i] = thread_create("warm", nap, 0, THREAD_ANY_CPU))) panic("k11a test: warm-up thread %d", i);
    for (int i = 0; i < WARM; i++) thread_join(t[i], 0);
}

void ktest_k11a(const char *name) {
    int all = !strcmp(name, "k11a-all");
    warm_stack_tables();
    if (all || !strcmp(name, "shm-objects")) {
        begin();
        test_phys();
        run(0);
        end("shm-objects");
    }
    if (all || !strcmp(name, "shm-stress")) {
        begin();
        for (int i = 0; i < 2; i++) run("stress");
        end("shm-stress");
    }
    if (all) kprintf("c2o: test: k11a-all ok\n");
}
