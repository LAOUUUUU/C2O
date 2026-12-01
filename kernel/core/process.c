/* User processes (process.h). Our own code, written from the Arm ARM
 * (TTBR0_EL1 with an ASID, TCR_EL1.EPD0, TLBI ASIDE1IS, DC CVAU / IC
 * IALLUIS for new code, ERET to EL0) and the ELF loader's exec_image.
 *
 * Locking: proc_lock guards the slots, pids, ASIDs, parents and states.
 * A process's page tables are touched only by its spawner (before its
 * thread exists), its own thread (system calls) and its reaper (after its
 * thread is dead and joined), so they need no lock while processes have
 * one thread each.
 *
 * K6: programs come from files (vfs.h), arguments are copied to the top of
 * the new stack, a process has open files, a working directory and a wait
 * queue for its children; exec replaces a running program; orphans go to
 * the init process. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "elf.h"
#include "kernel.h"
#include "kmalloc.h"
#include "percpu.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "spinlock.h"
#include "sysreg.h"
#include "thread.h"
#include "trap.h"
#include "uaccess.h"
#include "vfs.h"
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
static struct process *init_proc;
static struct waitq kernel_wq = WAITQ_INIT;   /* the kernel's children ending */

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
    fd_close_all(&p->fds);            /* left only if the spawn failed */
    if (p->pers) personality_put(p->pers);   /* K7: its module may unload now */
    if (p->old_pers) personality_put(p->old_pers);
    p->pers = p->old_pers = 0;
    __asm__ volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb"
                     : : "r"((uint64_t)p->asid << 48) : "memory");
    if (p->pt.root) pt_free(&p->pt, free_page, 1);
    uint64_t f = spin_lock_irqsave(&proc_lock);
    asid_used[p->asid] = 0;
    if (init_proc == p) init_proc = 0;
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
static int map_segment(struct pgtable *pt, const uint8_t *file, const struct exec_seg *s) {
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
        if (pt_map(pt, va, pa, PAGE, flags)) {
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
static int map_stack(struct pgtable *pt) {
    for (uint64_t va = USER_STACK_TOP - USER_STACK_SIZE; va < USER_STACK_TOP; va += PAGE) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) return C2O_ENOMEM;
        memset((void *)(uintptr_t)phys_to_virt(pa), 0, PAGE);
        if (pt_map(pt, va, pa, PAGE, PT_R | PT_W | PT_U)) {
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
    f->x[0] = p->argc;
    f->x[1] = p->argv;
    f->elr = p->entry;
    f->sp_el0 = p->sp;
    f->spsr = 0;                     /* EL0t, AArch64, interrupts on */
    user_return(f);
    panic("user_return came back");
}

int process_args_check(const char *args, size_t len) {
    if (len > C2O_ARGS_MAX) return C2O_E2BIG;
    if (!len) return 1;                      /* argv = { path } */
    if (args[len - 1]) return C2O_EINVAL;    /* every string ends with a NUL */
    int argc = 0;
    for (size_t i = 0; i < len; i++) argc += !args[i];
    return argc > C2O_ARGC_MAX ? C2O_E2BIG : argc;
}

/* The program file: read it whole, find its format and personality. */
struct program {
    void *file;
    size_t len;
    struct exec_image img;
    const struct personality *pers;
};

static int load_program(const char *cwd, const char *path, struct program *pg) {
    int r = vfs_read_file(cwd, path, strlen(path), kmalloc_max(), &pg->file, &pg->len);
    if (r) return r == C2O_EINVAL ? C2O_ENOEXEC : r;   /* a device */
    /* K7: the format and the personality are held while in use (the
     * format for the load, the personality for the process's life), so
     * the modules that own them can't be unloaded under us. */
    const struct binfmt *fmt = binfmt_get(pg->file, pg->len);
    r = fmt ? 0 : C2O_ENOEXEC;
    if (!r && fmt->load(pg->file, pg->len, &pg->img)) {
        kprintf("c2o: proc: %s: %s loader refused it\n", path, fmt->name);
        r = C2O_ENOEXEC;
    }
    if (fmt) binfmt_put(fmt);
    if (!r && !(pg->pers = personality_get(pg->img.personality))) {
        kprintf("c2o: proc: %s: no personality '%s'\n", path, pg->img.personality);
        r = C2O_ENOEXEC;
    }
    if (r) kfree(pg->file);
    return r;
}

/* Fresh tables with the program's segments, a stack, and the arguments
 * at its top: strings first, then argv[] (NULL-terminated) under them,
 * sp at argv, all 16-byte aligned. */
static int build_space(struct pgtable *pt, const struct program *pg, const char *path, const char *args,
                       size_t args_len, uint64_t *sp, uint64_t *argc_out) {
    if (!args_len) {
        args = path;
        args_len = strlen(path) + 1;
    }
    int argc = process_args_check(args, args_len);
    if (argc < 0) return argc;
    if (pt_init(pt, alloc_table, KERNEL_VBASE)) return C2O_ENOMEM;
    int r = 0;
    for (int i = 0; !r && i < pg->img.nseg; i++) r = map_segment(pt, pg->file, &pg->img.seg[i]);
    if (!r) r = map_stack(pt);
    if (r) return r;
    uint64_t strs = (USER_STACK_TOP - args_len) & ~15ull;
    uint64_t vec = (strs - (uint64_t)(argc + 1) * 8) & ~15ull;
    uint64_t ptrs[C2O_ARGC_MAX + 1];
    int k = 0;
    for (size_t i = 0; i < args_len; i++)
        if (i == 0 || !args[i - 1]) ptrs[k++] = strs + i;
    ptrs[k] = 0;
    if (copy_to_user(pt, strs, args, args_len) || copy_to_user(pt, vec, ptrs, (uint64_t)(argc + 1) * 8))
        return C2O_ENOMEM;                   /* can't happen: the stack is mapped */
    *sp = vec;
    *argc_out = (uint64_t)argc;
    return 0;
}

static void set_name(struct process *p, const char *path) {
    const char *n = path;
    for (const char *c = path; *c; c++)
        if (*c == '/' && c[1]) n = c + 1;
    size_t l = 0;
    while (n[l] && n[l] != '/' && l < PROC_NAME_MAX - 1) l++;
    memcpy(p->name, n, l);
    p->name[l] = 0;
}

/* fd 0-2: the parent's, or the console for the kernel's children. */
static void give_files(struct process *p, struct process *parent) {
    if (parent) {
        for (int i = 0; i < 3; i++)
            if (parent->fds.fd[i]) p->fds.fd[i] = vfs_dup(parent->fds.fd[i]);
        return;
    }
    struct file *con;
    if (vfs_open("/", "/dev/console", 12, C2O_O_READ | C2O_O_WRITE, &con)) return;
    p->fds.fd[0] = con;
    p->fds.fd[1] = vfs_dup(con);
    p->fds.fd[2] = vfs_dup(con);
}

int process_spawn(const char *path, const char *args, size_t args_len, struct process *parent) {
    const char *cwd = parent ? parent->cwd : "/";
    int argc = process_args_check(args, args_len);
    if (argc < 0) return argc;
    struct program pg;
    int r = load_program(cwd, path, &pg);
    if (r) return r;

    struct process *p = proc_alloc();
    if (!p) {
        kfree(pg.file);
        personality_put(pg.pers);
        return C2O_ENOMEM;
    }
    set_name(p, path);
    p->pers = pg.pers;
    p->entry = pg.img.entry;
    p->parent = parent;
    memcpy(p->cwd, cwd, strlen(cwd) + 1);
    r = build_space(&p->pt, &pg, path, args, args_len, &p->sp, &p->argc);
    p->argv = p->sp;
    kfree(pg.file);
    __asm__ volatile("dsb ishst" : : : "memory");   /* tables visible to the walker */
    int pid = p->pid;
    if (!r) {
        flush_icache();
        give_files(p, parent);
    }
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
    if (p->state == P_ZOMBIE)                  /* a waiter may have skipped it */
        waitq_wake_all(parent ? &parent->child_wq : &kernel_wq);
    spin_unlock_irqrestore(&proc_lock, f);
    return pid;
}

long process_exec(struct trap_frame *f, const char *path, const char *args, size_t args_len) {
    struct process *p = process_current();
    int argc = process_args_check(args, args_len);
    if (argc < 0) return argc;
    struct program pg;
    int r = load_program(p->cwd, path, &pg);
    if (r) return r;
    struct pgtable npt = { 0 }, old = p->pt;
    uint64_t sp, nargc;
    r = build_space(&npt, &pg, path, args, args_len, &sp, &nargc);
    kfree(pg.file);
    if (r) {
        if (npt.root) pt_free(&npt, free_page, 1);
        personality_put(pg.pers);
        return r;
    }
    const struct personality *old_pers = p->pers;
    __asm__ volatile("dsb ishst" : : : "memory");
    flush_icache();
    /* Switch to the new tables. Same ASID: drop what the TLBs hold for it
     * (on every CPU) after TTBR0 moves, before the old pages are freed.
     * FP/SIMD state and TPIDR_EL0 start at zero, as for a new process;
     * no switch may save the old registers in between. */
    irq_disable_local();
    p->pt = npt;
    p->pers = pg.pers;
    p->entry = pg.img.entry;
    p->sp = p->argv = sp;
    p->argc = nargc;
    set_name(p, path);
    write_sysreg(ttbr0_el1, npt.root | (uint64_t)p->asid << 48);
    isb();
    __asm__ volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb"
                     : : "r"((uint64_t)p->asid << 48) : "memory");
    memset(&p->fp, 0, sizeof p->fp);
    fpsimd_load(&p->fp);
    p->tpidr = 0;
    write_sysreg(tpidr_el0, 0);
    irq_enable_local();
    pt_free(&old, free_page, 1);
    p->old_pers = old_pers;                    /* given back after dispatch returns */
    memset(f, 0, sizeof *f);
    f->x[1] = sp;
    f->elr = p->entry;
    f->sp_el0 = sp;
    f->spsr = 0;
    return (long)nargc;                        /* the dispatcher puts it in x0 */
}

int process_wait(int pid, int *status, int flags) {
    struct process *me = process_current();
    struct waitq *q = me ? &me->child_wq : &kernel_wq;
    if (flags & ~C2O_WNOHANG) return C2O_EINVAL;
    if (pid <= 0 && pid != -1) return C2O_ECHILD;
    for (;;) {
        uint32_t seq = waitq_seq(q);
        struct process *z = 0;
        int any = 0;
        uint64_t f = spin_lock_irqsave(&proc_lock);
        for (int i = 0; i < PROC_MAX && !z; i++) {
            struct process *c = &procs[i];
            if ((c->state == P_LIVE || c->state == P_ZOMBIE) && c->parent == me && c->spawned &&
                !c->waited && (pid == -1 || c->pid == pid)) {
                any = 1;
                if (c->state == P_ZOMBIE) z = c;
            }
        }
        if (z) z->waited = 1;
        spin_unlock_irqrestore(&proc_lock, f);
        if (z) {
            int code, zpid = z->pid;
            if (thread_join(z->thread, &code)) panic("process %d: can't join its thread", zpid);
            proc_free(z);
            if (status) *status = code;
            return zpid;
        }
        if (!any) return C2O_ECHILD;
        if (flags & C2O_WNOHANG) return 0;
        waitq_wait(q, seq);
    }
}

int process_reap_kernel_children(void) {
    int n = 0;
    while (process_wait(-1, 0, 0) > 0) n++;
    return n;
}

void process_set_init(int pid) {
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++)
        if (procs[i].state == P_LIVE && procs[i].pid == pid) init_proc = &procs[i];
    spin_unlock_irqrestore(&proc_lock, f);
}

void process_exit(int code) {
    struct process *me = process_current();
    if (!me) panic("process_exit from a kernel thread");
    irq_enable_local();                        /* closing files may sleep (also after a fault) */
    fd_close_all(&me->fds);
    uint64_t f = spin_lock_irqsave(&proc_lock);
    me->state = P_ZOMBIE;
    /* Its children go to init (or the kernel, if init is gone or is the
     * one ending); ones that already ended are reapable right away. */
    struct process *heir = init_proc && init_proc != me && init_proc->state == P_LIVE ? init_proc : 0;
    int ended = 0;
    for (int i = 0; i < PROC_MAX; i++)
        if (procs[i].state != P_FREE && procs[i].parent == me) {
            procs[i].parent = heir;
            ended |= procs[i].state == P_ZOMBIE;
        }
    if (ended) waitq_wake_all(heir ? &heir->child_wq : &kernel_wq);
    waitq_wake_all(me->parent ? &me->parent->child_wq : &kernel_wq);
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
