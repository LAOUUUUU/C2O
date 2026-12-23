/* User threads (uthread.h). Our own code, from the K9 design note
 * (research/k9-threads-signals/RESEARCH.md).
 *
 * The rules that keep this safe:
 * - A dead thread's kernel stack (and the FP state its last switch saves
 *   into its record) is only given back once it is off every CPU: the
 *   reaper joins it first. Only then is it counted out of p->nthreads, so
 *   a thread that waits for nthreads == 1 knows nothing else of its
 *   process can still be running or walking its tables.
 * - Exit, exec and kills go through one rule: a thread becomes the only
 *   one (uthread_single). Under proc_lock it claims the process or finds
 *   another thread got there first (then it ends itself). Every other
 *   thread is marked killed and interrupted; each ends at its next way out
 *   to EL0, or at once from an interruptible wait.
 * - A record is freed when it is reaped and either detached or joined;
 *   whatever is left goes with the process. */
#include "c2o_abi.h"
#include "futex.h"
#include "kernel.h"
#include "kmalloc.h"
#include "personality.h"
#include "process.h"
#include "signal.h"
#include "sysreg.h"
#include "thread.h"
#include "trap.h"
#include "uaccess.h"
#include "uthread.h"

void user_return(struct trap_frame *f);   /* vectors.S */

static struct uthread *reap_head;           /* dead threads for the reaper, under proc_lock */
static struct waitq reap_wq = WAITQ_INIT;

struct uthread *uthread_current(void) {
    struct thread *t = thread_current();
    return t ? t->ut : 0;
}

struct uthread *uthread_new_main(struct process *p) {
    struct uthread *ut = kmalloc(sizeof *ut);   /* zeroed */
    if (!ut) return 0;
    ut->p = p;
    ut->tid = p->pid;
    ut->state = UT_LIVE;
    return ut;
}

struct uthread *uthread_find_locked(int tid) {
    for (int i = 0; i < PROC_MAX; i++) {
        struct process *p = &procs[i];
        if (p->state != P_LIVE) continue;
        for (struct uthread *u = p->threads; u; u = u->next)
            if (u->tid == tid) return u;
    }
    return 0;
}

/* proc_lock held: u stops counting against the thread limit (joined, or
 * dead and detached), even before the reaper has its kernel thread. */
static void count_out(struct uthread *u) {
    if (!u->counted_out) {
        u->counted_out = 1;
        u->p->nrecords--;
    }
}

/* proc_lock held: take u out of its process's list (it is freed after). */
static void unlink_locked(struct uthread *u) {
    struct process *p = u->p;
    for (struct uthread **pp = &p->threads; *pp; pp = &(*pp)->next)
        if (*pp == u) {
            *pp = u->next;
            count_out(u);
            return;
        }
}

static int live_others_locked(const struct uthread *me) {
    int n = 0;
    for (struct uthread *u = me->p->threads; u; u = u->next) n += u != me && u->state == UT_LIVE && !u->dying;
    return n;
}

/* ---- the reaper ---- */

static int reaper(void *unused) {
    (void)unused;
    for (;;) {
        uint32_t seq = waitq_seq(&reap_wq);
        uint64_t f = spin_lock_irqsave(&proc_lock);
        struct uthread *u = reap_head;
        if (u) reap_head = u->reap_next;
        spin_unlock_irqrestore(&proc_lock, f);
        if (!u) {
            waitq_wait(&reap_wq, seq);
            continue;
        }
        if (thread_join(u->t, 0)) panic("reaper: can't join thread %d", u->tid);
        f = spin_lock_irqsave(&proc_lock);
        struct process *p = u->p;
        u->reaped = 1;
        int free_it = u->detached || u->joined == 2;
        if (free_it) unlink_locked(u);
        p->nthreads--;
        waitq_wake_all(&p->thread_wq);
        spin_unlock_irqrestore(&proc_lock, f);
        if (free_it) kfree(u);
    }
    return 0;
}

void uthread_init(void) {
    if (!thread_create("reaper", reaper, 0, THREAD_ANY_CPU)) panic("uthread: no reaper thread");
}

/* ---- creating threads ---- */

static int uthread_start(void *arg) {
    struct uthread *ut = arg;
    struct process *p = ut->p;
    struct thread *t = thread_current();
    struct trap_frame *f = THREAD_USER_FRAME(t);
    memset(f, 0, sizeof *f);
    for (int i = 0; i < 8; i++) f->x[i] = ut->start.x[i];
    f->elr = ut->start.pc;
    f->sp_el0 = ut->start.sp;
    if (p->pers->ops && p->pers->ops->thread_start) p->pers->ops->thread_start(p, f);
    f->spsr = 0;
    t->attn = 1;                     /* killed, or a signal, before its first instruction? */
    irq_disable_local();
    uthread_return_check(f);
    user_return(f);
    panic("user_return came back");
}

int uthread_create(struct process *p, const struct c2o_thread_req *req, void *pers_tdata) {
    if (req->pc >= USER_TOP || req->sp >= USER_TOP || (req->flags & ~(uint64_t)C2O_THREAD_DETACHED) ||
        (req->clear_tid && (req->clear_tid % 4 || req->clear_tid >= USER_TOP)))
        return C2O_EINVAL;
    struct uthread *me = uthread_current();
    struct uthread *ut = kmalloc(sizeof *ut);
    if (!ut) return C2O_ENOMEM;
    ut->p = p;
    ut->state = UT_LIVE;
    ut->detached = (req->flags & C2O_THREAD_DETACHED) != 0;
    ut->start = *req;
    ut->tpidr = req->tpidr;           /* loaded at its first switch-in */
    ut->clear_tid = req->clear_tid;
    ut->pers_tdata = pers_tdata;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    if (p->single || p->kill_req || p->nrecords >= C2O_THREAD_MAX) {
        int r = C2O_EAGAIN;   /* the limit, or the process is ending or exec'ing */
        spin_unlock_irqrestore(&proc_lock, f);
        kfree(ut);
        return r;
    }
    ut->tid = proc_new_id_locked();
    ut->sigmask = me ? me->sigmask : 0;   /* inherited, as POSIX threads do */
    ut->next = p->threads;
    p->threads = ut;
    p->nrecords++;
    p->nthreads++;
    int tid = ut->tid;
    spin_unlock_irqrestore(&proc_lock, f);
    if (!thread_create_proc(p->name, uthread_start, ut, THREAD_ANY_CPU, p, ut)) {
        f = spin_lock_irqsave(&proc_lock);
        unlink_locked(ut);
        p->nthreads--;
        waitq_wake_all(&p->thread_wq);   /* a single() may be counting */
        spin_unlock_irqrestore(&proc_lock, f);
        kfree(ut);
        return C2O_ENOMEM;
    }
    return tid;
}

/* ---- ending threads ---- */

void uthread_die(void) {
    struct uthread *ut = uthread_current();
    struct process *p = ut->p;
    irq_enable_local();
    /* The last live thread of a process nobody is ending ends the process
     * (a thread_exit or a terminate of the last one). Deciding that and
     * counting itself out happen under one lock, so of two threads ending
     * at once exactly one is the last. A kill from outside keeps its
     * status. Signals it can't take any more go to another thread. */
    uint64_t f = spin_lock_irqsave(&proc_lock);
    int last = !p->single && !live_others_locked(ut);
    int kill = p->kill_req, status = p->kill_status;
    uint32_t kill_value = p->kill_value;
    if (last) ut->killed = 0;        /* it ends the process now, as its only thread */
    else ut->dying = 1;
    if (!last) signal_rehome_locked(p);
    spin_unlock_irqrestore(&proc_lock, f);
    if (last && kill) process_exit_status(status, kill_value);
    if (last) process_exit_value(ut->exit_value);
    if (p->pers->ops && p->pers->ops->thread_exit) p->pers->ops->thread_exit(p);
    if (ut->clear_tid) {
        uint32_t zero = 0;
        if (!copy_to_user(&p->vm.pt, ut->clear_tid, &zero, sizeof zero)) futex_wake(p, ut->clear_tid, 1);
    }
    f = spin_lock_irqsave(&proc_lock);
    ut->state = UT_DEAD;
    if (ut->detached) count_out(ut);
    ut->reap_next = reap_head;
    reap_head = ut;
    waitq_wake_all(&p->thread_wq);   /* joiners */
    spin_unlock_irqrestore(&proc_lock, f);
    waitq_wake_all(&reap_wq);
    thread_exit(0);
}

void uthread_exit(uint32_t value) {
    struct uthread *ut = uthread_current();
    ut->exit_value = value;
    uthread_die();
}

int uthread_pid(int tid) {
    uint64_t f = spin_lock_irqsave(&proc_lock);
    struct uthread *u = uthread_find_locked(tid);
    int pid = u ? u->p->pid : C2O_ESRCH;
    spin_unlock_irqrestore(&proc_lock, f);
    return pid;
}

int uthread_terminate(int tid, uint32_t value) {
    uint64_t f = spin_lock_irqsave(&proc_lock);
    struct uthread *u = uthread_find_locked(tid);
    int r = C2O_ESRCH;
    if (u && u->state == UT_LIVE && !u->killed) {
        u->killed = 1;
        u->exit_value = value;
        if (u->t) thread_interrupt(u->t);
        r = 0;
    }
    spin_unlock_irqrestore(&proc_lock, f);
    return r;
}

int uthread_join(int tid, uint32_t *value, int flags) {
    struct uthread *me = uthread_current();
    struct process *p = me->p;
    if (flags & ~C2O_JOIN_DETACH) return C2O_EINVAL;
    if (tid == me->tid) return C2O_EDEADLK;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    struct uthread *u = 0;
    for (struct uthread *x = p->threads; x; x = x->next)
        if (x->tid == tid && x->joined != 2) u = x;   /* a joined thread is gone, even before it is reaped */
    if (!u || u->detached || u->joined) {
        spin_unlock_irqrestore(&proc_lock, f);
        return u ? C2O_EINVAL : C2O_ESRCH;
    }
    if (flags & C2O_JOIN_DETACH) {
        u->detached = 1;
        if (u->state == UT_DEAD) count_out(u);
        int free_it = u->reaped;
        if (free_it) unlink_locked(u);
        spin_unlock_irqrestore(&proc_lock, f);
        if (free_it) kfree(u);
        return tid;
    }
    u->joined = 1;
    for (;;) {
        uint32_t seq = waitq_seq(&p->thread_wq);
        if (u->state == UT_DEAD) break;
        spin_unlock_irqrestore(&proc_lock, f);
        int r = waitq_wait_intr(&p->thread_wq, seq);
        f = spin_lock_irqsave(&proc_lock);
        if (r == SCHED_INTR && u->state != UT_DEAD) {
            u->joined = 0;
            spin_unlock_irqrestore(&proc_lock, f);
            return C2O_EINTR;
        }
    }
    uint32_t v = u->exit_value;
    u->joined = 2;
    count_out(u);
    int free_it = u->reaped;
    if (free_it) unlink_locked(u);
    spin_unlock_irqrestore(&proc_lock, f);
    if (free_it) kfree(u);
    if (value) *value = v;
    return tid;
}

/* ---- one thread left ---- */

int uthread_single(int ending) {
    struct uthread *me = uthread_current();
    struct process *p = me->p;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    if ((p->single && p->single != me) || me->killed) {
        spin_unlock_irqrestore(&proc_lock, f);
        return -1;
    }
    p->single = me;
    if (ending) p->ending = 1;
    for (struct uthread *u = p->threads; u; u = u->next)
        if (u != me && u->state == UT_LIVE) {
            u->killed = 1;
            if (u->t) thread_interrupt(u->t);
        }
    spin_unlock_irqrestore(&proc_lock, f);
    for (;;) {
        uint32_t seq = waitq_seq(&p->thread_wq);
        f = spin_lock_irqsave(&proc_lock);
        int n = p->nthreads;
        spin_unlock_irqrestore(&proc_lock, f);
        if (n == 1) return 0;
        waitq_wait(&p->thread_wq, seq);
    }
}

void uthread_single_done(void) {
    struct process *p = process_current();
    uint64_t f = spin_lock_irqsave(&proc_lock);
    p->single = 0;
    spin_unlock_irqrestore(&proc_lock, f);
}

int proc_kill_locked(struct process *p, int status, uint32_t value) {
    if (p->state != P_LIVE) return C2O_ESRCH;
    if (p->ending || p->kill_req) return 0;
    p->kill_req = 1;
    p->kill_status = status;
    p->kill_value = value;
    for (struct uthread *u = p->threads; u; u = u->next)
        if (u->state == UT_LIVE && u->t) thread_interrupt(u->t);
    return 0;
}

int process_terminate(int pid, int status, uint32_t value) {
    int r = C2O_ESRCH;
    uint64_t f = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++)
        if (procs[i].pid == pid && procs[i].state == P_LIVE) r = proc_kill_locked(&procs[i], status, value);
    spin_unlock_irqrestore(&proc_lock, f);
    return r;
}

/* ---- the way out to EL0 ---- */

static void attention(struct trap_frame *f) {
    struct uthread *ut = uthread_current();
    struct process *p = ut->p;
    uint64_t lf = spin_lock_irqsave(&proc_lock);
    int killed = ut->killed, kill = p->kill_req, status = p->kill_status;
    uint32_t value = p->kill_value;
    spin_unlock_irqrestore(&proc_lock, lf);
    if (killed) uthread_die();
    if (kill) process_exit_status(status, value);
    if (signal_deliver_pending(f)) thread_current()->attn = 1;
}

void uthread_return_check(struct trap_frame *f) {
    for (;;) {
        sched_irq_exit();
        struct thread *t = thread_current();
        if (!t->ut || !__atomic_load_n(&t->attn, __ATOMIC_ACQUIRE)) return;
        __atomic_store_n(&t->attn, 0, __ATOMIC_SEQ_CST);
        irq_enable_local();
        attention(f);
        irq_disable_local();
    }
}
