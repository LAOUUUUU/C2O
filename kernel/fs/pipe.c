/* Pipes (K9). Our own code. One 64 KiB ring (pipebuf.h) with two ends;
 * each end is its own vnode (C2O_T_PIPE, read and written without the VFS
 * lock), and an end's vnode is released when the last file reference to
 * it goes (vfs_close), so the other side learns there are no more writers
 * (reads then give 0 at the end of the data) or no more readers (writes
 * fail with C2O_EPIPE and the writer gets SIGPIPE).
 *
 * Locking: a kmutex per pipe around the ring; readers and writers sleep on
 * a wait queue each (eventcounts), interruptibly. An end's release runs
 * under the VFS lock and takes no lock of the pipe's: it clears a flag and
 * wakes. Writes of at most C2O_PIPE_ATOMIC bytes wait until they fit in
 * one piece, so they are never mixed with other writers' bytes. */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pipe.h"
#include "pipebuf.h"
#include "signal.h"
#include "thread.h"
#include "vfs.h"

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))

struct pipe {
    struct kmutex lock;
    struct pipebuf b;
    volatile int readers, writers;   /* the read end and the write end are open */
    int ends;                        /* vnodes not yet released (atomic) */
    struct waitq rq, wq;             /* data came / room came (or an end closed) */
    uint64_t id;                     /* its inode number in fstat */
    struct vnode rend, wend;
};

static void pipe_drop(struct pipe *pp) {
    if (__atomic_sub_fetch(&pp->ends, 1, __ATOMIC_ACQ_REL)) return;
    kfree(pp->b.data);
    kfree(pp);
}

static long pipe_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)off;
    struct pipe *pp = container_of(v, struct pipe, rend);
    if (!n) return 0;
    for (;;) {
        uint32_t seq = waitq_seq(&pp->rq);
        kmutex_lock(&pp->lock);
        if (pipebuf_used(&pp->b)) {
            size_t got = 0;
            long r = 0;
            while (got < n) {
                const uint8_t *src;
                uint64_t k = pipebuf_read_span(&pp->b, &src);
                if (!k) break;
                if (k > n - got) k = n - got;
                if (io_out(io, got, src, k)) {
                    r = C2O_EFAULT;
                    break;
                }
                pipebuf_consume(&pp->b, k);
                got += k;
            }
            kmutex_unlock(&pp->lock);
            if (got) waitq_wake_all(&pp->wq);
            return got ? (long)got : r;
        }
        int open = __atomic_load_n(&pp->writers, __ATOMIC_ACQUIRE);
        kmutex_unlock(&pp->lock);
        if (!open) return 0;                          /* no data and nobody to write more */
        if (waitq_wait_intr(&pp->rq, seq) == SCHED_INTR) return C2O_EINTR;
    }
}

static long pipe_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)off;
    struct pipe *pp = container_of(v, struct pipe, wend);
    size_t done = 0;
    while (done < n) {
        uint32_t seq = waitq_seq(&pp->wq);
        kmutex_lock(&pp->lock);
        if (!__atomic_load_n(&pp->readers, __ATOMIC_ACQUIRE)) {
            kmutex_unlock(&pp->lock);
            if (done) return (long)done;
            signal_self(C2O_SIGPIPE, C2O_SI_KERNEL);
            return C2O_EPIPE;
        }
        uint64_t space = pipebuf_space(&pp->b);
        /* a small write waits for room for all of it: never split */
        uint64_t need = !done && n <= C2O_PIPE_ATOMIC ? n : 1;
        if (space >= need) {
            size_t before = done;
            long bad = 0;
            while (done < n) {
                uint8_t *dst;
                uint64_t k = pipebuf_write_span(&pp->b, &dst);
                if (!k) break;
                if (k > n - done) k = n - done;
                if (io_in(io, done, dst, k)) {
                    bad = C2O_EFAULT;
                    break;
                }
                pipebuf_commit(&pp->b, k);
                done += k;
            }
            kmutex_unlock(&pp->lock);
            if (done > before) waitq_wake_all(&pp->rq);
            if (bad) return done ? (long)done : bad;
            continue;
        }
        kmutex_unlock(&pp->lock);
        if (waitq_wait_intr(&pp->wq, seq) == SCHED_INTR) return done ? (long)done : C2O_EINTR;
    }
    return (long)done;
}

static const struct vnode_ops rend_ops;

static unsigned rend_ready(struct vnode *v, struct waitq **q) {
    struct pipe *pp = container_of(v, struct pipe, rend);
    *q = &pp->rq;
    int open = __atomic_load_n(&pp->writers, __ATOMIC_ACQUIRE);   /* before the data: a last write is seen */
    kmutex_lock(&pp->lock);
    unsigned r = pipebuf_used(&pp->b) ? C2O_WAIT_READ : 0;
    kmutex_unlock(&pp->lock);
    return open ? r : r | C2O_WAIT_READ | C2O_WAIT_HUP;           /* a read gives data, or the end */
}

static unsigned wend_ready(struct vnode *v, struct waitq **q) {
    struct pipe *pp = container_of(v, struct pipe, wend);
    *q = &pp->wq;
    if (!__atomic_load_n(&pp->readers, __ATOMIC_ACQUIRE)) return C2O_WAIT_WRITE | C2O_WAIT_HUP;
    kmutex_lock(&pp->lock);
    unsigned r = pipebuf_space(&pp->b) >= C2O_PIPE_ATOMIC ? C2O_WAIT_WRITE : 0;
    kmutex_unlock(&pp->lock);
    return r;
}

static void pipe_stat(struct vnode *v, struct c2o_stat *st) {
    struct pipe *pp = v->ops == &rend_ops ? container_of(v, struct pipe, rend) : container_of(v, struct pipe, wend);
    st->type = C2O_T_PIPE;
    st->nlink = 0;
    st->size = pipebuf_used(&pp->b);   /* a snapshot */
    st->ino = pp->id;                  /* never a kernel address */
}

/* An end's last file reference went (the VFS lock is held). */
static void rend_release(struct vnode *v) {
    struct pipe *pp = container_of(v, struct pipe, rend);
    __atomic_store_n(&pp->readers, 0, __ATOMIC_RELEASE);
    waitq_wake_all(&pp->wq);
    pipe_drop(pp);
}

static void wend_release(struct vnode *v) {
    struct pipe *pp = container_of(v, struct pipe, wend);
    __atomic_store_n(&pp->writers, 0, __ATOMIC_RELEASE);
    waitq_wake_all(&pp->rq);
    pipe_drop(pp);
}

static const struct vnode_ops rend_ops = {
    .flags = VOPS_UNLOCKED_IO, .read = pipe_read, .stat = pipe_stat, .release = rend_release,
    .ready = rend_ready,
};
static const struct vnode_ops wend_ops = {
    .flags = VOPS_UNLOCKED_IO, .write = pipe_write, .stat = pipe_stat, .release = wend_release,
    .ready = wend_ready,
};

int pipe_create(struct file **rd, struct file **wr) {
    struct pipe *pp = kmalloc(sizeof *pp);
    uint8_t *data = kmalloc(C2O_PIPE_SIZE);
    if (!pp || !data) {
        kfree(pp);
        kfree(data);
        return C2O_ENOMEM;
    }
    memset(pp, 0, sizeof *pp);
    pp->lock = (struct kmutex)KMUTEX_INIT("pipe");
    pipebuf_init(&pp->b, data, C2O_PIPE_SIZE);
    pp->readers = pp->writers = 1;
    pp->ends = 2;
    static uint64_t next_id = 1;
    pp->id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
    pp->rend = (struct vnode){ &rend_ops, 1, C2O_T_PIPE, 0 };
    pp->wend = (struct vnode){ &wend_ops, 1, C2O_T_PIPE, 0 };
    struct file *r = 0, *w = 0;
    if (vfs_file_new(&pp->rend, C2O_O_READ, &r) || vfs_file_new(&pp->wend, C2O_O_WRITE, &w)) {
        kfree(r);
        kfree(w);
        kfree(data);
        kfree(pp);
        return C2O_ENOMEM;
    }
    *rd = r;
    *wr = w;
    return 0;
}
