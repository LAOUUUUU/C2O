/* Channels (chan.h). Our own code.
 *
 * Each end is a vnode (C2O_T_CHANNEL) with exactly one open file, however
 * many fds share it. The queues and the rules about carrying ends are in
 * chanq.c, all under one spinlock (held for list work only: bytes are
 * copied and files looked up before, and given out after).
 *
 * An end's `close` hook runs when its last reference goes (an fd, or a
 * message that carried it), outside every lock. Its messages go on a list
 * of dead messages, whose files are closed by a thread that isn't already
 * doing so: closing a carried end then adds to the list instead of
 * recursing.
 *
 * Reading: one reader at a time per end (read_lock), so the first message
 * stays the first while its size is checked and its fds are installed.
 * Order: read_lock, then an fd table's lock, then the VFS lock. */
#include "c2o_abi.h"
#include "chan.h"
#include "chanq.h"
#include "cred.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pmm.h"
#include "process.h"
#include "spinlock.h"
#include "thread.h"
#include "uaccess.h"
#include "uthread.h"
#include "vfs.h"

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))

/* What one process made: charged to it, wherever the ends go. */
struct acct {
    struct acct *next;
    int pid;
    uint32_t chans;
    uint64_t bytes;
};

struct chan;
struct end {
    struct vnode v;
    struct chan_end q;
    struct waitq wq;             /* a message came, room came, the other end closed */
    struct kmutex read_lock;
    struct chan *c;
};
struct chan {
    struct end e[2];
    struct acct *acct;
    int ends;                    /* not yet released (atomic) */
    uint64_t id;
};

static struct spinlock lock = SPINLOCK_INIT("channels", LOCK_RANK_CHAN);
static struct chan_msg *dead;    /* under lock */
static uint64_t nchan, queued;   /* under lock; queued: bytes, message headers included */
static struct acct *accts;       /* under lock */

/* The memory a message takes: big blocks are powers of two. */
static uint64_t cost(uint64_t len) {
    uint64_t n = sizeof(struct chan_msg) + len, block = 4096;
    if (n <= 1024) return n;
    while (block < n + 64) block <<= 1;
    return block;
}
static uint64_t next_id = 1;

static const struct vnode_ops chan_ops;

static struct end *end_of(struct chan_end *q) { return container_of(q, struct end, q); }
static struct end *end_of_file(const struct file *f) {
    return f->v->ops == &chan_ops ? container_of(f->v, struct end, v) : 0;
}

void chan_totals(uint64_t *channels, uint64_t *bytes) {
    uint64_t f = spin_lock_irqsave(&lock);
    *channels = nchan;
    *bytes = queued;
    spin_unlock_irqrestore(&lock, f);
}

uint64_t chan_makers(void) {
    uint64_t n = 0, f = spin_lock_irqsave(&lock);
    for (struct acct *a = accts; a; a = a->next) n++;
    spin_unlock_irqrestore(&lock, f);
    return n;
}

static void msg_free(struct chan_msg *m) {
    for (uint32_t i = 0; i < m->nfds; i++)
        if (m->file[i]) vfs_close(m->file[i]);
    kfree(m);
}

/* Free the dead messages, unless this thread already is. */
static void reap(void) {
    struct thread *t = thread_current();
    if (t->chan_reaping) return;
    t->chan_reaping = 1;
    for (;;) {
        uint64_t f = spin_lock_irqsave(&lock);
        struct chan_msg *m = dead;
        if (m) dead = m->next;
        spin_unlock_irqrestore(&lock, f);
        if (!m) break;
        msg_free(m);
    }
    t->chan_reaping = 0;
}

static struct chan_msg *pop_locked(struct end *e) {
    struct chan_msg *m = chanq_pop(&e->q);
    if (m) {
        queued -= cost(m->len);
        e->c->acct->bytes -= cost(m->len);
    }
    return m;
}

/* The last reference to the end's file went. */
static void chan_close(struct vnode *v) {
    struct end *e = container_of(v, struct end, v);
    uint64_t f = spin_lock_irqsave(&lock);
    chanq_close(&e->q);
    for (struct chan_msg *m; (m = pop_locked(e));) {
        m->next = dead;
        dead = m;
    }
    waitq_wake_all(&end_of(e->q.peer)->wq);
    spin_unlock_irqrestore(&lock, f);
    reap();
}

static void chan_drop(struct chan *c) {
    if (__atomic_sub_fetch(&c->ends, 1, __ATOMIC_ACQ_REL)) return;
    struct acct *gone = 0;
    uint64_t f = spin_lock_irqsave(&lock);
    nchan--;
    if (!--c->acct->chans) {
        struct acct **pp = &accts;
        while (*pp != c->acct) pp = &(*pp)->next;
        *pp = c->acct->next;
        gone = c->acct;
    }
    spin_unlock_irqrestore(&lock, f);
    kfree(gone);
    kfree(c);
}

static void chan_release(struct vnode *v) { chan_drop(container_of(v, struct end, v)->c); }

static unsigned chan_ready(struct vnode *v, struct waitq **q) {
    struct end *e = container_of(v, struct end, v);
    *q = &e->wq;
    uint64_t f = spin_lock_irqsave(&lock);
    unsigned r = e->q.head ? C2O_WAIT_READ : 0;
    if (e->q.peer->closed) r |= C2O_WAIT_HUP;
    else if (chanq_room(e->q.peer)) r |= C2O_WAIT_WRITE;
    spin_unlock_irqrestore(&lock, f);
    return r;
}

static void chan_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = C2O_T_CHANNEL;
    st->nlink = 0;
    st->size = 0;
    st->ino = container_of(v, struct end, v)->c->id;
}

static const struct vnode_ops chan_ops = {
    .flags = VOPS_UNLOCKED_IO, .stat = chan_stat, .release = chan_release, .close = chan_close, .ready = chan_ready,
};

long chan_create(struct process *p, uint64_t at) {
    int32_t out[2];
    int fds[2];
    if (uaccess_check(&p->vm.pt, at, sizeof out, 1)) return C2O_EFAULT;
    struct chan *c = kmalloc(sizeof *c);
    struct acct *a0 = kmalloc(sizeof *a0), *ac;
    if (!c || !a0) {
        kfree(c);
        kfree(a0);
        return C2O_ENOMEM;
    }
    memset(c, 0, sizeof *c);
    *a0 = (struct acct){ .pid = p->pid };
    chanq_init(&c->e[0].q, &c->e[1].q);
    for (int i = 0; i < 2; i++) {
        c->e[i].v = (struct vnode){ &chan_ops, 1, C2O_T_CHANNEL, 0 };
        c->e[i].read_lock = (struct kmutex)KMUTEX_INIT("channel");
        c->e[i].c = c;
    }
    c->ends = 2;
    uint64_t f = spin_lock_irqsave(&lock);
    for (ac = accts; ac && ac->pid != p->pid; ac = ac->next) {}
    int ok = nchan < C2O_CHAN_ALL && (!ac || ac->chans < C2O_CHAN_PROC);
    if (ok) {
        if (!ac) {
            ac = a0;
            a0 = 0;
            ac->next = accts;
            accts = ac;
        }
        ac->chans++;
        c->acct = ac;
        nchan++;
        c->id = next_id++;
    }
    spin_unlock_irqrestore(&lock, f);
    kfree(a0);
    if (!ok) {
        kfree(c);
        return C2O_EAGAIN;
    }
    struct file *a = 0, *b = 0;
    if (vfs_file_new(&c->e[0].v, C2O_O_READ | C2O_O_WRITE, &a) || vfs_file_new(&c->e[1].v, C2O_O_READ | C2O_O_WRITE, &b)) {
        kfree(a);
        c->ends = 1;
        chan_drop(c);
        return C2O_ENOMEM;
    }
    vfs_dup(a);                  /* kept until the result is out (as sys_pipe) */
    vfs_dup(b);
    int r = fd_install2(&p->fds, a, b, fds);
    if (r) {
        vfs_close(a);
        vfs_close(b);
    } else {
        out[0] = fds[0];
        out[1] = fds[1];
        if (copy_to_user(&p->vm.pt, at, out, sizeof out)) {
            fd_close_file(&p->fds, fds[0], a);
            fd_close_file(&p->fds, fds[1], b);
            r = C2O_EFAULT;
        }
    }
    vfs_close(a);
    vfs_close(b);
    return r;
}

/* The caller's request m as a message, its files looked up. */
static long msg_build(struct process *p, const struct c2o_msg *rq, int32_t fds[C2O_CHAN_FDS], struct chan_msg **out) {
    if (rq->len > C2O_CHAN_BYTES || rq->nfds > C2O_CHAN_FDS) return C2O_EMSGSIZE;
    struct chan_msg *m = kmalloc(sizeof *m + rq->len);
    if (!m) return C2O_ENOMEM;
    memset(m, 0, sizeof *m);
    m->len = (uint32_t)rq->len;
    long r = 0;
    if (rq->len && copy_from_user(&p->vm.pt, m->data, rq->buf, rq->len)) r = C2O_EFAULT;
    if (!r && rq->nfds && copy_from_user(&p->vm.pt, fds, rq->fds, rq->nfds * sizeof fds[0])) r = C2O_EFAULT;
    for (uint64_t i = 0; i < rq->nfds && !r; i++) {
        struct file *f = fds[i] < 0 ? 0 : fd_get(&p->fds, fds[i]);
        if (!f) {
            r = C2O_EBADF;
            break;
        }
        m->file[m->nfds++] = f;
        struct end *e = end_of_file(f);
        if (e) m->end[i] = &e->q;
    }
    if (r) {
        msg_free(m);
        return r;
    }
    m->from.pid = p->pid;
    m->from.tid = uthread_current()->tid;
    m->from.uid = p->cred->uid;              /* U1 */
    m->from.gid = p->cred->gid;
    m->from.session = p->cred->session;
    m->from.privs = p->cred->privs;
    *out = m;
    return 0;
}

long chan_write(struct process *p, long fd, uint64_t at, uint64_t flags) {
    struct c2o_msg rq;
    int32_t fds[C2O_CHAN_FDS];
    if (flags & ~(uint64_t)C2O_CHAN_MOVE) return C2O_EINVAL;
    if (copy_from_user(&p->vm.pt, &rq, at, sizeof rq)) return C2O_EFAULT;
    struct file *fl = fd_get(&p->fds, fd);
    if (!fl) return C2O_EBADF;
    struct end *e = end_of_file(fl);
    struct chan_msg *m = 0;
    long r = e ? msg_build(p, &rq, fds, &m) : C2O_EINVAL;
    if (!r) {
        uint64_t cap = pmm_total_pages() * 4096 / 8;
        struct file *keep[C2O_CHAN_FDS];             /* to close the sender's fds after the message is gone */
        uint32_t n = m->nfds, len = m->len;
        int move = (flags & C2O_CHAN_MOVE) != 0;
        for (uint32_t i = 0; i < n; i++) keep[i] = move ? vfs_dup(m->file[i]) : 0;
        struct end *to = end_of(e->q.peer);
        uint64_t f = spin_lock_irqsave(&lock);
        struct acct *ac = e->c->acct;
        if (queued + cost(len) > cap || ac->bytes + cost(len) > cap / 4) r = to->q.closed ? C2O_EPIPE : C2O_ENOMEM;
        else r = chanq_push(&to->q, m);
        if (!r) {
            queued += cost(len);
            ac->bytes += cost(len);
            waitq_wake_all(&to->wq);
        }
        spin_unlock_irqrestore(&lock, f);
        for (uint32_t i = 0; i < n && move; i++) {
            if (!r) fd_close_file(&p->fds, fds[i], keep[i]);
            vfs_close(keep[i]);
        }
        if (r) msg_free(m);
    }
    vfs_close(fl);
    return r;
}

/* The first message of e (read_lock held) to the caller. */
static long take(struct process *p, struct end *e, uint64_t at, struct c2o_msg *rq) {
    uint64_t f = spin_lock_irqsave(&lock);
    struct chan_msg *m = e->q.head;
    int hup = e->q.peer->closed;
    spin_unlock_irqrestore(&lock, f);
    if (!m) return hup ? C2O_EPIPE : C2O_EAGAIN;
    if (m->len > rq->len || m->nfds > rq->nfds) {
        rq->len = m->len;
        rq->nfds = m->nfds;
        return copy_to_user(&p->vm.pt, at, rq, sizeof *rq) ? C2O_EFAULT : C2O_EMSGSIZE;
    }
    uint64_t slen = rq->sender ? rq->sender_len : 0;
    if (slen > sizeof m->from) slen = sizeof m->from;
    if ((m->len && uaccess_check(&p->vm.pt, rq->buf, m->len, 1)) ||
        (m->nfds && uaccess_check(&p->vm.pt, rq->fds, m->nfds * sizeof(int32_t), 1)) ||
        (slen && uaccess_check(&p->vm.pt, rq->sender, slen, 1)))
        return C2O_EFAULT;
    int fds[C2O_CHAN_FDS];
    int r = fd_install_n(&p->fds, m->file, (int)m->nfds, fds);
    if (r) return r;
    /* The table has its own references now; the message's go at the end. */
    f = spin_lock_irqsave(&lock);
    pop_locked(e);
    waitq_wake_all(&end_of(e->q.peer)->wq);        /* room */
    spin_unlock_irqrestore(&lock, f);
    rq->len = m->len;
    rq->nfds = m->nfds;
    if ((m->len && copy_to_user(&p->vm.pt, rq->buf, m->data, m->len)) ||
        (m->nfds && copy_to_user(&p->vm.pt, rq->fds, fds, m->nfds * sizeof(int32_t))) ||
        (slen && copy_to_user(&p->vm.pt, rq->sender, &m->from, slen)) ||
        copy_to_user(&p->vm.pt, at, rq, sizeof *rq)) {
        for (uint32_t i = 0; i < m->nfds; i++) fd_close_file(&p->fds, fds[i], m->file[i]);
        r = C2O_EFAULT;                            /* unmapped meanwhile: the message is gone */
    }
    msg_free(m);
    return r;
}

long chan_read(struct process *p, long fd, uint64_t at, uint64_t flags) {
    struct c2o_msg rq;
    if (flags) return C2O_EINVAL;
    if (copy_from_user(&p->vm.pt, &rq, at, sizeof rq) || uaccess_check(&p->vm.pt, at, sizeof rq, 1)) return C2O_EFAULT;
    struct file *fl = fd_get(&p->fds, fd);
    if (!fl) return C2O_EBADF;
    struct end *e = end_of_file(fl);
    long r = C2O_EINVAL;
    if (e) {
        kmutex_lock(&e->read_lock);
        r = take(p, e, at, &rq);
        kmutex_unlock(&e->read_lock);
    }
    vfs_close(fl);
    return r;
}
