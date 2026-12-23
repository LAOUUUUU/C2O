/* Boot-time tests for personality services v2 (K8): c2o.test=user-env,
 * user-pie, k8-hooks, k8-all. Our own code. Each prints "c2o: test: ..."
 * lines for tests/boot/run.sh, or panics, and checks every page comes back
 * (and, for the module, the module window). */
#include "c2o_abi.h"
#include "exec.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmodule.h"
#include "ktest.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "services.h"
#include "vfs.h"
#include "vm.h"

static uint64_t free0;
static void check(int ok, const char *what) {
    if (!ok) panic("exec test: %s", what);
}

static void begin(void) { free0 = pmm_free_pages(); }
static void end(const char *name) {
    process_reap_kernel_children();
    if (process_count()) panic("exec test %s: %d processes left", name, process_count());
    if (kmodule_count() || vm_module_pages()) panic("exec test %s: modules left", name);
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("exec test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

/* Spawn from the kernel with arguments, environment and a start-up block
 * (sizeof-style lengths: each block ends with its NUL). */
static int spawnx(const char *path, const char *args, size_t alen, const char *env, size_t elen, const char *blob,
                  size_t blen) {
    struct spawn_req r = { path, args, alen, env, elen, blob, blen, 0 };
    return process_spawnx(&r, 0);
}

static void wait_full(int pid, int want_status, uint32_t want_value, const char *what) {
    int st = 999;
    uint32_t v = 0;
    if (pid <= 0) panic("exec test: %s: spawn gave %d", what, pid);
    check(process_wait_full(pid, &st, &v, 0) == pid, what);
    if (st != want_status || v != want_value)
        panic("exec test: %s ended with status %d value 0x%x, want %d 0x%x", what, st, v, want_status, want_value);
}

#define B(s) (s), sizeof(s)

static void test_env(void) {
    begin();
    wait_full(spawnx("/bin/envtest", B("envtest"), B("K8ENV=1\0TWO=2"), 0, 0), 0, 0, "envtest");
    /* The 32-bit value of a native exit: status value & 0xff. */
    wait_full(spawnx("/bin/envtest", B("envtest\0child"), B("C=3"), 0, 0), 0x34, 0x1234, "envtest child");
    /* Limits checked before anything is read. */
    check(spawnx("/bin/envtest", B("envtest"), "A", 1, 0, 0) == C2O_EINVAL, "env without NUL");
    check(spawnx("/bin/envtest", B("envtest"), 0, 0, "x", C2O_STARTUP_MAX + 1) == C2O_E2BIG, "start-up block too big");
    kprintf("c2o: test: environments, big arguments and exit values passed\n");
    end("user-env");
}

static void test_pie(void) {
    begin();
    int a = spawnx("/bin/pie", B("pie"), 0, 0, 0, 0), b = spawnx("/bin/pie", B("pie"), 0, 0, 0, 0);
    wait_full(a, 0, 0, "pie");
    wait_full(b, 0, 0, "second pie");
    wait_full(spawnx("/bin/pie", B("pie\0exec"), 0, 0, 0, 0), 0, 0, "pie exec'ing a fixed program");
    kprintf("c2o: test: static PIE programs ran at a slide\n");
    end("user-pie");
}

static void test_hooks(void) {
    void *obj;
    size_t len;
    struct kmodule *m;
    check(vfs_read_file("/", "/share/modules/k8test.o", 23, kmalloc_max(), &obj, &len) == 0, "read k8test.o");
    /* The module window keeps its page tables once made: warm it first. */
    check(kmodule_load(obj, len, 0, 0, &m) == 0 && kmodule_unload(m) == 0, "warm-up load");
    kfree(obj);
    begin();
    check(vfs_read_file("/", "/share/modules/k8test.o", 23, kmalloc_max(), &obj, &len) == 0, "read k8test.o");
    check(c2o_services(C2O_SERVICES_VERSION) != 0 && c2o_services(C2O_SERVICES_VERSION + 1) == 0 &&
          c2o_services(0) == 0, "service table versions");
    check(spawnx("/bin/k8main", B("k8main\0basic"), 0, 0, 0, 0) == C2O_ENOEXEC, "k8main needs its module");
    check(kmodule_load(obj, len, 0, 0, &m) == 0, "load k8test.o");

    wait_full(spawnx("/bin/k8main", B("k8main\0basic"), B("K8=1"), B("STARTUP:hello")), 5, 0xC0000005u, "basic");
    wait_full(spawnx("/bin/k8main", B("k8main\0basic\0nostart"), B("K8=1"), 0, 0), 5, 0xC0000005u, "basic, no block");
    kprintf("c2o: test: k8test: interpreter, stack, registers, start-up block, carry errors, 32-bit value\n");

    wait_full(spawnx("/bin/k8main", B("k8main\0exec"), 0, 0, 0, 0), 0, 0, "exec into a native program");
    wait_full(spawnx("/bin/k8main", B("k8main\0badexec"), 0, 0, 0, 0), 1, 0x101, "failed exec");
    wait_full(spawnx("/bin/k8main", B("k8main\0fault"), 0, 0, 0, 0), C2O_STATUS_FAULT, (uint32_t)C2O_STATUS_FAULT,
              "fault");
    wait_full(spawnx("/bin/k8main", B("k8main\0stack"), 0, 0, 0, 0), C2O_STATUS_FAULT, (uint32_t)C2O_STATUS_FAULT,
              "uncommitted stack");
    wait_full(spawnx("/bin/k8main", B("k8main\0unknown"), 0, 0, 0, 0), C2O_STATUS_BADSYS, (uint32_t)C2O_STATUS_BADSYS, "unknown call");
    wait_full(spawnx("/bin/k8main", B("k8main\0reenter"), 0, 0, 0, 0), 0x55, 0x55, "killed again from thread_exit");
    check(spawnx("/bin/k8main", B("k8main\0basic"), 0, 0, B("FAIL")) == C2O_EINVAL, "exec_setup refusing");
    check(spawnx("/bin/k8main", B("k8main\0basic"), 0, 0, B("BADENTRY")) == C2O_ENOEXEC, "start not executable");
    kprintf("c2o: test: k8test: exit hooks on exit, exec, faults and failed builds\n");

    /* A process speaking it keeps the module loaded. */
    int pid = spawnx("/bin/k8main", B("k8main\0sleep"), 0, 0, 0, 0);
    check(pid > 0 && kmodule_unload(m) == C2O_EBUSY, "unload refused while k8main runs");
    wait_full(pid, 7, 7, "sleep");
    check(kmodule_unload(m) == 0, "unload");
    kfree(obj);
    kprintf("c2o: test: k8-hooks ok\n");
    end("k8-hooks");
}

/* K8 part b: the memory calls, pages on demand, big programs. */
static void test_vm(void) {
    begin();
    uint64_t before = pmm_free_pages();
    wait_full(spawnx("/bin/vmtest", B("vmtest"), 0, 0, 0, 0), 0, 0, "vmtest");
    /* 1 GiB mapped in a 512 MiB machine: only the touched pages are made. */
    wait_full(spawnx("/bin/vmtest", B("vmtest\0big"), 0, 0, 0, 0), 0, 0, "vmtest big");
    /* A program file over 6 MiB: /bin/bigprog plus padding, in /tmp. */
    void *prog;
    size_t plen;
    struct file *out;
    check(vfs_read_file("/", "/bin/bigprog", 12, kmalloc_max(), &prog, &plen) == 0, "read bigprog");
    check(vfs_open_mode("/", "/tmp/bigprog", 12, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0755, &out) == 0, "create /tmp/bigprog");
    struct iobuf io = IOBUF_KERNEL(prog);
    check(vfs_write(out, &io, plen) == (long)plen, "write bigprog");
    uint8_t *pad = kmalloc(C2O_IO_MAX);
    check(pad != 0, "kmalloc");
    memset(pad, 0xa5, C2O_IO_MAX);
    for (int i = 0; i < (6 << 20) / C2O_IO_MAX; i++) {
        struct iobuf pio = IOBUF_KERNEL(pad);
        check(vfs_write(out, &pio, C2O_IO_MAX) == C2O_IO_MAX, "pad bigprog");
    }
    vfs_close(out);
    kfree(pad);
    kfree(prog);
    wait_full(spawnx("/tmp/bigprog", B("/tmp/bigprog"), 0, 0, 0, 0), 0, 0, "bigprog over 6 MiB");
    check(vfs_unlink("/", "/tmp/bigprog", 12) == 0, "remove /tmp/bigprog");
    check(vm_view_pages() == 0, "the file view window is empty again");
    check(pmm_free_pages() == before, "pages back after each program");
    kprintf("c2o: test: mmap, munmap, mprotect, demand-zero, guard pages, file mappings, a 6 MiB program file\n");
    end("user-vm");
}

void ktest_exec(const char *name) {
    int all = !strcmp(name, "k8-all");
    if (all || !strcmp(name, "user-env")) test_env();
    if (all || !strcmp(name, "user-pie")) test_pie();
    if (all || !strcmp(name, "k8-hooks")) test_hooks();
    if (all || !strcmp(name, "user-vm")) test_vm();
    if (all) kprintf("c2o: test: k8-all ok\n");
}
