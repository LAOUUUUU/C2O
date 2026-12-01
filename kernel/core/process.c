/* User processes (process.h). Our own code, written from the Arm ARM
 * (TTBR0_EL1 with an ASID, TCR_EL1.EPD0, TLBI ASIDE1IS, DC CVAU / IC
 * IALLUIS for new code, ERET to EL0) and the ELF loader's exec_image.
 *
 * Locking: proc_lock guards the slots, pids, ASIDs, parents and states.
 * A process's page tables are touched only by its spawner (before its
 * thread exists), its own thread (system calls) and its reaper (after its
 * thread is dead and joined), so they need no lock while processes have
 * one thread each. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "elf.h"
#include "kernel.h"
#include "percpu.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "spinlock.h"
#include "sysreg.h"
#include "thread.h"
#include "trap.h"
#include "vm.h"

#define TCR_EPD0 (1ull << 7)
#define ASID_COUNT 256           /* TCR_EL1.AS = 0: 8-bit ASIDs; 0 is never given out */
#define PAGE 0x1000ull

_Static_assert(sizeof(struct trap_frame) == 288, "THREAD_USER_FRAME (thread.h) assumes 288");

void user_return(struct trap_frame *f);   /* vectors.S */

static struct spinlock proc_lock = SPINLOCK_INIT("proc", LOCK_RANK_PROC);
static struct process procs[PROC_MAX];
static uint8_t asid_used[ASID_COUNT];
static int next_pid = 1;

static uint64_t alloc_table(void) { return pmm_alloc(0); }
static void free_page(uint64_t pa) {
    if (pmm_free(pa, 0)) panic("process: freeing page %p failed", (void *)pa);
}

void process_init(void) {
    if (binfmt_register(&elf_binfmt) || personality_register(&native_personality) ||
        personality_register(&test_personality))
        panic("process: can't register the built-in formats");
    kprintf("c2o: proc: formats elf; personalities c2o (svc #0x%x), test (svc #0x%x)\n",
            native_personality.svc_imm, test_personality.svc_imm);
}

struct process *process_current(void) {
    struct thread *t = thread_current();
    return t ? t->proc : 0;
}

int process_count(void) {
    int n = 0;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++) n += procs[i].state != P_FREE;
    spin_unlock_irqrestore(&proc_lock, f);
    return n;
}

int process_alive(int pid) {
    int alive = 0;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++)
        if (procs[i].state == P_LIVE && procs[i].pid == pid) alive = 1;
    spin_unlock_irqrestore(&proc_lock, f);
    return alive;
}

/* A free slot with a pid and an ASID, in state P_NEW; 0 if none. */
static struct process *proc_alloc(void) {
    uint64_t f = spin_lock_irqsave(&proc_lock);
    struct process *p = 0;
    for (int i = 0; i < PROC_MAX && !p; i++)
        if (procs[i].state == P_FREE) p = &procs[i];
    int asid = 1;
    while (asid < ASID_COUNT && asid_used[asid]) asid++;
    if (!p || asid == ASID_COUNT) {
        spin_unlock_irqrestore(&proc_lock, f);
        return 0;
    }
    memset(p, 0, sizeof *p);
    asid_used[asid] = 1;
    p->asid = (uint16_t)asid;
    p->pid = next_pid++;
    p->state = P_NEW;
    spin_unlock_irqrestore(&proc_lock, f);
    return p;
}

/* Free everything a process holds. Its thread is gone (joined), so no CPU
 * walks its tables any more: every CPU that ran it switched to another
 * TTBR0 or turned TTBR0 walks off (proc_switch). Entries cached under its
 * ASID are invalidated on every CPU before the ASID and pages are reused. */
static void proc_free(struct process *p) {
    __asm__ volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb"
                     : : "r"((uint64_t)p->asid << 48) : "memory");
    if (p->pt.root) pt_free(&p->pt, free_page, 1);
    uint64_t f = spin_lock_irqsave(&proc_lock);
    asid_used[p->asid] = 0;
    p->state = P_FREE;
    spin_unlock_irqrestore(&proc_lock, f);
}

/* Make freshly written code visible to instruction fetch on every CPU:
 * clean each line of it to the point of unification (through the kernel's
 * alias; the data cache is physically addressed for this purpose), then,
 * once per program, invalidate every instruction cache (HVF runs on real
 * caches; TCG hides this). */
static void clean_dcache(uint64_t kva, uint64_t size) {
    uint64_t ctr = read_sysreg(ctr_el0);
    uint64_t line = 4ull << ((ctr >> 16) & 0xf);   /* DminLine, in words */
    for (uint64_t a = kva & ~(line - 1); a < kva + size; a += line)
        __asm__ volatile("dc cvau, %0" : : "r"(a) : "memory");
}

static void flush_icache(void) {
    __asm__ volatile("dsb ish\n ic ialluis\n dsb ish\n isb" : : : "memory");
}

/* Map one segment page by page: fresh zeroed pages, the file's bytes
 * copied in through the linear map. */
static int map_segment(struct process *p, const uint8_t *file, const struct exec_seg *s) {
    unsigned flags = PT_R | PT_U | (s->flags & SEG_W ? PT_W : 0) | (s->flags & SEG_X ? PT_X : 0);
    uint64_t lo = s->vaddr & ~(PAGE - 1), hi = (s->vaddr + s->memsz + PAGE - 1) & ~(PAGE - 1);
    uint64_t data_lo = s->vaddr, data_hi = s->vaddr + s->filesz;
    for (uint64_t va = lo; va < hi; va += PAGE) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) return C2O_ENOMEM;
        uint8_t *k = (uint8_t *)(uintptr_t)phys_to_virt(pa);
        memset(k, 0, PAGE);
        uint64_t a = va > data_lo ? va : data_lo, b = va + PAGE < data_hi ? va + PAGE : data_hi;
        if (a < b) memcpy(k + (a - va), file + s->offset + (a - s->vaddr), b - a);
        if (pt_map(&p->pt, va, pa, PAGE, flags)) {
            pmm_free(pa, 0);
            return C2O_ENOMEM;
        }
        if (flags & PT_X) clean_dcache((uint64_t)(uintptr_t)k, PAGE);
    }
    return 0;
}

/* The stack: USER_STACK_SIZE of fresh RW, never-executable pages under
 * USER_STACK_TOP. Nothing is mapped below it (the loader keeps programs
 * under USER_IMAGE_TOP), so running off the end faults. */
static int map_stack(struct process *p) {
    for (uint64_t va = USER_STACK_TOP - USER_STACK_SIZE; va < USER_STACK_TOP; va += PAGE) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) return C2O_ENOMEM;
        memset((void *)(uintptr_t)phys_to_virt(pa), 0, PAGE);
        if (pt_map(&p->pt, va, pa, PAGE, PT_R | PT_W | PT_U)) {
            pmm_free(pa, 0);
            return C2O_ENOMEM;
        }
    }
    return 0;
}

/* A new process's thread: build its first EL0 frame at the top of the
 * kernel stack and enter it. Its address space is already loaded: the
 * switch to this thread did that (proc_switch). */
static int user_start(void *arg) {
    struct process *p = arg;
    struct thread *t = thread_current();
    struct trap_frame *f = THREAD_USER_FRAME(t);
    irq_disable_local();
    memset(f, 0, sizeof *f);
    f->x[0] = p->arg;
    f->elr = p->entry;
    f->sp_el0 = USER_STACK_TOP;
    f->spsr = 0;                     /* EL0t, AArch64, interrupts on */
    user_return(f);
    panic("user_return came back");
}

int process_spawn(const char *name, uint64_t arg, struct process *parent) {
    const struct uprog *prog = uprog_find(name);
    if (!prog) return C2O_ENOENT;
    size_t len = (size_t)(prog->end - prog->start);
    const struct binfmt *fmt = binfmt_find(prog->start, len);
    if (!fmt) return C2O_ENOEXEC;
    struct exec_image img;
    int r = fmt->load(prog->start, len, &img);
    if (r) {
        kprintf("c2o: proc: %s: %s loader refused it (%d)\n", name, fmt->name, r);
        return C2O_ENOEXEC;
    }
    const struct personality *pers = personality_find(img.personality);
    if (!pers) {
        kprintf("c2o: proc: %s: no personality '%s'\n", name, img.personality);
        return C2O_ENOEXEC;
    }

    struct process *p = proc_alloc();
    if (!p) return C2O_ENOMEM;
    size_t n = strlen(name);
    if (n >= PROC_NAME_MAX) n = PROC_NAME_MAX - 1;
    memcpy(p->name, name, n);
    p->pers = pers;
    p->entry = img.entry;
    p->arg = arg;
    p->parent = parent;
    r = pt_init(&p->pt, alloc_table, KERNEL_VBASE) ? C2O_ENOMEM : 0;
    for (int i = 0; !r && i < img.nseg; i++) r = map_segment(p, prog->start, &img.seg[i]);
    if (!r) r = map_stack(p);
    __asm__ volatile("dsb ishst" : : : "memory");   /* tables visible to the walker */
    int pid = p->pid;
    if (!r) flush_icache();
    struct thread *t = r ? 0 : thread_create_proc(p->name, user_start, p, THREAD_ANY_CPU, p);
    if (!t) {
        proc_free(p);
        return r ? r : C2O_ENOMEM;
    }
    /* Only now may anyone wait for it (or reap it, if it ended already):
     * until then the slot is the spawner's. */
    uint64_t f = spin_lock_irqsave(&proc_lock);
    p->thread = t;
    if (p->state == P_NEW) p->state = P_LIVE;
    p->spawned = 1;
    spin_unlock_irqrestore(&proc_lock, f);
    return pid;
}

int process_wait(int pid, int *status) {
    struct process *me = process_current(), *p = 0;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX && !p; i++)
        if ((procs[i].state == P_LIVE || procs[i].state == P_ZOMBIE) && procs[i].pid == pid &&
            procs[i].parent == me && !procs[i].waited && procs[i].spawned)
            p = &procs[i];
    if (p) p->waited = 1;
    spin_unlock_irqrestore(&proc_lock, f);
    if (!p) return C2O_ECHILD;
    int code;
    if (thread_join(p->thread, &code)) panic("process %d: can't join its thread", pid);
    proc_free(p);
    if (status) *status = code;
    return pid;
}

int process_reap_kernel_children(void) {
    int n = 0;
    for (;;) {
        int pid = 0;
        uint64_t f = spin_lock_irqsave(&proc_lock);
        for (int i = 0; i < PROC_MAX && !pid; i++)
            if ((procs[i].state == P_LIVE || procs[i].state == P_ZOMBIE) && !procs[i].parent &&
                !procs[i].waited && procs[i].spawned)
                pid = procs[i].pid;
        spin_unlock_irqrestore(&proc_lock, f);
        if (!pid || process_wait(pid, 0) != pid) return n;
        n++;
    }
}

void process_exit(int code) {
    struct process *me = process_current();
    if (!me) panic("process_exit from a kernel thread");
    uint64_t f = spin_lock_irqsave(&proc_lock);
    me->state = P_ZOMBIE;
    for (int i = 0; i < PROC_MAX; i++)        /* the kernel adopts the children */
        if (procs[i].state != P_FREE && procs[i].parent == me) procs[i].parent = 0;
    spin_unlock_irqrestore(&proc_lock, f);
    thread_exit(code);
}

void process_kill(int status) { process_exit(status); }

/* Scheduler lock held, interrupts masked, about to switch prev -> next. */
void proc_switch(struct thread *prev, struct thread *next) {
    struct process *a = prev->proc, *b = next->proc;
    if (a) {
        fpsimd_save(&a->fp);
        a->tpidr = read_sysreg(tpidr_el0);
    }
    if (b) {
        fpsimd_load(&b->fp);
        write_sysreg(tpidr_el0, b->tpidr);
        write_sysreg(tpidrro_el0, 0);
        write_sysreg(ttbr0_el1, b->pt.root | (uint64_t)b->asid << 48);
        write_sysreg(tcr_el1, read_sysreg(tcr_el1) & ~TCR_EPD0);
        isb();
    } else {
        /* A kernel thread: no walks through a user's tables, so a process
         * that ends can be freed once its thread is off the CPU. */
        write_sysreg(tcr_el1, read_sysreg(tcr_el1) | TCR_EPD0);
        isb();
    }
}

static const char *fault_kind(uint32_t ec) {
    switch (ec) {
    case EC_UNKNOWN: return "undefined instruction";
    case EC_IABT_LOWER: return "instruction abort";
    case EC_DABT_LOWER: return "data abort";
    case EC_PC_ALIGN: return "PC alignment fault";
    case EC_SP_ALIGN: return "SP alignment fault";
    case EC_BRK64: return "BRK instruction";
    case 0x18: return "system register access";
    case 0x01: return "WFI/WFE";
    default: return "exception";
    }
}

/* A fault in EL0: report it and end the process, never the kernel. */
void user_fault(struct trap_frame *f, uint64_t vector) {
    struct process *p = process_current();
    uint32_t ec = (uint32_t)(f->esr >> 26);
    if (!p) panic("EL0 exception without a process");
    if ((vector & 3) != 0) {
        kprintf("c2o: process %d '%s' killed: asynchronous %s at pc %p\n", p->pid, p->name,
                (vector & 3) == 3 ? "SError" : "FIQ", (void *)f->elr);
    } else if (ec == EC_DABT_LOWER || ec == EC_IABT_LOWER) {
        uint64_t guard = USER_STACK_TOP - USER_STACK_SIZE;
        kprintf("c2o: process %d '%s' killed: %s (%s, fault status 0x%02lx) at pc %p, address %p%s\n",
                p->pid, p->name, fault_kind(ec),
                ec == EC_IABT_LOWER ? "fetch" : (f->esr >> 6) & 1 ? "write" : "read",
                (unsigned long)(f->esr & 0x3f), (void *)f->elr, (void *)f->far,
                f->far < guard && f->far >= guard - PAGE ? " (stack overflow)" : "");
    } else {
        kprintf("c2o: process %d '%s' killed: %s (class 0x%02x) at pc %p\n", p->pid, p->name,
                fault_kind(ec), ec, (void *)f->elr);
    }
    process_kill(C2O_STATUS_FAULT);
}
