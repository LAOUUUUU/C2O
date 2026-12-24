/* C2O kernel entry from start.S. */
#include "c2fs.h"
#include "disk_boot.h"
#include "display.h"
#include "input.h"
#include "driver.h"
#include "fdt.h"
#include "harden.h"
#include "kernel.h"
#include "ktest.h"
#include "pci.h"
#include "virtio_pci.h"
#include "blk.h"
#include "p9.h"
#include "smp.h"
#include "thread.h"
#include "irq.h"
#include "memory.h"
#include "netk.h"
#include "vm.h"
#include "psci.h"
#include "panic.h"
#include "process.h"
#include "sysreg.h"
#include "random.h"
#include "timer.h"
#include "pmm.h"
#include "tty.h"
#include "vfs.h"

int trap_frame_selftest(void);
int irq_frame_selftest(volatile uint64_t *counter, uint64_t until);
extern int trap_test_mode;
void kmain(uint64_t dtb_phys, uint64_t entry_el);

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);
extern char __kernel_start[], __kernel_end[], __stack_guard[];

#define DTB_MAX_SIZE (2u << 20)   /* the arm64 boot protocol's limit */

static uint64_t sysreg_midr(void) { uint64_t v; __asm__("mrs %0, midr_el1" : "=r"(v)); return v; }
static uint64_t sysreg_mpidr(void) { uint64_t v; __asm__("mrs %0, mpidr_el1" : "=r"(v)); return v; }

static int contains(const char *hay, uint32_t len, const char *needle) {
    size_t n = strlen(needle);
    for (uint32_t i = 0; i + n <= len; i++)
        if (!memcmp(hay + i, needle, n)) return 1;
    return 0;
}

/* Boot-time test hooks from the kernel command line (c2o.test=...).
 * Returns 1 if any test was asked for (then no init runs). */
/* Tests that must run before the drivers claim the devices. */
static void pci_early_hooks(const struct fdt *f) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len;
    const char *args = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    if (args && contains(args, len, "c2o.test=intx-observe")) ktest_pci(f, "intx-observe");
    if (args && contains(args, len, "c2o.test=msix-observe")) ktest_pci(f, "msix-observe");
    if (args && contains(args, len, "c2o.test=msix-refuse-config")) virtio_pci_refuse = 1;
    if (args && contains(args, len, "c2o.test=msix-refuse-q0")) virtio_pci_refuse = 2;
    if (args && contains(args, len, "c2o.test=msix-refuse-q1")) virtio_pci_refuse = 4;
}

static int run_test_hooks(const struct fdt *f) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len;
    const char *args = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    if (!args || !contains(args, len, "c2o.test=")) return 0;
    /* The panic QR code (tests/boot/run.sh decodes it): a plain panic, one
     * with the console lock held, and a fault inside the QR code itself
     * (one line, then halt). Longer names first: "panic" is in them. */
    if (contains(args, len, "c2o.test=panic-qr-nested")) {
        kprintf("c2o: test: panic-qr-nested\n");
        panic_qr_test_nested = 1;
        panic("deliberate panic, then a fault while making its QR code");
    }
    if (contains(args, len, "c2o.test=panic-qr-long")) {
        static char x[1500];             /* over PANIC_MSG_MAX: cut in the code, flag 2 */
        memset(x, 'x', sizeof x - 1);
        kprintf("c2o: test: panic-qr-long\n");
        panic("long message: %s.", x);
    }
    if (contains(args, len, "c2o.test=panic-qr-locked")) {
        kprintf("c2o: test: panic-qr-locked\n");
        console_test_panic_locked();
    }
    if (contains(args, len, "c2o.test=panic")) {
        kprintf("c2o: test: panic\n");
        panic("deliberate panic for the panic QR test (%s, %d)", "c2o.test=panic", 42);
    }
    if (contains(args, len, "c2o.test=brk")) {
        kprintf("c2o: test: brk\n");
        __asm__ volatile("brk #1000");
    }
    if (contains(args, len, "c2o.test=udf")) {
        kprintf("c2o: test: udf\n");
        __asm__ volatile("udf #0");
    }
    if (contains(args, len, "c2o.test=abort")) {
        kprintf("c2o: test: abort\n");
        (void)*(volatile uint64_t *)0x0000ff0000000000ull;   /* beyond any RAM */
    }
    if (contains(args, len, "c2o.test=null")) {
        kprintf("c2o: test: null\n");
        (void)*(volatile uint64_t *)0;
    }
    if (contains(args, len, "c2o.test=wx-text")) {
        kprintf("c2o: test: write to kernel text\n");
        *(volatile uint32_t *)(uintptr_t)&kmain = 0;
    }
    if (contains(args, len, "c2o.test=wx-rodata")) {
        static const char msg[] = "read only";
        kprintf("c2o: test: write to rodata\n");
        *(volatile char *)(uintptr_t)msg = 'X';
    }
    if (contains(args, len, "c2o.test=wx-data")) {
        static uint32_t code[1] = { 0xd65f03c0 };   /* ret */
        kprintf("c2o: test: run kernel data\n");
        ((void (*)(void))(uintptr_t)code)();
    }
    if (contains(args, len, "c2o.test=stack-guard")) {
        kprintf("c2o: test: stack guard\n");
        (void)*(volatile uint64_t *)(uintptr_t)__stack_guard;
    }
    if (contains(args, len, "c2o.test=frame")) {
        trap_test_mode = 1;
        int bad = trap_frame_selftest();
        if (bad) panic("trap frame: %d registers wrong after BRK", bad);
        volatile uint64_t *irqs = timer_interrupt_counter();
        bad = irq_frame_selftest(irqs, *irqs + 5);
        if (bad) panic("trap frame: %d registers changed across interrupts", bad);
        trap_test_mode = 0;
        kprintf("c2o: test: trap frame ok\n");
    }
    static const char *const sched_tests[] = { "threads", "preempt", "smp-lock", "lock-order",
                                               "stack-overflow" };
    for (unsigned i = 0; i < sizeof sched_tests / sizeof sched_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(sched_tests[i]);
        memcpy(want + n, sched_tests[i], m + 1);
        if (contains(args, len, want)) ktest_sched(sched_tests[i]);
    }
    static const char *const user_tests[] = { "user-hello", "user-syscalls", "user-gate", "user-fault",
                                              "user-badptr", "user-fp", "user-two", "user-pers",
                                              "user-repeat", "user-preempt", "user-regs",
                                              "user-limit", "user-exec", "user-args", "user-orphans",
                                              "user-all" };
    for (unsigned i = 0; i < sizeof user_tests / sizeof user_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(user_tests[i]);
        memcpy(want + n, user_tests[i], m + 1);
        if (contains(args, len, want)) ktest_user(user_tests[i]);
    }
    if (contains(args, len, "c2o.test=uart-irq")) {
        /* A typed line, through the GIC, the line discipline and a
         * blocked reader's wakeup. */
        char line[8] = { 0 };
        struct iobuf io = IOBUF_KERNEL(line);
        long n = tty_read(&io, sizeof line - 1);
        if (n < 1) panic("uart-irq: read gave %ld", n);
        kprintf("c2o: test: uart interrupt got '%c'\n", line[0]);
    }
    static const char *const fs_tests[] = { "fs-kernel", "user-fs", "user-tty", "shell", "fs-all" };
    for (unsigned i = 0; i < sizeof fs_tests / sizeof fs_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(fs_tests[i]);
        memcpy(want + n, fs_tests[i], m + 1);
        if (contains(args, len, want)) ktest_fs(fs_tests[i]);
    }
    static const char *const pack_tests[] = { "module-kernel", "pack-kernel", "pack-shell", "pack-all",
                                              "module-wx-text", "module-wx-rodata", "module-wx-data",
                                              "pack-stress" };
    for (unsigned i = 0; i < sizeof pack_tests / sizeof pack_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(pack_tests[i]);
        memcpy(want + n, pack_tests[i], m + 1);
        if (contains(args, len, want)) ktest_pack(pack_tests[i]);
    }
    static const char *const exec_tests[] = { "user-env", "user-pie", "k8-hooks", "user-vm", "k8-all" };
    for (unsigned i = 0; i < sizeof exec_tests / sizeof exec_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(exec_tests[i]);
        memcpy(want + n, exec_tests[i], m + 1);
        if (contains(args, len, want)) ktest_exec(exec_tests[i]);
    }
    static const char *const harden_tests[] = { "pan", "pauth-cpus", "pauth-ret" };
    for (unsigned i = 0; i < sizeof harden_tests / sizeof harden_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(harden_tests[i]);
        memcpy(want + n, harden_tests[i], m + 1);
        if (contains(args, len, want)) ktest_harden(harden_tests[i]);
    }
    static const char *const k9_tests[] = { "uthreads", "futex", "signals", "pipes", "k9-hooks", "k9-stress", "k9-all" };
    for (unsigned i = 0; i < sizeof k9_tests / sizeof k9_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(k9_tests[i]);
        memcpy(want + n, k9_tests[i], m + 1);
        if (contains(args, len, want)) ktest_k9(k9_tests[i]);
    }
    static const char *const k11a_tests[] = { "shm-objects", "shm-stress", "k11a-all" };
    for (unsigned i = 0; i < sizeof k11a_tests / sizeof k11a_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(k11a_tests[i]);
        memcpy(want + n, k11a_tests[i], m + 1);
        if (contains(args, len, want)) ktest_k11a(k11a_tests[i]);
    }
    static const char *const k10_tests[] = { "k10-fs", "k10-time", "k10-random", "k10-place", "k10-unseeded", "k10-all" };
    for (unsigned i = 0; i < sizeof k10_tests / sizeof k10_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(k10_tests[i]);
        memcpy(want + n, k10_tests[i], m + 1);
        if (contains(args, len, want)) ktest_k10(k10_tests[i]);
    }
    if (contains(args, len, "c2o.test=permissions")) ktest_u1();
    if (contains(args, len, "c2o.test=net")) ktest_net(f, contains(args, len, "c2o.test=net-once"));
    if (contains(args, len, "c2o.timing=strict")) ktest_k11b_strict();
    if (contains(args, len, "c2o.test=deadlines")) ktest_k11b("deadlines");
    if (contains(args, len, "c2o.test=timer-fds")) ktest_k11b("timer-fds");
    if (contains(args, len, "c2o.test=wait-many")) ktest_k11b("wait-many");
    if (contains(args, len, "c2o.test=channels")) ktest_k11b("channels");
    if (contains(args, len, "c2o.test=urgent")) ktest_k11b("urgent");
    static const char *const disk_tests[] = { "disk-write", "disk-read", "disk-rw", "disk-ro", "disk-two", "disk-none",
                                                 "disk-pressure", "disk-dead", "disk-ioerr", "disk-9p-rw", "disk-9p-ro",
                                                 "disk-9p-none", "disk-9p-two", "disk-gpt-backup", "disk-gpt-bad", "disk-gpt-ro", "disk-gpt-gap", "disk-cache", "disk-crash",
                                                 "disk-timeout", "disk-c2fs-ro", "disk-c2fs-fold", "disk-c2fs-badino",
                                                 "disk-c2fs-rw", "disk-c2fs-again", "disk-c2fs-dirty",
                                                 "disk-c2fs-replayed", "disk-c2fs-stress", "disk-c2fs-full",
                                                 "disk-c2fs-crash", "disk-mnt-df", "disk-mnt-busy",
                                                 "disk-mnt-cmds", "disk-pk-1", "disk-pk-2", "disk-pk-3",
                                                 "disk-gpt-ok" };
    for (unsigned i = 0; i < sizeof disk_tests / sizeof disk_tests[0]; i++) {
        char want[40] = "c2o.test=";
        size_t n = strlen(want), m = strlen(disk_tests[i]);
        memcpy(want + n, disk_tests[i], m + 1);
        if (contains(args, len, want)) ktest_disk(disk_tests[i]);
    }
    if (contains(args, len, "c2o.test=pci-observe")) ktest_pci(f, "pci-observe");
    if (contains(args, len, "c2o.test=pci-enum")) ktest_pci(f, "pci-enum");
    if (contains(args, len, "c2o.test=bridge-observe")) ktest_pci(f, "bridge-observe");
    if (contains(args, len, "c2o.test=virtio-pci")) ktest_pci(f, "virtio-pci");
    return 1;
}

/* The first program, /bin/sh. When it ends, the kernel reaps what's left
 * and powers off. */
void run_init(void) {
    uint64_t free0 = pmm_free_pages(), files0 = ramfs_data_pages();
    static const char args[] = "sh";
    int pid = process_spawn("/bin/sh", args, sizeof args, 0);
    if (pid <= 0) panic("init: can't start /bin/sh (%d)", pid);
    process_set_init(pid);
    kprintf("c2o: init: /bin/sh started (pid %d)\n", pid);
    int st;
    if (process_wait(pid, &st, 0) != pid) panic("init: can't wait for /bin/sh");
    int orphans = process_reap_kernel_children();
    uint64_t now = pmm_free_pages(), files = ramfs_data_pages();
    long kept = (long)(free0 - now);
    if (kept == 0)
        kprintf("c2o: init: ended with status %d, %d orphan%s reaped, all pages back\n", st, orphans,
                orphans == 1 ? "" : "s");
    else
        kprintf("c2o: init: ended with status %d, %d orphan%s reaped, %ld pages kept (%ld in new file data)\n",
                st, orphans, orphans == 1 ? "" : "s", kept, (long)(files - files0));
}

static struct fdt boot_fdt;

void kmain(uint64_t dtb_phys, uint64_t entry_el) {
    /* C++ global constructors: drivers register themselves here. */
    for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++)
        (*ctor)();

    if (!dtb_phys || (dtb_phys & 7)) early_panic("device tree pointer in x0 is NULL or not 8-byte aligned");
    /* The boot tables map RAM from 1 to 2 GiB; the device tree must be there. */
    if (dtb_phys < 0x40000000ull || dtb_phys + 40 > 0x80000000ull)
        early_panic("device tree outside the first GiB of RAM");
    void *dtb = (void *)(uintptr_t)phys_to_virt(dtb_phys);
    if (fdt_total_size(dtb) && dtb_phys + fdt_total_size(dtb) > 0x80000000ull)
        early_panic("device tree runs past the first GiB of RAM");
    uintptr_t d = (uintptr_t)dtb;
    if (d < (uintptr_t)__kernel_end && d + 40 > (uintptr_t)__kernel_start)
        early_panic("device tree overlaps the kernel");
    uint32_t total = fdt_total_size(dtb);
    if (!total || fdt_open(&boot_fdt, dtb, DTB_MAX_SIZE) != 0)
        early_panic("no usable device tree in x0");
    if (d < (uintptr_t)__kernel_end && d + total > (uintptr_t)__kernel_start)
        early_panic("device tree overlaps the kernel");

    drivers_probe(&boot_fdt);
    if (!console_ready()) early_panic("no console found in the device tree");
    panic_qr_init(&boot_fdt);

    kprintf("Hello from C2O\n");
    kprintf("c2o: entered at EL%lu, running at EL%lu\n", (unsigned long)entry_el,
            (unsigned long)current_el());
    if (current_el() != 1) panic("kernel must run at EL1");
    kprintf("c2o: cpu id midr 0x%lx mpidr 0x%lx\n", (unsigned long)sysreg_midr(),
            (unsigned long)sysreg_mpidr());
    harden_report();
    kprintf("c2o: kernel at %p, device tree at %p, %u bytes\n", (void *)__kernel_start,
            (void *)dtb_phys, total);

    if (memory_init(&boot_fdt, dtb, total) != 0) panic("no usable memory in the device tree");
    if (memory_selftest() != 0) panic("page allocator self-test failed");
    kprintf("c2o: pmm ok\n");
    if (vm_init() != 0) panic("can't build the kernel page tables");
    memory_finish();
    kprintf("c2o: mmu: kernel tables on (text RX, rodata R, data RW, RAM linear map, null guard)\n");
    kprintf("c2o: c++ constructors ran, %d driver%s registered\n", driver_count(),
            driver_count() == 1 ? "" : "s");

    if (psci_init(&boot_fdt) != 0) panic("no PSCI in the device tree");
    uint32_t pv = psci_version();
    if (pv & 0x80000000u) kprintf("c2o: psci version unknown (%s)\n", psci_method());
    else kprintf("c2o: psci %u.%u (%s)\n", pv >> 16, pv & 0xffff, psci_method());

    if (!irq_has_chip()) panic("no interrupt controller started (need a GICv3)");
    irq_enable_local();
    if (timer_selftest() != 0) panic("timer ticks don't match the counter");
    kprintf("c2o: timer ok\n");

    sched_init();
    kprintf("c2o: sched: on (%d ms slices)\n", SCHED_SLICE_TICKS * 1000 / TIMER_HZ);
    smp_start(&boot_fdt);
    process_init();
    vfs_init();
    pci_init(&boot_fdt);       /* G-utm P1: the PCI host bridge, BARs placed (decision 028) */
    pci_early_hooks(&boot_fdt); /* G-utm P3: c2o.test=intx-observe, before any driver */
    display_init(&boot_fdt);   /* G1-G2: virtio-gpu or ramfb, the boot frame */
    input_init(&boot_fdt);     /* G3: virtio-input keyboards, mice, tablets */
    random_start_devices();    /* K10: virtio-rng, jitter if still unseeded, the boot line */
    virtio_blk_start_all();    /* disk lane D1: /dev/vd0... (decision 027) */
    virtio_9p_start_all();     /* disk lane D7: the host's folder at /host */

    netk_init();               /* N1: the network stack (decision 034) */
    virtio_net_start_all();    /* net0... */
    netk_start(&boot_fdt);     /* c2o.net=, and the thread that feeds it */

    disk_boot_option(&boot_fdt);
    if (!run_test_hooks(&boot_fdt)) {
        disk_boot();           /* disk lane D6: /data from the c2o-data partition, packs on it */
        run_init();
    }

    c2fs_power_off();          /* disk lane D5: every read-write c2fs volume closed cleanly */
    irq_disable_local();
    kprintf("c2o: powering off (psci %s)\n", psci_method());
    psci_system_off();
}
