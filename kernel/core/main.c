/* C2O kernel entry from start.S. */
#include "driver.h"
#include "fdt.h"
#include "kernel.h"
#include "irq.h"
#include "psci.h"
#include "sysreg.h"
#include "timer.h"

int trap_frame_selftest(void);
int irq_frame_selftest(volatile uint64_t *counter, uint64_t until);
extern int trap_test_mode;

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);
extern char __kernel_start[], __kernel_end[];

#define DTB_MAX_SIZE (2u << 20)   /* the arm64 boot protocol's limit */

static uint64_t sysreg_midr(void) { uint64_t v; __asm__("mrs %0, midr_el1" : "=r"(v)); return v; }
static uint64_t sysreg_mpidr(void) { uint64_t v; __asm__("mrs %0, mpidr_el1" : "=r"(v)); return v; }

static int contains(const char *hay, uint32_t len, const char *needle) {
    size_t n = strlen(needle);
    for (uint32_t i = 0; i + n <= len; i++)
        if (!memcmp(hay + i, needle, n)) return 1;
    return 0;
}

/* Boot-time test hooks from the kernel command line (c2o.test=...). */
static void run_test_hooks(const struct fdt *f) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len;
    const char *args = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    if (!args) return;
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
    if (contains(args, len, "c2o.test=uart-irq")) {
        uint64_t start = counter_now(), limit = counter_freq() * 5;
        int c = -1;
        while (c < 0 && counter_now() - start < limit) {
            wfi();
            c = console_trygetc();
        }
        if (c < 0) panic("uart-irq: nothing arrived");
        kprintf("c2o: test: uart interrupt got '%c'\n", c);
    }
}

static struct fdt boot_fdt;

void kmain(void *dtb, uint64_t entry_el) {
    /* C++ global constructors: drivers register themselves here. */
    for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++)
        (*ctor)();

    uintptr_t d = (uintptr_t)dtb;
    if (!d || (d & 7)) early_panic("device tree pointer in x0 is NULL or not 8-byte aligned");
    if (d < (uintptr_t)__kernel_end && d + 40 > (uintptr_t)__kernel_start)
        early_panic("device tree overlaps the kernel");
    uint32_t total = fdt_total_size(dtb);
    if (!total || fdt_open(&boot_fdt, dtb, DTB_MAX_SIZE) != 0)
        early_panic("no usable device tree in x0");
    if (d < (uintptr_t)__kernel_end && d + total > (uintptr_t)__kernel_start)
        early_panic("device tree overlaps the kernel");

    drivers_probe(&boot_fdt);
    if (!console_ready()) early_panic("no console found in the device tree");

    kprintf("Hello from C2O\n");
    kprintf("c2o: entered at EL%lu, running at EL%lu\n", (unsigned long)entry_el,
            (unsigned long)current_el());
    if (current_el() != 1) panic("kernel must run at EL1");
    kprintf("c2o: cpu id midr 0x%lx mpidr 0x%lx\n", (unsigned long)sysreg_midr(),
            (unsigned long)sysreg_mpidr());
    kprintf("c2o: device tree at %p, %u bytes\n", dtb, total);

    int mem = fdt_find_path(&boot_fdt, "/memory");
    uint64_t base, size;
    if (mem < 0 || fdt_reg(&boot_fdt, mem, 0, &base, &size) != 0)
        panic("no /memory node in the device tree");
    kprintf("c2o: memory %p + %lu MiB\n", (void *)base, (unsigned long)(size >> 20));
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

    run_test_hooks(&boot_fdt);

    irq_disable_local();
    kprintf("c2o: powering off (psci %s)\n", psci_method());
    psci_system_off();
}
