/* Boot-time tests for the VFS, the console terminal and the shell
 * (c2o.test=fs-kernel, user-fs, user-tty, shell, fs-all). Our own code.
 * Each prints "c2o: test: ..." lines for tests/boot/run.sh, or panics, and
 * checks that every page comes back. Typed input is fed in through
 * console_input, the same path the UART's interrupt takes. */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "ktest.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"
#include "timer.h"
#include "vfs.h"

static uint64_t free0;
static void begin(void) { free0 = pmm_free_pages(); }
static void end(const char *name) {
    process_reap_kernel_children();
    if (process_count()) panic("fs test %s: %d processes left", name, process_count());
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("fs test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

#define S(p) (p), strlen(p)

static void check(int ok, const char *what) {
    if (!ok) panic("fs test: %s", what);
}

/* ---- the VFS from kernel threads, also several at once ---- */

struct worker { int id, ok; };

static int fs_worker(void *arg) {
    struct worker *w = arg;
    char path[32] = "/tmp/w0", buf[300], back[300];
    path[6] = (char)('0' + w->id);
    for (int round = 0; round < 40; round++) {
        struct file *f;
        if (vfs_open("/", S(path), C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, &f)) return 1;
        for (int i = 0; i < (int)sizeof buf; i++) buf[i] = (char)(w->id * 31 + round + i);
        struct iobuf in = IOBUF_KERNEL(buf), out = IOBUF_KERNEL(back);
        for (int k = 0; k < 20; k++)                       /* 6000 bytes: two pages */
            if (vfs_write(f, &in, sizeof buf) != (long)sizeof buf) { vfs_close(f); return 2; }
        if (vfs_seek(f, 4096, C2O_SEEK_SET) != 4096) { vfs_close(f); return 3; }
        long n = vfs_read(f, &out, sizeof back);
        vfs_close(f);
        if (n != (long)sizeof back || memcmp(back, buf + 4096 % sizeof buf, sizeof back - 4096 % sizeof buf)) return 4;
        if (vfs_unlink("/", S(path))) return 5;
        thread_yield();
    }
    w->ok = 1;
    return 0;
}

static void test_kernel(void) {
    begin();
    struct c2o_stat st;
    check(vfs_stat("/", S("/dev/console"), &st) == 0 && st.type == C2O_T_DEV, "stat /dev/console");
    check(vfs_stat("/", S("/bin/sh"), &st) == 0 && st.type == C2O_T_FILE && st.size > 0, "stat /bin/sh");
    check(vfs_stat("/", S("/bin/nope"), &st) == C2O_ENOENT, "stat a missing file");
    check(vfs_unlink("/", S("/dev")) == C2O_EBUSY, "unlink a mount point");
    check(vfs_mkdir("/", S("/dev/x")) == C2O_EROFS, "mkdir in devfs");

    /* A wakeup between reading the count and waiting is not lost: the
     * wait with the stale count returns at once. */
    struct waitq q = WAITQ_INIT;
    uint32_t seq = waitq_seq(&q);
    waitq_wake_all(&q);
    waitq_wait(&q, seq);
    check(waitq_seq(&q) == seq + 1, "waitq count");
    kprintf("c2o: test: a wakeup before the wait is kept\n");

    /* Four threads on the VFS at once: the sleeping lock keeps it whole. */
    struct worker w[4];
    struct thread *t[4];
    for (int i = 0; i < 4; i++) {
        w[i].id = i;
        w[i].ok = 0;
        t[i] = thread_create("fs-worker", fs_worker, &w[i], THREAD_ANY_CPU);
        check(t[i] != 0, "worker thread");
    }
    for (int i = 0; i < 4; i++) {
        int code;
        check(thread_join(t[i], &code) == 0, "join worker");
        if (code || !w[i].ok) panic("fs test: worker %d failed at step %d", i, code);
    }
    kprintf("c2o: test: vfs from 4 threads at once ok\n");

    /* The heap: sizes from tiny to the biggest block. */
    void *p[12];
    for (int i = 0; i < 11; i++) check((p[i] = kmalloc((size_t)1 << (i * 2))) != 0, "kmalloc");
    check((p[11] = kmalloc(kmalloc_max())) != 0, "kmalloc the biggest block");
    check(kmalloc(kmalloc_max() + 1) == 0, "kmalloc over the biggest block");
    for (int i = 0; i < 12; i++) kfree(p[i]);
    kprintf("c2o: test: fs-kernel ok\n");
    end("fs-kernel");
}

static void test_user_fs(void) {
    begin();
    static const char args[] = "fstest";
    int pid = process_spawn("/bin/fstest", args, sizeof args, 0), st;
    check(pid > 0, "spawn fstest");
    check(process_wait(pid, &st, 0) == pid, "wait fstest");
    if (st) panic("fs test: fstest ended with %d", st);
    struct c2o_stat sst;
    check(vfs_stat("/", S("/tmp/fstest"), &sst) == C2O_ENOENT, "fstest cleaned up");
    kprintf("c2o: test: user file calls ok\n");
    end("user-fs");
}

/* ---- typing ---- */

struct typing { const char *const *lines; int n; int delay_ms; };

static int typist(void *arg) {
    struct typing *ty = arg;
    for (int i = 0; i < ty->n; i++) {
        thread_sleep_ms((uint64_t)ty->delay_ms);
        for (const char *c = ty->lines[i]; *c; c++) console_input(*c);
    }
    return 0;
}

static struct thread *start_typing(struct typing *ty) {
    struct thread *t = thread_create("typist", typist, ty, THREAD_ANY_CPU);
    check(t != 0, "typist thread");
    return t;
}

/* A program reads lines from fd 0 while they are typed (with edits and
 * Ctrl-D); its first read must block until the typing starts. */
static void test_tty(void) {
    begin();
    static const char *const lines[] = { "hello\r", "abx\177c\r", "junk\x15ok\r", "part\x04", "\x04", "after\r" };
    struct typing ty = { lines, 6, 150 };
    static const char args[] = "ttytest";
    int pid = process_spawn("/bin/ttytest", args, sizeof args, 0), st;
    check(pid > 0, "spawn ttytest");
    struct thread *t = start_typing(&ty);
    check(process_wait(pid, &st, 0) == pid, "wait ttytest");
    check(thread_join(t, 0) == 0, "join typist");
    if (st) panic("fs test: ttytest ended with %d", st);
    kprintf("c2o: test: console lines read with edits, blocking and end of input\n");
    end("user-tty");
}

/* The shell as init, driven by typed commands. */
static void test_shell(void) {
    static const char *const script[] = {
        "echo \"sh\"ell\" wor\"ks\r",
        "cd /tmp\r",
        "mkdir d\r",
        "echo a   b > d/f\r",
        "echo c >> d/f\r",
        "cat d/f\r",
        "ls d\r",
        "rm d/f\r",
        "rm d\r",
        "cd ..\r",
        "cat /etc/motd\r",
        "ls /bin\r",
        "hello 3\r",
        "orphan 1\r",
        "sleep 400\r",
        "nosuch\r",
        "cd /nope\r",
        "exit\r",
    };
    struct typing ty = { script, sizeof script / sizeof script[0], 120 };
    struct thread *t = start_typing(&ty);
    run_init();
    check(thread_join(t, 0) == 0, "join typist");
    kprintf("c2o: test: shell ok\n");
}

void ktest_fs(const char *name) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "fs-kernel", test_kernel }, { "user-fs", test_user_fs }, { "user-tty", test_tty }, { "shell", test_shell },
    };
    int all = !strcmp(name, "fs-all");
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++)
        if (all || !strcmp(name, tests[i].name)) tests[i].fn();
    if (all) kprintf("c2o: test: fs-all ok\n");
}
