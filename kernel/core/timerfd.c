/* Timer descriptors (timerfd.h). Our own code.
 *
 * Each is a vnode (C2O_T_TIMER, read without the VFS lock). Expiries are
 * computed from the clock (timerst.h); the scheduler's timer only wakes
 * the readers, and is armed for the next expiry nobody has read, so a
 * periodic timer nobody reads costs no interrupts.
 *
 * Locking: a kmutex per timer around its state; list_lock around the list
 * of live timers (for the limits), taken alone or inside the VFS lock (a
 * release runs under it); nothing is taken inside either but the scheduler's
 * lock. */
#include "c2o_abi.h"
#include "clock.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "process.h"
#include "thread.h"
#include "timer.h"
#include "timerfd.h"
#include "timerst.h"
#include "vfs.h"

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))

struct timerfd {
    struct vnode v;
    struct kmutex lock;
    struct timerst st;
    struct sched_timer tm;
    struct waitq q;             /* it expired, or was set */
    int owner;                  /* the pid that made it */
    uint64_t id;
    struct timerfd *next;
};

static struct kmutex list_lock = KMUTEX_INIT("timers");
static struct timerfd *list;
static uint64_t next_id = 1;

/* t->lock held. */
static void arm(struct timerfd *t) {
    uint64_t at = timerst_next(&t->st);
    sched_timer_set(&t->tm, at == ~0ull ? ~0ull : clock_ns_to_ticks(at, counter_freq()));
}

static long timer_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)off;
    struct timerfd *t = container_of(v, struct timerfd, v);
    uint64_t got;
    if (n < sizeof got) return C2O_EINVAL;
    if (io_check(io, sizeof got, 1)) return C2O_EFAULT;   /* a bad buffer takes nothing */
    for (;;) {
        uint32_t seq = waitq_seq(&t->q);
        kmutex_lock(&t->lock);
        got = timerst_take(&t->st, clock_monotonic_ns());
        if (got) arm(t);
        kmutex_unlock(&t->lock);
        if (got) return io_out(io, 0, &got, sizeof got) ? C2O_EFAULT : (long)sizeof got;
        if (waitq_wait_intr(&t->q, seq) == SCHED_INTR) return C2O_EINTR;
    }
}

static unsigned timer_ready(struct vnode *v, struct waitq **q) {
    struct timerfd *t = container_of(v, struct timerfd, v);
    *q = &t->q;
    kmutex_lock(&t->lock);
    uint64_t n = timerst_pending(&t->st, clock_monotonic_ns());
    kmutex_unlock(&t->lock);
    return n ? C2O_WAIT_READ : 0;
}

static void timer_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = C2O_T_TIMER;
    st->nlink = 0;
    st->size = 0;
    st->ino = container_of(v, struct timerfd, v)->id;
}

/* The last file went (the VFS lock is held): nobody reads or sets it. */
static void timer_release(struct vnode *v) {
    struct timerfd *t = container_of(v, struct timerfd, v);
    sched_timer_set(&t->tm, ~0ull);
    kmutex_lock(&list_lock);
    for (struct timerfd **pp = &list; *pp; pp = &(*pp)->next)
        if (*pp == t) {
            *pp = t->next;
            break;
        }
    kmutex_unlock(&list_lock);
    kfree(t);
}

static const struct vnode_ops timer_ops = {
    .flags = VOPS_UNLOCKED_IO, .read = timer_read, .stat = timer_stat, .release = timer_release,
    .ready = timer_ready,
};

long timerfd_create(struct process *p, uint64_t flags) {
    if (flags) return C2O_EINVAL;
    struct timerfd *t = kmalloc(sizeof *t);
    if (!t) return C2O_ENOMEM;
    memset(t, 0, sizeof *t);
    t->lock = (struct kmutex)KMUTEX_INIT("timer");
    t->v = (struct vnode){ &timer_ops, 1, C2O_T_TIMER, 0 };
    t->tm.q = &t->q;
    t->owner = p->pid;
    timerst_set(&t->st, ~0ull, 0);
    int mine = 0, all = 0;
    kmutex_lock(&list_lock);
    for (struct timerfd *x = list; x; x = x->next) {
        all++;
        mine += x->owner == p->pid;
    }
    int ok = mine < C2O_TIMER_PROC && all < C2O_TIMER_ALL;
    if (ok) {
        t->id = next_id++;
        t->next = list;
        list = t;
    }
    kmutex_unlock(&list_lock);
    if (!ok) {
        kfree(t);
        return C2O_EAGAIN;
    }
    struct file *f;
    if (vfs_file_new(&t->v, C2O_O_READ, &f)) {
        timer_release(&t->v);
        return C2O_ENOMEM;
    }
    int fd = fd_install(&p->fds, f);
    if (fd < 0) vfs_close(f);
    return fd;
}

long timerfd_set(struct process *p, long fd, uint64_t deadline, uint64_t period, uint64_t flags) {
    if (flags & ~(uint64_t)C2O_TIMER_REL) return C2O_EINVAL;
    if (period && period < C2O_TIMER_PERIOD_MIN) return C2O_EINVAL;
    struct file *f = fd_get(&p->fds, fd);
    if (!f) return C2O_EBADF;
    long r = C2O_EINVAL;
    if (f->v->ops == &timer_ops) {
        struct timerfd *t = container_of(f->v, struct timerfd, v);
        if ((flags & C2O_TIMER_REL) && deadline != C2O_TIMER_NEVER &&
            __builtin_add_overflow(deadline, clock_monotonic_ns(), &deadline))
            deadline = C2O_TIMER_NEVER;
        kmutex_lock(&t->lock);
        timerst_set(&t->st, deadline, period);
        arm(t);
        kmutex_unlock(&t->lock);
        waitq_wake_all(&t->q);
        r = 0;
    }
    vfs_close(f);
    return r;
}
