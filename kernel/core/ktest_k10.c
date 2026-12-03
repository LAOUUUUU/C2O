/* Boot-time tests for K10 (decision 024): c2o.test=k10-fs, k10-time,
 * k10-random, k10-place, k10-unseeded, k10-all. Our own code. Each runs
 * /bin/k10test in a mode, checks how it ended, prints "c2o: test: ..."
 * lines for tests/boot/run.sh (or panics) and checks every page comes
 * back. k10-fs first mounts a case-insensitive RAM file system at /k10ci
 * and gives native programs an overlay /k10ov -> /k10pack. */
#include "c2o_abi.h"
#include "clock.h"
#include "kernel.h"
#include "ktest.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "random.h"
#include "thread.h"
#include "vfs.h"

static uint64_t free0;

static void begin(void) { free0 = pmm_free_pages(); }

static void end(const char *name) {
    process_reap_kernel_children();
    if (process_count()) panic("k10 test %s: %d processes left", name, process_count());
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("k10 test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

/* Run /bin/k10test with argv = { k10test, mode[, extra] }: its status. */
static int run(const char *mode, const char *extra) {
    char args[96];
    size_t n = 0;
    const char *parts[3] = { "k10test", mode, extra };
    for (int i = 0; i < 3 && parts[i]; i++) {
        size_t l = strlen(parts[i]) + 1;
        memcpy(args + n, parts[i], l);
        n += l;
    }
    int pid = process_spawn("/bin/k10test", args, n, 0);
    if (pid <= 0) panic("k10 test: can't start k10test %s (%d)", mode, pid);
    int st = 999;
    if (process_wait(pid, &st, 0) != pid) panic("k10 test: can't wait for k10test %s", mode);
    return st;
}

static void must(int r, const char *what) {
    if (r) panic("k10 test: %s (%d)", what, r);
}

static void put(const char *p, const char *text) {
    struct file *f;
    must(vfs_open("/", p, strlen(p), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, &f), p);
    struct iobuf io = IOBUF_KERNEL(text);
    if (vfs_write(f, &io, strlen(text)) != (long)strlen(text)) panic("k10 test: write %s", p);
    vfs_close(f);
}

static void test_fs(void) {
    /* set-up that stays (a mount can't be undone): before the page count */
    static int ready;
    if (!ready) {
        must(vfs_mkdir("/", "/k10ci", 6), "mkdir /k10ci");
        must(vfs_mount_ram("/k10ci", RAMFS_FOLD), "mount /k10ci");
        must(vfs_mkdir("/", "/k10ov", 6), "mkdir /k10ov");
        must(vfs_mkdir("/", "/k10pack", 8), "mkdir /k10pack");
        put("/k10pack/pack.txt", "from the pack");
        put("/k10pack/both.txt", "pack wins");
        put("/k10ov/both.txt", "hidden");
        put("/k10ov/real.txt", "real");
        ready = 1;
    }
    must(vfs_overlay_add(&native_personality, "/k10ov", "/k10pack"), "overlay");
    begin();
    int st = run("fs", 0);
    if (st) panic("k10 test: k10test fs ended with %d", st);
    end("k10-fs");
    vfs_overlay_drop(&native_personality);
    /* the kernel itself (no view) sees only the real tree */
    struct c2o_stat s;
    if (vfs_stat("/", "/k10ov/pack.txt", 15, &s) != C2O_ENOENT) panic("k10 test: the kernel sees the overlay");
    kprintf("c2o: test: k10-fs: overlay gone with its view, the kernel never saw it\n");
}

static void test_time(void) {
    begin();
    int64_t a, b;
    if (clock_realtime(&a)) panic("k10 test: no wall clock (pl031)");
    uint64_t m0 = clock_monotonic_ns();
    thread_sleep_ms(50);
    if (clock_realtime(&b)) panic("k10 test: the wall clock went away");
    uint64_t m1 = clock_monotonic_ns();
    int64_t dr = b - a, dm = (int64_t)(m1 - m0);
    if (dm < 50000000 || dr < 50000000 || dr - dm > 2000000 || dm - dr > 2000000)
        panic("k10 test: clocks disagree (%ld ns wall, %ld ns monotonic)", (long)dr, (long)dm);
    if (run("time", 0)) panic("k10 test: k10test time failed");
    kprintf("c2o: test: k10-time: the wall clock and the counter agree\n");
    end("k10-time");
}

static void test_random(void) {
    begin();
    if (!random_seeded()) panic("k10 test: the generator isn't seeded");
    uint64_t x[64];
    for (int i = 0; i < 64; i++) {
        x[i] = random_u64();
        for (int k = 0; k < i; k++)
            if (x[k] == x[i]) panic("k10 test: random_u64 repeated");
    }
    for (int i = 0; i < 10000; i++)
        if (random_below(7) >= 7) panic("k10 test: random_below out of range");
    if (run("random", 0)) panic("k10 test: k10test random failed");
    kprintf("c2o: test: k10-random: kernel output distinct, getentropy from user space\n");
    end("k10-random");
}

/* Placement: unhinted mmaps of 8 runs mostly land in different places. */
static void test_place(void) {
    begin();
    uint64_t at[8];
    for (int i = 0; i < 8; i++) {
        char name[24] = "/tmp/k10place0";
        name[13] = (char)('0' + i);
        if (run("place", name)) panic("k10 test: k10test place failed");
        struct file *f;
        must(vfs_open("/", name, strlen(name), C2O_O_READ, &f), "open place");
        struct iobuf io = IOBUF_KERNEL(&at[i]);
        if (vfs_read(f, &io, 8) != 8) panic("k10 test: read place");
        vfs_close(f);
        must(vfs_unlink("/", name, strlen(name)), "unlink place");
        if (at[i] % 0x10000 || at[i] < USER_IMAGE_TOP - 0x100000000ull - 0x1000000 || at[i] >= USER_IMAGE_TOP)
            panic("k10 test: mmap at %lx, outside the random window", (unsigned long)at[i]);
    }
    int distinct = 0;
    for (int i = 0; i < 8; i++) {
        int dup = 0;
        for (int k = 0; k < i; k++) dup |= at[k] == at[i];
        distinct += !dup;
    }
    if (distinct < 6) panic("k10 test: only %d of 8 places differ", distinct);
    kprintf("c2o: test: k10-place: %d of 8 mmap places differ\n", distinct);
    end("k10-place");
}

static void test_unseeded(void) {
    begin();
    if (random_seeded()) panic("k10 test: seeded, but this boot has no sources");
    if (run("nonblock", 0)) panic("k10 test: k10test nonblock failed");
    end("k10-unseeded");
}

void ktest_k10(const char *name) {
    if (!strcmp(name, "k10-fs")) test_fs();
    else if (!strcmp(name, "k10-time")) test_time();
    else if (!strcmp(name, "k10-random")) test_random();
    else if (!strcmp(name, "k10-place")) test_place();
    else if (!strcmp(name, "k10-unseeded")) test_unseeded();
    else if (!strcmp(name, "k10-all")) {
        test_fs();
        test_time();
        test_random();
        test_place();
        kprintf("c2o: test: k10-all passed\n");
    }
}
