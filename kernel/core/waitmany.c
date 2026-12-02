/* wait_many (waitmany.h). Our own code.
 *
 * Each item has a wait queue that moves whenever its state may have
 * changed. A wait puts a watch on each (thread.h) that passes wakes on to
 * one queue of its own, checks every item, and sleeps on that queue by its
 * count: register, then check, then sleep, so no wakeup is lost. File
 * references are held throughout, so the queues can't go away: an fd closed
 * meanwhile stays waited on. Futex buckets never go, and a process's
 * child_wq lives as long as the process. */
#include "c2o_abi.h"
#include "clock.h"
#include "futex.h"
#include "kernel.h"
#include "kmalloc.h"
#include "process.h"
#include "thread.h"
#include "timer.h"
#include "uaccess.h"
#include "vfs.h"
#include "waitmany.h"

#define EVENTS (C2O_WAIT_READ | C2O_WAIT_WRITE | C2O_WAIT_HUP)

struct slot {
    struct c2o_wait w;
    struct file *f;
    struct wq_watch watch;
};

/* What holds for s now (masked by what it wants), or an error. With own:
 * the first look, before which a watch is put on its queue. */
static long look(struct process *p, struct slot *s, struct waitq *own) {
    struct waitq *q = 0;
    long got = 0;
    switch (s->w.kind) {
    case C2O_WAIT_FD: {
        struct vnode *v = s->f->v;
        if (!v->ops->ready) {
            if (v->type != C2O_T_FILE && v->type != C2O_T_DIR) return C2O_EINVAL;
            got = C2O_WAIT_READ | C2O_WAIT_WRITE;
            break;
        }
        got = v->ops->ready(v, &q);
        if (own) {
            waitq_watch(&s->watch, q, own);
            got = v->ops->ready(v, &q);          /* again, now that a change would be told */
        }
        break;
    }
    case C2O_WAIT_FUTEX:
        if (own) {
            s->watch.k0 = (uint64_t)(uintptr_t)p;
            s->watch.k1 = s->w.id;
            s->watch.keyed = 1;
            waitq_watch(&s->watch, futex_queue(p, s->w.id), own);
        }
        got = futex_differs(p, s->w.id, s->w.value, s->w.size);
        break;
    case C2O_WAIT_CHILD:
        if (own) waitq_watch(&s->watch, &p->child_wq, own);
        got = process_child_ready(p, (int64_t)s->w.id == -1 ? -1 : s->w.id > 0x7fffffff ? 0 : (int)s->w.id);
        break;
    }
    return got < 0 ? got : got & (s->w.want | C2O_WAIT_HUP);
}

/* Every item: how many are ready, or an error. */
static long look_all(struct process *p, struct slot *s, uint64_t n, struct waitq *own) {
    long ready = 0;
    for (uint64_t i = 0; i < n; i++) {
        long got = look(p, &s[i], own);
        if (got < 0) return got;
        s[i].w.got = (uint32_t)got;
        ready += got != 0;
    }
    return ready;
}

static long check(struct process *p, struct slot *s) {
    if (s->w.want & ~EVENTS) return C2O_EINVAL;
    switch (s->w.kind) {
    case C2O_WAIT_FD:
        if (s->w.id >= C2O_FD_MAX || !(s->f = fd_get(&p->fds, (long)s->w.id))) return C2O_EBADF;
        return 0;
    case C2O_WAIT_FUTEX:
    case C2O_WAIT_CHILD: return 0;
    }
    return C2O_EINVAL;
}

long wait_many(struct process *p, uint64_t items, uint64_t n, uint64_t deadline, uint64_t flags) {
    if (flags || n > C2O_WAIT_MAX) return C2O_EINVAL;
    uint64_t bytes = n * sizeof(struct c2o_wait);
    if (n && uaccess_check(&p->vm.pt, items, bytes, 1)) return C2O_EFAULT;
    struct slot *s = 0;
    if (n) {
        if (!(s = kmalloc(n * sizeof *s))) return C2O_ENOMEM;
        memset(s, 0, n * sizeof *s);
    }
    long r = 0;
    for (uint64_t i = 0; i < n && !r; i++) {
        if (copy_from_user(&p->vm.pt, &s[i].w, items + i * sizeof s[i].w, sizeof s[i].w)) r = C2O_EFAULT;
        else r = check(p, &s[i]);
    }
    if (!r) {
        struct waitq own = WAITQ_INIT;
        uint64_t at = deadline == ~0ull ? 0 : clock_ns_to_ticks(deadline, counter_freq());
        if (deadline != ~0ull && !at) at = 1;         /* sched_block's 0 means none */
        if (at == ~0ull) at = 0;
        uint32_t seq = waitq_seq(&own);
        r = look_all(p, s, n, deadline ? &own : 0);
        while (!r && deadline) {
            int why = sched_block(&own, seq, at, 1);
            seq = waitq_seq(&own);
            r = look_all(p, s, n, 0);
            if (!r && why == SCHED_INTR) r = C2O_EINTR;
            if (why == SCHED_TIMEOUT) break;
        }
        for (uint64_t i = 0; i < n; i++) waitq_unwatch(&s[i].watch);
    }
    for (uint64_t i = 0; i < n; i++)
        if (s[i].f) vfs_close(s[i].f);
    if (r >= 0)
        for (uint64_t i = 0; i < n && r >= 0; i++)
            if (copy_to_user(&p->vm.pt, items + i * sizeof s[i].w, &s[i].w, sizeof s[i].w)) r = C2O_EFAULT;
    kfree(s);
    return r;
}
