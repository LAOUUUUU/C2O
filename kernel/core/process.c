/* User processes (process.h). Our own code, written from the Arm ARM
 * (TTBR0_EL1 with an ASID, TCR_EL1.EPD0, TLBI ASIDE1IS, DC CVAU / IC
 * IALLUIS for new code, ERET to EL0) and the ELF loader's exec_image.
 *
 * Locking: proc_lock guards the slots, pids, ASIDs, parents and states,
 * and (K9) thread lists, kills and signal state. A process's address
 * space is touched by its builder (before its first thread exists), its
 * threads under p->vm_lock, and its reaper (after every thread is off
 * every CPU).
 *
 * K6: programs come from files (vfs.h), arguments are copied to the top of
 * the new stack, a process has open files, a working directory and a wait
 * queue for its children; exec replaces a running program; orphans go to
 * the init process.
 *
 * K8: the address space is built by exec.c (formats, slides, fixups,
 * personality hooks, the stack) and committed here; a process keeps its
 * personality's private data, a 32-bit exit value and a TPIDRRO_EL0
 * value. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "cred.h"
#include "elf.h"
#include "exec.h"
#include "kernel.h"
#include "kmalloc.h"
#include "percpu.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "spinlock.h"
#include "sysreg.h"
#include "thread.h"
#include "signal.h"
#include "trap.h"
#include "uaccess.h"
#include "uthread.h"
#include "vfs.h"
#include "vm.h"
#include "xbuild.h"

#define TCR_EPD0 (1ull << 7)
#define ASID_COUNT 256           /* TCR_EL1.AS = 0: 8-bit ASIDs; 0 is never given out */
#define PAGE 0x1000ull

_Static_assert(sizeof(struct trap_frame) == 288, "THREAD_USER_FRAME (thread.h) assumes 288");

void user_return(struct trap_frame *f);   /* vectors.S */

struct spinlock proc_lock = SPINLOCK_INIT("proc", LOCK_RANK_PROC);
struct process procs[PROC_MAX];
static uint8_t asid_used[ASID_COUNT];
static int next_pid = 1;
static struct process *init_proc;
static struct waitq kernel_wq = WAITQ_INIT;   /* the kernel's children ending */


void process_init(void) {
    if (binfmt_register(&elf_binfmt) || personality_register(&native_personality) ||
        personality_register(&test_personality))
        panic("process: can't register the built-in formats");
    vm_calls_init();
    uthread_init();
    kprintf("c2o: proc: formats elf; personalities c2o (svc #0x%x), test (svc #0x%x)\n",
            native_personality.svc_imm, test_personality.svc_imm);
}

struct process *process_current(void) {
    struct thread *t = thread_current();
    return t ? t->proc : 0;
}

/* ---- K10: working directories ---- */

struct cwd *cwd_new(const char *s) {
    size_t n = strlen(s);
    struct cwd *c = kmalloc(sizeof *c + n + 1);
    if (!c) return 0;
    c->refs = 1;
    memcpy(c->s, s, n + 1);
    return c;
}

void cwd_put(struct cwd *c) {
    if (c && __atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL) == 0) kfree(c);
}

/* The pointer only changes under fds.lock, and a reference is taken
 * under it, so the string can't be freed between the load and the get. */
struct cwd *process_cwd_get(struct process *p) {
    kmutex_lock(&p->fds.lock);
    struct cwd *c = p->cwd;
    if (c) __atomic_add_fetch(&c->refs, 1, __ATOMIC_RELAXED);
    kmutex_unlock(&p->fds.lock);
    return c;
}

int process_set_cwd(struct process *p, const char *s) {
    struct cwd *c = strcmp(s, "/") ? cwd_new(s) : 0;
    if (strcmp(s, "/") && !c) return C2O_ENOMEM;
    kmutex_lock(&p->fds.lock);
    struct cwd *old = p->cwd;
    p->cwd = c;
    kmutex_unlock(&p->fds.lock);
    cwd_put(old);
    return 0;
}

/* K10: the VFS's view of the caller: its process's personality (a key for
 * path overlays), 0 in a kernel thread. */
const void *vfs_view(void) {
    struct process *p = process_current();
    return p ? (const void *)p->pers : 0;
}

/* U1. A process's credential never changes, so the caller's own needs no
 * lock. */
const struct cred cred_kernel;
const struct cred *cred_act_as(const struct cred *c) {
    struct thread *t = thread_current();
    const struct cred *was = t->act_as;
    t->act_as = c;
    return was;
}
const struct cred *vfs_cred(void) {
    const struct cred *as = thread_current()->act_as;
    if (as) return as == &cred_kernel ? 0 : as;
    struct process *p = process_current();
    return p ? p->cred : 0;
}

int process_may_control(int pid) {
    const struct cred *c = vfs_cred();
    int r = C2O_ESRCH;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++)
        if (procs[i].state != P_FREE && procs[i].pid == pid) r = c ? cred_control(c, procs[i].cred) : 0;
    spin_unlock_irqrestore(&proc_lock, f);
    return r;
}

/* What the kernel's own children get: the system user, with everything. */
static struct cred *system_cred(void) {
    static const struct c2o_cred all = { .privs = C2O_PRIV_ALL };
    return cred_make(&all);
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

/* K9: pids and thread ids come from one counter. proc_lock held. */
int proc_new_id_locked(void) { return next_pid++; }

/* A free slot with a pid and an ASID, in state P_NEW; 0 if none. */
static struct process *proc_alloc(struct process *parent) {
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
    p->vm_lock = (struct kmutex)KMUTEX_INIT("vm");
    p->fds.lock = (struct kmutex)KMUTEX_INIT("fds");
    asid_used[asid] = 1;
    p->asid = (uint16_t)asid;
    p->pid = proc_new_id_locked();
    p->parent = parent;
    p->job = parent ? parent->job : 0;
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
    cwd_put(p->cwd);                  /* K10 */
    p->cwd = 0;
    uint64_t cf = spin_lock_irqsave(&proc_lock);   /* U1: vm_stats may be looking at it */
    struct cred *cr = p->cred;
    p->cred = 0;
    spin_unlock_irqrestore(&proc_lock, cf);
    cred_put(cr);
    /* K8: data of a program that never ran (its thread couldn't start). */
    if (p->pers_data && p->pers && p->pers->ops && p->pers->ops->exit)
        p->pers->ops->exit(p, p->pers_data, PERS_EXIT_ABORT);
    p->pers_data = 0;
    if (p->pers) personality_put(p->pers);   /* K7: its module may unload now */
    if (p->old_pers) personality_put(p->old_pers);
    p->pers = p->old_pers = 0;
    __asm__ volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb"
                     : : "r"((uint64_t)p->asid << 48) : "memory");
    if (p->vm.pt.root) uvm_destroy(&p->vm);
    /* K9: the thread records left (every thread is off every CPU). */
    while (p->threads) {
        struct uthread *u = p->threads;
        p->threads = u->next;
        kfree(u);
    }
    uint64_t f = spin_lock_irqsave(&proc_lock);
    asid_used[p->asid] = 0;
    if (init_proc == p) init_proc = 0;
    p->state = P_FREE;
    spin_unlock_irqrestore(&proc_lock, f);
}

/* A new process's thread: build its first EL0 frame at the top of the
 * kernel stack and enter it. Its address space is already loaded: the
 * switch to this thread did that (proc_switch). */
static int user_start(void *arg) {
    struct process *p = arg;
    struct thread *t = thread_current();
    t->attn = 1;                     /* K9: a kill or signal may already be waiting */
    struct trap_frame *f = THREAD_USER_FRAME(t);
    /* The frame is the stack's reserved top (an interrupt now lands below
     * it), so it is filled with interrupts on, as on the exec path: the
     * thread_start hook runs the same way on both. */
    memset(f, 0, sizeof *f);
    for (int i = 0; i < 31; i++) f->x[i] = p->start_reg[i];
    f->elr = p->start_pc;
    f->sp_el0 = p->start_sp;
    if (p->pers->ops && p->pers->ops->thread_start) p->pers->ops->thread_start(p, f);
    f->spsr = 0;                     /* EL0t, AArch64, interrupts on: whatever the hook did */
    irq_disable_local();
    uthread_return_check(f);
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
        for (int i = 0; i < 3; i++) p->fds.fd[i] = fd_get(&parent->fds, i);   /* a reference each, or 0 */
        return;
    }
    struct file *con;
    if (vfs_open("/", "/dev/console", 12, C2O_O_READ | C2O_O_WRITE, &con)) return;
    p->fds.fd[0] = con;
    p->fds.fd[1] = vfs_dup(con);
    p->fds.fd[2] = vfs_dup(con);
}

/* The first registers and the stack's bottom from a finished build. */
static void take_start(struct process *p, const struct exec_build *b) {
    p->start_pc = b->x.entry;
    p->start_sp = b->x.sp;
    for (int i = 0; i < 31; i++) p->start_reg[i] = b->x.reg[i];
    p->stack_lo = b->stack_lo;
}

/* args_len 0 means argv = { path }. */
static struct spawn_req with_argv0(const struct spawn_req *req) {
    struct spawn_req r = *req;
    if (!r.args_len) {
        r.args = r.path;
        r.args_len = strlen(r.path) + 1;
    }
    return r;
}

int process_spawnx(const struct spawn_req *req0, struct process *parent) {
    return process_spawnx_fds(req0, parent, 0, -1);
}

int process_spawnx_fds(const struct spawn_req *req0, struct process *parent, const int32_t *map, long nmap) {
    struct spawn_req req = with_argv0(req0);
    if (req.cred) {                            /* U1: as someone else */
        int e = cred_grant(parent ? parent->cred : 0, req.cred);
        if (e) return e;
    }
    struct process *p = proc_alloc(parent);
    if (!p) return C2O_ENOMEM;
    struct cred *cr = req.cred ? cred_make(req.cred) : parent ? cred_get(parent->cred) : system_cred();
    if (!cr) {
        proc_free(p);
        return C2O_ENOMEM;
    }
    uint64_t cf = spin_lock_irqsave(&proc_lock);   /* others look at it under the lock */
    p->cred = cr;
    spin_unlock_irqrestore(&proc_lock, cf);
    struct uthread *ut = uthread_new_main(p);
    if (!ut) {
        proc_free(p);
        return C2O_ENOMEM;
    }
    p->threads = ut;
    p->nthreads = p->nrecords = 1;
    p->cwd = parent ? process_cwd_get(parent) : 0;   /* K10: shared until one of them changes it */
    set_name(p, req.path);
    struct exec_build *b = kmalloc(sizeof *b);
    const struct cred *was = cred_act_as(p->cred);   /* U1: it opens its program itself, so to say */
    int r = b ? exec_build(b, &req, p, parent, EXEC_SPAWN) : C2O_ENOMEM;
    cred_act_as(was);
    if (r) {
        if (b) exec_build_end(b, 0);
        kfree(b);
        proc_free(p);
        return r;
    }
    p->vm = b->vm;
    uvm_set_asid(&p->vm, p->asid);   /* live from its first switch-in: unmaps invalidate TLBs */
    p->pers = b->x.pers;
    p->pers_data = b->x.pers_data;
    take_start(p, b);
    exec_build_end(b, 1);
    kfree(b);
    __asm__ volatile("dsb ishst" : : : "memory");   /* tables visible to the walker */
    int pid = p->pid;
    if (map && parent) {
        int fr = fd_copy(&p->fds, &parent->fds, map, nmap);
        if (fr) {
            proc_free(p);
            return fr;
        }
    } else {
        give_files(p, parent);
    }
    struct thread *t = thread_create_proc(p->name, user_start, p, THREAD_ANY_CPU, p, ut);
    if (!t) {
        proc_free(p);
        return C2O_ENOMEM;
    }
    /* Only now may anyone wait for it (or reap it, if it ended already):
     * until then the slot is the spawner's. */
    uint64_t f = spin_lock_irqsave(&proc_lock);
    if (!p->thread) p->thread = t;             /* K9: unless a thread of its own already ended it */
    if (p->state == P_NEW) p->state = P_LIVE;
    p->spawned = 1;
    if (p->state == P_ZOMBIE)                  /* a waiter may have skipped it */
        waitq_wake_all(parent ? &parent->child_wq : &kernel_wq);
    spin_unlock_irqrestore(&proc_lock, f);
    return pid;
}

int process_spawn(const char *path, const char *args, size_t args_len, struct process *parent) {
    int argc = process_args_check(args, args_len);
    if (argc < 0) return argc;
    struct spawn_req req = { path, args, args_len, 0, 0, 0, 0, 0 };
    return process_spawnx(&req, parent);
}

static void set_tpidrro_now(struct process *p, struct uthread *ut) {
    const struct pers_ops *o = p->pers->ops;
    write_sysreg(tpidrro_el0, o && (o->flags & PERS_TPIDRRO_CPU) ? (uint64_t)this_cpu()->id : ut->tpidrro);
}

long process_execx(struct trap_frame *f, const struct spawn_req *req0) {
    struct process *p = process_current();
    struct spawn_req req = with_argv0(req0);
    struct exec_build *b = kmalloc(sizeof *b);
    int r = b ? exec_build(b, &req, p, p, EXEC_REPLACE) : C2O_ENOMEM;
    if (r) {
        if (b) exec_build_end(b, 0);
        kfree(b);
        return r;                              /* the old program carries on */
    }
    /* K9: only one thread may live through an exec. If another thread is
     * already ending or exec'ing the process, this one ends instead. */
    if (uthread_single(0)) {
        /* Another thread is ending or exec'ing the process: this one was
         * told to end (attn is set), which it does on its way out, after
         * the caller has freed what it holds. */
        exec_build_end(b, 0);
        kfree(b);
        return C2O_EINTR;
    }
    struct uthread *me = uthread_current();
    /* Every other thread is off every CPU: their records go, and this
     * thread becomes the main one (tid = pid). */
    uint64_t lf = spin_lock_irqsave(&proc_lock);
    struct uthread *gone = 0;
    for (struct uthread **pp = &p->threads; *pp;) {
        struct uthread *u = *pp;
        if (u == me) {
            pp = &u->next;
            continue;
        }
        *pp = u->next;
        u->next = gone;
        gone = u;
    }
    p->nrecords = 1;
    me->tid = p->pid;
    p->thread = thread_current();
    spin_unlock_irqrestore(&proc_lock, lf);
    while (gone) {
        struct uthread *u = gone;
        gone = u->next;
        kfree(u);
    }
    const struct personality *old_pers = p->pers;
    void *old_data = p->pers_data;
    struct uvm old = p->vm;
    /* Nothing can fail from here: the old program's thread ends (its
     * personality still sees its own data through proc_data). */
    if (old_pers->ops && old_pers->ops->thread_exit) old_pers->ops->thread_exit(p);
    __asm__ volatile("dsb ishst" : : : "memory");
    /* Switch to the new tables. Same ASID: drop what the TLBs hold for it
     * (on every CPU) after TTBR0 moves, before the old pages are freed.
     * FP/SIMD state, TPIDR_EL0 and TPIDRRO_EL0 start at zero (or the CPU
     * number), as for a new process; no switch may save the old registers
     * in between. */
    irq_disable_local();
    p->vm = b->vm;
    uvm_set_asid(&p->vm, p->asid);
    p->pers = b->x.pers;
    p->pers_data = b->x.pers_data;
    take_start(p, b);
    set_name(p, req.path);
    write_sysreg(ttbr0_el1, p->vm.pt.root | (uint64_t)p->asid << 48);
    isb();
    __asm__ volatile("dsb ishst\n tlbi aside1is, %0\n dsb ish\n isb"
                     : : "r"((uint64_t)p->asid << 48) : "memory");
    memset(&me->fp, 0, sizeof me->fp);
    fpsimd_load(&me->fp);
    me->tpidr = 0;
    me->tpidrro = 0;
    me->clear_tid = 0;
    me->pers_tdata = 0;
    write_sysreg(tpidr_el0, 0);
    set_tpidrro_now(p, me);
    irq_enable_local();
    signal_exec_reset(p, me);   /* caught signals back to default; no alternate stack */
    exec_build_end(b, 1);
    kfree(b);
    uvm_destroy(&old);
    /* The old program's data goes back to its personality, whose code is
     * still loaded (its use is given back after its dispatch returns). */
    if (old_data && old_pers->ops && old_pers->ops->exit) old_pers->ops->exit(p, old_data, PERS_EXIT_EXEC);
    p->old_pers = old_pers;                    /* given back after dispatch returns */
    memset(f, 0, sizeof *f);
    for (int i = 0; i < 31; i++) f->x[i] = p->start_reg[i];
    f->elr = p->start_pc;
    f->sp_el0 = p->start_sp;
    f->spsr = 0;
    if (p->pers->ops && p->pers->ops->thread_start) p->pers->ops->thread_start(p, f);
    f->spsr = 0;
    me->exec_done = 1;                         /* no result over the new registers */
    uthread_single_done();
    return 0;
}

long process_exec(struct trap_frame *f, const char *path, const char *args, size_t args_len) {
    int argc = process_args_check(args, args_len);
    if (argc < 0) return argc;
    struct spawn_req req = { path, args, args_len, 0, 0, 0, 0, 0 };
    return process_execx(f, &req);
}

int process_wait(int pid, int *status, int flags) { return process_wait_full(pid, status, 0, flags); }

int process_wait_full(int pid, int *status, uint32_t *value, int flags) {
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
            uint32_t v = z->exit_value;
            proc_free(z);
            if (status) *status = code;
            if (value) *value = v;
            return zpid;
        }
        if (!any) return C2O_ECHILD;
        if (flags & C2O_WNOHANG) return 0;
        if (waitq_wait_intr(q, seq) == SCHED_INTR) return C2O_EINTR;   /* K9: a signal or a kill */
    }
}

int process_child_ready(struct process *p, int pid) {
    int r = C2O_ECHILD;
    if (pid <= 0 && pid != -1) return r;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX && r != 1; i++) {
        struct process *c = &procs[i];
        if ((c->state == P_LIVE || c->state == P_ZOMBIE) && c->parent == p && c->spawned && !c->waited &&
            (pid == -1 || c->pid == pid))
            r = c->state == P_ZOMBIE;
    }
    spin_unlock_irqrestore(&proc_lock, f);
    return r;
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

/* End the current process with a status (0-255, or a negative kill
 * status) and a 32-bit value. */
__attribute__((noreturn)) static void do_exit(int code, uint32_t value) {
    struct process *me = process_current();
    if (!me) panic("process_exit from a kernel thread");
    irq_enable_local();                        /* closing files may sleep (also after a fault) */
    /* K9: the other threads end first (off every CPU); if another thread
     * is already ending the process, this one only ends itself. */
    if (uthread_single(1)) uthread_die();
    if (!me->exiting && code <= C2O_STATUS_SIGNAL(1) && code >= C2O_STATUS_SIGNAL(C2O_NSIG - 1))
        kprintf("c2o: process %d '%s' ended by signal %d\n", me->pid, me->name, C2O_STATUS_SIGNAL(0) - code);
    uint64_t lf = spin_lock_irqsave(&proc_lock);
    me->thread = thread_current();             /* the one wait joins */
    spin_unlock_irqrestore(&proc_lock, lf);
    /* K8: the personality's hooks, while its module is surely loaded (the
     * process holds a use of it until it is freed). Once only: a hook that
     * ends the process again goes straight on to the end. */
    const struct pers_ops *o = me->pers->ops;
    if (!me->exiting) {
        me->exiting = 1;
        me->exit_value = value;
        me->exit_status = code;
        if (o && o->thread_exit) o->thread_exit(me);
    }
    void *data = me->pers_data;                /* handed over once, even if thread_exit ended it again */
    me->pers_data = 0;
    if (data && o && o->exit) o->exit(me, data, PERS_EXIT_PROCESS);
    code = me->exit_status;                    /* the first end's status and value stand */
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
    if (me->parent) signal_child_locked(me->parent, me->pid);   /* SIGCHLD (ignored unless caught) */
    spin_unlock_irqrestore(&proc_lock, f);
    thread_exit(code);
}

void process_exit(int code) { do_exit(code, (uint32_t)code); }

void process_exit_value(uint32_t value) { do_exit((int)(value & 0xff), value); }

void process_kill(int status) { do_exit(status, (uint32_t)status); }

void process_exit_status(int status, uint32_t value) { do_exit(status, value); }

void process_set_tpidrro(uint64_t value) {
    struct process *p = process_current();
    if (!p) return;
    uint64_t daif = read_sysreg(daif);         /* no switch between the two writes */
    irq_disable_local();
    struct uthread *ut = uthread_current();
    ut->tpidrro = value;
    set_tpidrro_now(p, ut);
    write_sysreg(daif, daif);
}

/* Scheduler lock held, interrupts masked, about to switch prev -> next. */
void proc_switch(struct thread *prev, struct thread *next) {
    struct process *b = next->proc;
    struct uthread *ua = prev->ut, *ub = next->ut;   /* K9: per thread */
    if (ua) {
        fpsimd_save(&ua->fp);
        ua->tpidr = read_sysreg(tpidr_el0);
    }
    if (b) {
        fpsimd_load(&ub->fp);
        write_sysreg(tpidr_el0, ub->tpidr);
        set_tpidrro_now(b, ub);   /* K8: 0 for native, the CPU number or the thread's value */
        write_sysreg(ttbr0_el1, b->vm.pt.root | (uint64_t)b->asid << 48);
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

/* A fault in EL0: a page the address space can bring in (K8 part b), or
 * report it and end the process, never the kernel. */
void user_fault(struct trap_frame *f, uint64_t vector) {
    struct process *p = process_current();
    uint32_t ec = (uint32_t)(f->esr >> 26);
    if (!p) panic("EL0 exception without a process");
    int guard = 0;
    if ((vector & 3) == 0 && vm_user_fault(p, f, &guard)) {
        if (guard) {   /* K9: a guard page was used up: tell the personality or the program */
            irq_enable_local();
            signal_exception(f, guard);
            irq_disable_local();
        }
        return;
    }
    if ((vector & 3) == 0) {   /* K9: the personality's handler, or a caught signal */
        irq_enable_local();
        int handled = signal_exception(f, 0);
        irq_disable_local();
        if (handled) return;
    }
    if ((vector & 3) != 0) {
        kprintf("c2o: process %d '%s' killed: asynchronous %s at pc %p\n", p->pid, p->name,
                (vector & 3) == 3 ? "SError" : "FIQ", (void *)f->elr);
    } else if (ec == EC_DABT_LOWER || ec == EC_IABT_LOWER) {
        uint64_t guard = p->stack_lo;
        kprintf("c2o: process %d '%s' killed: %s (%s, fault status 0x%02lx) at pc %p, address %p%s\n",
                p->pid, p->name, fault_kind(ec),
                ec == EC_IABT_LOWER ? "fetch" : (f->esr >> 6) & 1 ? "write" : "read",
                (unsigned long)(f->esr & 0x3f), (void *)f->elr, (void *)f->far,
                f->far < guard && f->far >= guard - PAGE * 16 ? " (stack overflow)" : "");
    } else {
        kprintf("c2o: process %d '%s' killed: %s (class 0x%02x) at pc %p\n", p->pid, p->name,
                fault_kind(ec), ec, (void *)f->elr);
    }
    process_kill(C2O_STATUS_FAULT);
}
