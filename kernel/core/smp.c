/* SMP bring-up. Our own code, written from PSCI (Arm DEN 0022, CPU_ON)
 * and the GICv3 spec (SGIs). See docs/modules/smp.md. */
#include "irq.h"
#include "kernel.h"
#include "percpu.h"
#include "psci.h"
#include "smp.h"
#include "sysreg.h"
#include "thread.h"
#include "timer.h"
#include "vm.h"

extern char __exc_slots[];
void secondary_entry(void);
__attribute__((noreturn)) void secondary_main(struct cpu *c);

/* What a starting CPU reads with its MMU off (start.S secondary_entry). */
struct smp_boot {
    uint64_t ttbr1, tcr, mair, stack_top, cpu;
} __attribute__((aligned(64)));

static struct smp_boot boot_args[MAX_CPUS];
static volatile unsigned online = 1;

struct cpu *cpu_by_id(unsigned id) {
    if (id >= MAX_CPUS) return 0;
    return (struct cpu *)(uintptr_t)(__exc_slots + (id + 1) * STACK_SLOT - CPU_AREA);
}

unsigned cpus_online(void) { return __atomic_load_n(&online, __ATOMIC_ACQUIRE); }

int cpu_id(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n msr daifset, #2" : "=r"(daif) : : "memory");
    int id = (int)this_cpu()->id;
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");
    return id;
}

/* SGI_WAKE: an idle CPU leaves WFI and looks at the run queue. */
static void wake_ipi(void *unused) {
    (void)unused;
    struct cpu *c = this_cpu();
    c->ipis = c->ipis + 1;
    c->need_resched = 1;
}

/* SGI_STOP: another CPU panicked. */
static void stop_ipi(void *unused) {
    (void)unused;
    stop_this_cpu();
}

/* Write the struct back to memory: the new CPU reads it with caches off. */
static void clean_to_poc(const void *p, uint64_t len) {
    uint64_t ctr = read_sysreg(ctr_el0);
    uint64_t line = 4ull << ((ctr >> 16) & 0xf);
    for (uint64_t a = (uint64_t)p & ~(line - 1); a < (uint64_t)p + len; a += line)
        __asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
    __asm__ volatile("dsb sy" : : : "memory");
}

void secondary_main(struct cpu *c) {
    if (irq_cpu_init() != 0) panic("cpu %u: no interrupt interface", c->id);
    if (timer_cpu_init() != 0) panic("cpu %u: no timer", c->id);
    kprintf("c2o: smp: cpu %u up (mpidr 0x%lx)\n", c->id, (unsigned long)c->mpidr);
    __atomic_add_fetch(&online, 1, __ATOMIC_ACQ_REL);   /* counted before it's seen */
    __atomic_store_n(&c->online, 1, __ATOMIC_RELEASE);
    sched_cpu_run();
}

int smp_start(const struct fdt *f) {
    struct cpu *boot = this_cpu();
    boot->mpidr = read_sysreg(mpidr_el1) & 0xff00ffffffull;
    if (irq_register(SGI_WAKE, IRQ_EDGE, wake_ipi, 0) || irq_register(SGI_STOP, IRQ_EDGE, stop_ipi, 0))
        panic("smp: can't register the IPIs");

    uint64_t ids[32];
    int n = fdt_cpu_ids(f, ids, 32);
    unsigned next = 1;
    uint64_t tcr = read_sysreg(tcr_el1) & ~(1ull << 7);   /* EPD0 off for the jump */
    for (int i = 0; i < n; i++) {
        uint64_t id = ids[i] & 0xff00ffffffull;
        if (id == boot->mpidr) continue;
        if (next == MAX_CPUS) {
            kprintf("c2o: smp: more than %d cpus, cpu 0x%lx stays off\n", MAX_CPUS, (unsigned long)id);
            continue;
        }
        struct cpu *c = cpu_by_id(next);
        c->id = next;
        c->mpidr = id;
        c->idle = sched_new_idle(next);
        if (!c->idle) panic("smp: no stack for cpu %u", next);
        struct smp_boot *a = &boot_args[next];
        a->ttbr1 = read_sysreg(ttbr1_el1);
        a->tcr = tcr;
        a->mair = read_sysreg(mair_el1);
        a->stack_top = (uintptr_t)c->idle;   /* its stack starts below the struct */
        a->cpu = (uintptr_t)c;
        clean_to_poc(a, sizeof *a);
        clean_to_poc(c, sizeof *c);
        int r = psci_cpu_on(ids[i], virt_to_phys((uint64_t)secondary_entry), virt_to_phys((uint64_t)a));
        if (r != 0) {
            kprintf("c2o: smp: psci cpu_on for 0x%lx failed (%d)\n", (unsigned long)id, r);
            vm_stack_free(c->idle->slot);
            c->idle = 0;
            continue;
        }
        /* Wait up to a second for it to report in. */
        uint64_t start = counter_now();
        while (!__atomic_load_n(&c->online, __ATOMIC_ACQUIRE) && counter_now() - start < counter_freq())
            __asm__ volatile("yield");
        if (!c->online)   /* it may still come up later; its slot stays its own */
            kprintf("c2o: smp: cpu 0x%lx didn't come up within 1 s\n", (unsigned long)id);
        next++;
    }
    kprintf("c2o: smp: %u cpu%s online\n", cpus_online(), cpus_online() == 1 ? "" : "s");
    return (int)cpus_online();
}
