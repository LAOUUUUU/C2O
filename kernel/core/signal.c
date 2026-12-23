/* Signals and user exception delivery (signal.h). Our own code, from the
 * K9 design note (research/k9-threads-signals/RESEARCH.md) and the Arm ARM
 * (ESR_EL1 classes and fault status codes, FPCR and FPSR fields).
 *
 * State: actions and process-wide pending signals in struct process,
 * masks, thread-directed pending signals and the alternate stack in
 * struct uthread, all under proc_lock. Delivery happens on the way back to
 * EL0 (uthread_return_check) or straight from a fault. Every frame that
 * leaves here for EL0, whoever built it (the kernel, a personality's hook,
 * the program through sigreturn), keeps only N Z C V of its SPSR and must
 * have a user pc; it returns through trap_return, which loads EL0's PAuth
 * key for any EL0t SPSR. */
#include "c2o_abi.h"
#include "cred.h"
#include "kernel.h"
#include "personality.h"
#include "process.h"
#include "signal.h"
#include "sigstate.h"
#include "sysreg.h"
#include "thread.h"
#include "trap.h"
#include "uaccess.h"
#include "uthread.h"

#define FPCR_OK 0x07c80000ull    /* AHP, DN, FZ, RMode, FZ16: no trap enables, nothing reserved */
#define FPSR_OK 0xf800009full    /* N Z C V QC, IDC, IXC UFC OFC DZC IOC */
#define EC_FP32 0x28
#define EC_FP64 0x2c
#define DFSC_ALIGN 0x21
#define ALTSTACK_MIN 4096

static void lock(uint64_t *f) { *f = spin_lock_irqsave(&proc_lock); }
static void unlock(uint64_t f) { spin_unlock_irqrestore(&proc_lock, f); }

/* ---- sending (proc_lock held) ---- */

/* Wake a live thread so it looks at its signals. */
static void nudge(struct uthread *u) {
    if (u->state == UT_LIVE && !u->dying && u->t) thread_interrupt(u->t);
}

/* A live, not ending thread of p that doesn't block bit, or 0. */
static struct uthread *taker(struct process *p, uint64_t bit) {
    for (struct uthread *u = p->threads; u; u = u->next)
        if (u->state == UT_LIVE && !u->dying && !(u->sigmask & bit)) return u;
    return 0;
}

void signal_rehome_locked(struct process *p) {
    for (uint64_t pend = p->sigpending; pend; pend &= pend - 1) {
        struct uthread *u = taker(p, pend & -pend);
        if (u) nudge(u);
    }
}

static int send_locked(struct process *p, struct uthread *target, int sig, int sender) {
    if (p->state != P_LIVE) return C2O_ESRCH;
    if (!sig || p->ending) return 0;
    if (sig == C2O_SIGKILL) {
        proc_kill_locked(p, C2O_STATUS_SIGNAL(C2O_SIGKILL), (uint32_t)C2O_STATUS_SIGNAL(C2O_SIGKILL));
        return 0;
    }
    if (sig_disposition(sig, &p->sigact[sig]) == SIGACT_IGNORE) return 0;   /* dropped when sent */
    uint64_t bit = C2O_SIGBIT(sig);
    if (target) {
        target->sigpending |= bit;
        target->sigpid[sig] = sender;
        if (!(target->sigmask & bit)) nudge(target);
        return 0;
    }
    p->sigpending |= bit;
    p->sigpid[sig] = sender;
    struct uthread *u = taker(p, bit);
    if (u) nudge(u);
    return 0;
}

/* U1: its own processes, or by privilege. Itself always. */
static int may_signal(const struct process *me, const struct process *p) {
    return !me || me == p ? 0 : cred_control(me->cred, p->cred);
}

int signal_send(int pid, int tid, int sig) {
    if (sig < 0 || sig >= C2O_NSIG) return C2O_EINVAL;
    struct process *me = process_current();
    int sender = me ? me->pid : 0, r = C2O_ESRCH;
    uint64_t f;
    lock(&f);
    if (tid > 0) {
        struct uthread *u = uthread_find_locked(tid);
        if (u && u->state == UT_LIVE && !(r = may_signal(me, u->p))) r = send_locked(u->p, u, sig, sender);
    } else if (pid > 0) {
        for (int i = 0; i < PROC_MAX; i++)
            if (procs[i].pid == pid && procs[i].state == P_LIVE && !(r = may_signal(me, &procs[i])))
                r = send_locked(&procs[i], 0, sig, sender);
    }
    unlock(f);
    return r;
}

/* ---- the console's program in front ---- */
static int front;                                /* its pid, or 0; under proc_lock */

static struct process *live_locked(int pid) {
    for (int i = 0; pid > 0 && i < PROC_MAX; i++)
        if (procs[i].pid == pid && procs[i].state == P_LIVE) return &procs[i];
    return 0;
}

/* Is p of itself, or started by it, however many steps down? */
static int under_locked(const struct process *p, const struct process *of) {
    for (int i = 0; p && i < PROC_MAX; i++, p = p->parent)
        if (p == of) return 1;
    return 0;
}

int signal_foreground_set(struct process *me, int pid) {
    int r = 0;
    uint64_t f;
    lock(&f);
    struct process *cur = live_locked(front), *p = live_locked(pid);
    if (cur && !under_locked(cur, me)) r = C2O_EBUSY;
    else if (pid && (!p || !under_locked(p, me))) r = C2O_ESRCH;
    else {
        front = pid;
        /* What it started before we got here joins it; the rest inherits. */
        for (int i = 0; pid && i < PROC_MAX; i++)
            if ((procs[i].state == P_LIVE || procs[i].state == P_NEW) && under_locked(&procs[i], p)) procs[i].job = pid;
    }
    unlock(f);
    return r;
}

int signal_foreground_live(void) {
    uint64_t f;
    lock(&f);
    int r = live_locked(front) != 0;
    unlock(f);
    return r;
}

void signal_foreground_interrupt(void) {
    uint64_t f;
    lock(&f);
    for (int i = 0; live_locked(front) && i < PROC_MAX; i++) {
        struct process *p = &procs[i];
        if (p->job != front) continue;
        if (p->state == P_LIVE) send_locked(p, 0, C2O_SIGINT, 0);
        /* Still being started: it finds the signal before its first
         * instruction (a new process has every signal at its default). */
        else if (p->state == P_NEW) p->sigpending |= C2O_SIGBIT(C2O_SIGINT);
    }
    unlock(f);
}

void signal_self(int sig, int code) {
    (void)code;
    struct uthread *ut = uthread_current();
    if (!ut) return;
    uint64_t f;
    lock(&f);
    send_locked(ut->p, ut, sig, 0);
    unlock(f);
}

void signal_child_locked(struct process *parent, int pid) {
    if (parent->state == P_LIVE) send_locked(parent, 0, C2O_SIGCHLD, pid);
}

/* ---- actions, masks, alternate stacks ---- */

int signal_action(int sig, const struct c2o_sigaction *act, struct c2o_sigaction *old) {
    struct process *p = process_current();
    if (!p || !sig_valid(sig)) return C2O_EINVAL;
    struct c2o_sigaction a;
    if (act) {
        int r = sig_action_check(sig, act);
        if (r) return r;
        a = *act;
        sig_action_clean(&a);
    }
    uint64_t f;
    lock(&f);
    if (old) *old = p->sigact[sig];
    if (act) {
        p->sigact[sig] = a;
        if (sig_disposition(sig, &a) == SIGACT_IGNORE) {   /* pending ones are dropped */
            p->sigpending &= ~C2O_SIGBIT(sig);
            for (struct uthread *u = p->threads; u; u = u->next) u->sigpending &= ~C2O_SIGBIT(sig);
        }
    }
    unlock(f);
    return 0;
}

/* Lock held: does ut have a signal it may take now? */
static int deliverable(const struct process *p, const struct uthread *ut) {
    return sig_pick(ut->sigpending | p->sigpending, ut->sigmask) != 0;
}

int signal_mask(int how, uint64_t set, uint64_t *old) {
    struct uthread *ut = uthread_current();
    if (!ut) return C2O_EINVAL;
    uint64_t f, before;
    lock(&f);
    before = ut->sigmask;
    int r = sig_mask_apply(&ut->sigmask, how, set);
    int more = deliverable(ut->p, ut);
    if (!r && (ut->sigmask & ~before)) signal_rehome_locked(ut->p);   /* blocked now: someone else may take it */
    unlock(f);
    if (r) return C2O_EINVAL;
    if (old) *old = before;
    if (more) thread_current()->attn = 1;   /* unblocked something pending: see to it before EL0 */
    return 0;
}

int signal_altstack(uint64_t base, uint64_t size, uint64_t sp) {
    struct uthread *ut = uthread_current();
    if (!ut) return C2O_EINVAL;
    if (ut->alt_size && sp > ut->alt_base && sp <= ut->alt_base + ut->alt_size) return C2O_EBUSY;
    if (size && (size < ALTSTACK_MIN || base < USER_MIN || base >= USER_TOP || size > USER_TOP - base))
        return C2O_EINVAL;
    uint64_t f;
    lock(&f);
    ut->alt_base = size ? base : 0;
    ut->alt_size = size;
    unlock(f);
    return 0;
}

void signal_exec_reset(struct process *p, struct uthread *me) {
    uint64_t f;
    lock(&f);
    for (int s = 1; s < C2O_NSIG; s++)
        if (sig_disposition(s, &p->sigact[s]) == SIGACT_HANDLER) p->sigact[s] = (struct c2o_sigaction){ 0, 0, 0, 0 };
    me->alt_base = me->alt_size = 0;
    unlock(f);
}

/* ---- frames ---- */

/* The calling thread's FP/SIMD registers into uc (they are live in the
 * CPU while it runs: saved with interrupts masked, so no switch can move
 * them under us). */
static void fp_to_uc(struct uthread *ut, struct c2o_ucontext *uc) {
    uint64_t daif = read_sysreg(daif);
    irq_disable_local();
    fpsimd_save(&ut->fp);
    write_sysreg(daif, daif);
    memcpy(uc->v, ut->fp.v, sizeof uc->v);
    uc->fpcr = ut->fp.fpcr;
    uc->fpsr = ut->fp.fpsr;
}

static void fp_from_uc(struct uthread *ut, const struct c2o_ucontext *uc) {
    uint64_t daif = read_sysreg(daif);
    irq_disable_local();
    memcpy(ut->fp.v, uc->v, sizeof ut->fp.v);
    ut->fp.fpcr = uc->fpcr & FPCR_OK;
    ut->fp.fpsr = uc->fpsr & FPSR_OK;
    fpsimd_load(&ut->fp);
    write_sysreg(daif, daif);
}

/* Run act's handler for sig: the personality's frame, or the native one.
 * 0, or -1 if no frame could be written (the caller kills). */
static int deliver(struct trap_frame *f, int sig, const struct c2o_siginfo *info, const struct c2o_sigaction *act) {
    struct uthread *ut = uthread_current();
    struct process *p = ut->p;
    struct pers_signal d;
    memset(&d, 0, sizeof d);
    d.sig = sig;
    d.info = *info;
    d.act = *act;
    sig_uc_from_frame(&d.uc, f, ut->sigmask);
    fp_to_uc(ut, &d.uc);
    int (*hook)(struct process *, struct trap_frame *, const struct pers_signal *) = pers_signal_hook(p->pers);
    if (hook) {
        if (hook(p, f, &d) < 0) return -1;
    } else {
        uint64_t at = sig_frame_addr(f->sp_el0, ut->alt_base, ut->alt_size, (act->flags & C2O_SA_ONSTACK) != 0,
                                     sizeof(struct c2o_sigframe));
        uint64_t uc_at = at + __builtin_offsetof(struct c2o_sigframe, uc);
        if (!at || copy_to_user(&p->vm.pt, at, &d.info, sizeof d.info) ||
            copy_to_user(&p->vm.pt, uc_at, &d.uc, sizeof d.uc))
            return -1;
        f->x[0] = (uint64_t)sig;
        f->x[1] = at;
        f->x[2] = uc_at;
        f->x[30] = act->restorer;
        f->sp_el0 = at;
        f->elr = act->handler;
        f->spsr = 0;
    }
    if (sig_frame_sanitize(f)) return -1;
    uint64_t lf;
    lock(&lf);
    uint64_t before = ut->sigmask;
    ut->sigmask = sig_handler_mask(ut->sigmask, sig, act);
    if (ut->sigmask & ~before) signal_rehome_locked(p);   /* what it blocks now, another thread takes */
    unlock(lf);
    return 0;
}

int signal_frame_restore(struct trap_frame *f, const struct c2o_ucontext *uc) {
    struct uthread *ut = uthread_current();
    if (!ut || sig_uc_to_frame(f, uc)) return C2O_EINVAL;
    fp_from_uc(ut, uc);
    uint64_t lf;
    lock(&lf);
    uint64_t before = ut->sigmask;
    ut->sigmask = uc->sigmask & SIG_BLOCKABLE;
    int more = deliverable(ut->p, ut);
    if (ut->sigmask & ~before) signal_rehome_locked(ut->p);
    unlock(lf);
    ut->exec_done = 1;                       /* the frame is the program's now: no result over x0 */
    if (more) thread_current()->attn = 1;
    return 0;
}

void signal_frame_capture(const struct trap_frame *f, struct c2o_ucontext *uc) {
    struct uthread *ut = uthread_current();
    memset(uc, 0, sizeof *uc);
    if (!ut) return;
    sig_uc_from_frame(uc, f, ut->sigmask);
    fp_to_uc(ut, uc);
}

long signal_return(struct trap_frame *f, uint64_t uc_addr) {
    struct process *p = process_current();
    struct c2o_ucontext uc;
    if (copy_from_user(&p->vm.pt, &uc, uc_addr, sizeof uc)) return C2O_EFAULT;
    return signal_frame_restore(f, &uc);
}

/* ---- delivery ---- */

static __attribute__((noreturn)) void cant_deliver(int sig) {
    struct process *p = process_current();
    kprintf("c2o: process %d '%s' killed: can't deliver signal %d (no room for its frame)\n", p->pid, p->name, sig);
    process_kill(C2O_STATUS_FAULT);
}

int signal_deliver_pending(struct trap_frame *f) {
    struct uthread *ut = uthread_current();
    struct process *p = ut->p;
    uint64_t lf;
    lock(&lf);
    int sig = sig_pick(ut->sigpending | p->sigpending, ut->sigmask);
    if (!sig) {
        unlock(lf);
        return 0;
    }
    uint64_t bit = C2O_SIGBIT(sig);
    int sender;
    if (ut->sigpending & bit) {
        ut->sigpending &= ~bit;
        sender = ut->sigpid[sig];
    } else {
        p->sigpending &= ~bit;
        sender = p->sigpid[sig];
    }
    struct c2o_sigaction act = p->sigact[sig];
    int disp = sig_disposition(sig, &act);
    if (disp == SIGACT_HANDLER && (act.flags & C2O_SA_RESETHAND)) p->sigact[sig] = (struct c2o_sigaction){ 0, 0, 0, 0 };
    unlock(lf);
    struct c2o_siginfo info = { sig, sig == C2O_SIGCHLD ? C2O_SI_CHILD : sender > 0 ? C2O_SI_USER : C2O_SI_KERNEL,
                                sender, 0, 0, 0 };
    if (disp == SIGACT_TERM) process_kill(C2O_STATUS_SIGNAL(sig));   /* do_exit says so once */
    if (disp == SIGACT_HANDLER && deliver(f, sig, &info, &act)) cant_deliver(sig);
    lock(&lf);
    int more = deliverable(p, ut);
    unlock(lf);
    return more;
}

/* The exception in f as the personality hook sees it. */
static void describe(const struct trap_frame *f, int guard, struct pers_fault *in) {
    uint64_t esr = f->esr;
    uint32_t ec = (uint32_t)(esr >> 26);
    memset(in, 0, sizeof *in);
    in->esr = esr;
    int abort = ec == EC_DABT_LOWER || ec == EC_IABT_LOWER;
    if (abort) {
        in->access = ec == EC_IABT_LOWER ? 4 : (esr >> 6 & 1) ? 2 : 1;
        if (!(ec == EC_DABT_LOWER && (esr >> 10 & 1))) in->far = f->far;   /* FnV: no address */
    }
    if (guard) {
        in->kind = PERS_EXC_GUARD;
        in->growth = guard == 2;
    } else if (abort) {
        in->kind = (esr & 0x3f) == DFSC_ALIGN ? PERS_EXC_ALIGN : PERS_EXC_ACCESS;
    } else if (ec == EC_PC_ALIGN || ec == EC_SP_ALIGN) {
        in->kind = PERS_EXC_ALIGN;
        if (ec == EC_PC_ALIGN) in->far = f->far;
    } else if (ec == EC_BRK64) {
        in->kind = PERS_EXC_BREAKPOINT;
        in->brk = (uint32_t)(esr & 0xffff);
    } else if (ec == EC_FP32 || ec == EC_FP64) {
        in->kind = PERS_EXC_FP;
    } else {
        in->kind = PERS_EXC_ILLEGAL;
    }
}

/* Is sig caught by a handler and not blocked? Then *act is its action. */
static int caught(int sig, struct c2o_sigaction *act) {
    struct uthread *ut = uthread_current();
    struct process *p = ut->p;
    uint64_t lf;
    lock(&lf);
    *act = p->sigact[sig];
    int yes = sig_disposition(sig, act) == SIGACT_HANDLER && !(ut->sigmask & C2O_SIGBIT(sig));
    if (yes && (act->flags & C2O_SA_RESETHAND)) p->sigact[sig] = (struct c2o_sigaction){ 0, 0, 0, 0 };
    unlock(lf);
    return yes;
}

int signal_exception(struct trap_frame *f, int guard) {
    struct process *p = process_current();
    struct pers_fault in;
    describe(f, guard, &in);
    int (*hook)(struct process *, struct trap_frame *, const struct pers_fault *) = pers_fault_hook(p->pers);
    if (hook) {
        int r = hook(p, f, &in);
        if (r > 0) {
            if (sig_frame_sanitize(f)) {
                kprintf("c2o: process %d '%s' killed: its personality's exception frame has a kernel pc %p\n",
                        p->pid, p->name, (void *)f->elr);
                process_kill(C2O_STATUS_FAULT);
            }
            return 1;
        }
        if (r < 0) {
            if (!guard) return 0;
            kprintf("c2o: process %d '%s' killed: its personality refused a guard page hit at %p\n", p->pid,
                    p->name, (void *)in.far);
            process_kill(C2O_STATUS_FAULT);
        }
    }
    struct c2o_sigaction act;
    if (guard) {
        /* The page is there now; a program that catches SEGV hears about it. */
        if (caught(C2O_SIGSEGV, &act)) {
            struct c2o_siginfo info = { C2O_SIGSEGV, C2O_SI_GUARD, 0, 0, in.far, f->esr };
            if (deliver(f, C2O_SIGSEGV, &info, &act)) cant_deliver(C2O_SIGSEGV);
        }
        return 1;
    }
    int code, sig = sig_from_fault(f->esr, &code);
    if (!sig || !caught(sig, &act)) return 0;
    struct c2o_siginfo info = { sig, code, 0, 0, in.far, f->esr };
    return deliver(f, sig, &info, &act) == 0;
}
