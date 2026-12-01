/* Boot tests for PAN and pointer authentication (c2o.test=pan, pauth-cpus,
 * pauth-ret). Our own code. pan and pauth-ret end in a deliberate fault
 * report; pauth-cpus powers off normally. On a CPU without the feature
 * each says so and checks nothing. */
#include "c2o_abi.h"
#include "harden.h"
#include "kernel.h"
#include "ktest.h"
#include "percpu.h"
#include "pmm.h"
#include "process.h"
#include "psci.h"
#include "sysreg.h"
#include "thread.h"
#include "trap.h"
#include "uaccess.h"

/* Which EL0-entry probe runs (trap.c calls ktest_el0_entry while this is
 * non-zero). A mode, not a function pointer: a stray kernel write here can
 * only start a test probe, never call an address of its choosing. */
volatile int ktest_el0_mode;
enum { EL0_OFF, EL0_PAN, EL0_PAC };

/* What each CPU sees, from a thread pinned to it. */
static struct {
    int ran, pan, enia;
    uint64_t sig;
} seen[MAX_CPUS];

static int look(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    seen[id].pan = pan_on();
    seen[id].enia = (int)((read_sysreg(sctlr_el1) >> 31) & 1);
    seen[id].sig = pac_sign(C2O_PAC_PTR, C2O_PAC_MOD);
    seen[id].ran = 1;
    return 0;
}

/* Run look() on every online CPU; returns how many ran. */
static unsigned look_everywhere(void) {
    unsigned n = 0;
    for (unsigned id = 0; id < MAX_CPUS; id++) {
        seen[id].ran = 0;
        struct thread *t = thread_create("harden", look, (void *)(uintptr_t)id, (int)id);
        if (!t) continue;
        if (thread_join(t, 0) != 0 || !seen[id].ran) panic("harden test: cpu %u didn't run", id);
        n++;
    }
    return n;
}

static int spawn(const char *path, const char *args, size_t len) {
    int pid = process_spawn(path, args, len, 0);
    if (pid <= 0) panic("harden test: can't start %s (%d)", path, pid);
    return pid;
}

/* ---- pan ---- */

static volatile int pan_pid;

/* First entry from the test's process: uaccess must still read its memory;
 * a plain load of the same address must fault (PSTATE.PAN set by the
 * exception entry, SCTLR_EL1.SPAN = 0). */
static void pan_probe(struct trap_frame *f) {
    struct process *p = process_current();
    if (!p || p->pid != pan_pid) return;   /* later entries retry until the pid is known */
    ktest_el0_mode = EL0_OFF;
    if (!pan_on()) panic("pan: PSTATE.PAN clear on entry from EL0");
    uint32_t insn;
    if (copy_from_user(&p->vm.pt, &insn, f->elr, 4)) panic("pan: copy_from_user failed at %p", (void *)f->elr);
    kprintf("c2o: test: pan: copy_from_user read the user code at %p (0x%08x)\n", (void *)f->elr, insn);
    kprintf("c2o: test: pan: now loading it directly, which must fault\n");
    uint32_t direct = *(volatile uint32_t *)(uintptr_t)f->elr;
    panic("pan: the kernel loaded user memory directly (0x%08x) without a fault", direct);
}

static void test_pan(void) {
    if (!pan_level()) {
        kprintf("c2o: test: pan: no PAN on this cpu, nothing to check\n");
        return;
    }
    unsigned n = look_everywhere(), on = 0;
    for (unsigned id = 0; id < MAX_CPUS; id++)
        if (seen[id].ran && seen[id].pan) on++;
    if (on != n) panic("pan: PSTATE.PAN set on only %u of %u cpus", on, n);
    kprintf("c2o: test: pan: on at EL1 on %u cpu%s\n", n, n == 1 ? "" : "s");
    static const char args[] = "spin\0" "3000";
    pan_pid = -1;
    ktest_el0_mode = EL0_PAN;
    pan_pid = spawn("/bin/spin", args, sizeof args);
    int st;
    process_wait(pan_pid, &st, 0);
    panic("pan: the probe never ran (status %d)", st);
}

/* ---- pauth-cpus ---- */

static volatile int pac_got;
static volatile uint64_t pac_user[2], pac_kernel, pac_in_trap;

/* pacuser's getpid with the marker in x2 (the marker, not the pid: the
 * child may get here before process_spawn has returned its pid). Also
 * signs here, inside the trap from EL0: the vectors must have put the
 * kernel's key back. */
static void pac_probe(struct trap_frame *f) {
    if ((f->esr >> 26) != EC_SVC64 || f->x[8] != SYS_GETPID || f->x[2] != C2O_PAC_MAGIC) return;
    pac_user[0] = f->x[0];
    pac_user[1] = f->x[1];
    pac_in_trap = pac_sign(C2O_PAC_PTR, C2O_PAC_MOD);
    pac_got = 1;
    ktest_el0_mode = EL0_OFF;
}

void ktest_el0_entry(struct trap_frame *f) {
    if (ktest_el0_mode == EL0_PAN) pan_probe(f);
    else if (ktest_el0_mode == EL0_PAC) pac_probe(f);
}

static void test_pauth_cpus(void) {
    if (!pauth_level()) {
        kprintf("c2o: test: pauth: no pointer authentication on this cpu, nothing to check\n");
        return;
    }
    uint64_t free0 = pmm_free_pages();
    unsigned n = look_everywhere(), good = 0;
    uint64_t sig = 0;
    for (unsigned id = 0; id < MAX_CPUS; id++) {
        if (!seen[id].ran) continue;
        if (!seen[id].enia) panic("pauth: SCTLR_EL1.EnIA clear on cpu %u", id);
        if (seen[id].sig == C2O_PAC_PTR) panic("pauth: cpu %u signs nothing", id);
        if (!sig) sig = seen[id].sig;
        if (seen[id].sig != sig)
            panic("pauth: cpu %u signs with another key (%p, cpu 0 %p)", id, (void *)seen[id].sig, (void *)sig);
        good++;
    }
    kprintf("c2o: test: pauth: kernel key on %u of %u cpus, one signature %p\n", good, n, (void *)sig);

    /* EL0 must sign with its own key: never the kernel's, and the same one
     * after a trip through the kernel. */
    static const char args[] = "pacuser";
    pac_got = 0;
    pac_kernel = sig;
    ktest_el0_mode = EL0_PAC;
    int pid = spawn("/bin/pacuser", args, sizeof args);
    int st;
    if (process_wait(pid, &st, 0) != pid) panic("pauth: can't wait for pacuser");
    ktest_el0_mode = EL0_OFF;
    if (!pac_got) panic("pauth: pacuser never reported (status %d)", st);
    if (st != 0) panic("pauth: pacuser ended with %d", st);
    if (pac_user[0] == C2O_PAC_PTR) panic("pauth: EL0 signs nothing (EnIA covers EL0 too)");
    if (pac_user[0] != pac_user[1]) panic("pauth: EL0's key changed across a system call");
    if (pac_user[0] == sig) panic("pauth: EL0 signs with the kernel's key");
    if (pac_in_trap != sig)
        panic("pauth: inside a trap from EL0 the kernel signs with another key (%p, want %p)",
              (void *)pac_in_trap, (void *)sig);
    kprintf("c2o: test: pauth: a trap from EL0 runs on the kernel's key\n");
    kprintf("c2o: test: pauth: EL0 signs with its own key (%p), not the kernel's\n", (void *)pac_user[0]);
    process_reap_kernel_children();
    if (process_count() || pmm_free_pages() != free0) panic("pauth: pages or processes left over");
    kprintf("c2o: test: pauth-cpus: all pages back\n");
}

/* ---- pauth-ret ---- */

/* Where the forged return lands when nothing checks it. */
static __attribute__((noinline, noreturn)) void gadget(void) {
    if (pauth_level())
        panic("pauth-ret: the forged return address was used (PAuth on this cpu, but unchecked)");
    kprintf("c2o: test: pauth-ret: forged return worked (no PAuth on this cpu)\n");
    kprintf("c2o: powering off (psci %s)\n", psci_method());
    psci_system_off();
}

/* Overwrite this function's own saved return address (the frame record's
 * x30, signed by its PACIASP) with gadget's plain address, as a stack
 * overflow would; its AUTIASP must then refuse it. */
static __attribute__((noinline)) void victim(void) {
    uint64_t *frame = __builtin_frame_address(0);
    kprintf("c2o: test: pauth-ret: saved return %p, overwriting it with %p\n", (void *)frame[1],
            (void *)(uintptr_t)gadget);
    frame[1] = (uint64_t)(uintptr_t)gadget;
    __asm__ volatile("" : : : "memory");
}

static void test_pauth_ret(void) {
    kprintf("c2o: test: pauth-ret: pauth %s\n", pauth_on() ? "on" : "off");
    victim();
    panic("pauth-ret: victim returned normally");
}

void ktest_harden(const char *name) {
    if (!strcmp(name, "pan")) test_pan();
    else if (!strcmp(name, "pauth-cpus")) test_pauth_cpus();
    else if (!strcmp(name, "pauth-ret")) test_pauth_ret();
}
