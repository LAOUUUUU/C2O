/* Shared-memory objects as file descriptors, and the K11a calls (decision
 * 023). Our own code.
 *
 * Each open file on an object has a small vnode of its own (C2O_T_SHM)
 * holding one object reference; the VFS releases it when the file's last
 * reference goes (closed, the process ended), which puts that reference.
 * Files are passed like any other: spawnx's fd map now, K11b's channels
 * later. A file opened for reading only can't make a writable mapping
 * (shm_restrict makes one from any shm fd).
 *
 * The vnode has no read or write: an object is reached by mapping it.
 *
 * A vnode's release runs under the VFS lock, so it doesn't put the object
 * there (the last put may free 65,536 pages, or call a driver's release
 * that uses the VFS): it queues the node, and the "shm-free" kernel thread
 * puts it. shm_flush() does the same at once, for counts that must be
 * exact (vm_stats, a new create's limits, the boot tests). */
#include "c2o_abi.h"
#include "cred.h"
#include "kernel.h"
#include "kmalloc.h"
#include "process.h"
#include "shm.h"
#include "spinlock.h"
#include "thread.h"
#include "uaccess.h"
#include "vfs.h"

#define PAGE 0x1000ull
#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))

struct shm_node {
    struct vnode v;
    struct shm *o;
    struct shm_node *next;   /* on the pending list */
};

/* Released nodes waiting for their put: pushed with a compare-and-swap,
 * taken all at once with an exchange (no ABA: nothing pops one). */
static struct shm_node *pending;
static struct waitq pending_wq = WAITQ_INIT;
static struct kmutex flush_lock = KMUTEX_INIT("shm-flush");   /* a flush returns only when every put is done */

void shm_flush(void) {
    kmutex_lock(&flush_lock);
    struct shm_node *n = __atomic_exchange_n(&pending, (struct shm_node *)0, __ATOMIC_ACQ_REL);
    while (n) {
        struct shm_node *next = n->next;
        shm_put(n->o);
        kfree(n);
        n = next;
    }
    kmutex_unlock(&flush_lock);
}

static int freer(void *unused) {
    (void)unused;
    for (;;) {
        uint32_t seq = waitq_seq(&pending_wq);
        if (__atomic_load_n(&pending, __ATOMIC_ACQUIRE)) shm_flush();
        else waitq_wait(&pending_wq, seq);
    }
    return 0;
}

void shm_calls_init(void) {
    if (!thread_create("shm-free", freer, 0, THREAD_ANY_CPU)) panic("shm: no shm-free thread");
}

static void node_stat(struct vnode *v, struct c2o_stat *st) {
    struct shm *o = container_of(v, struct shm_node, v)->o;
    st->type = C2O_T_SHM;
    st->nlink = 0;
    st->size = shm_pages(o) * PAGE;
    st->ino = shm_id(o);   /* never a kernel address */
}

/* The last file on this vnode went (the VFS lock is held): queued for
 * shm-free, which puts the object outside that lock. */
static void node_release(struct vnode *v) {
    struct shm_node *n = container_of(v, struct shm_node, v);
    struct shm_node *head = __atomic_load_n(&pending, __ATOMIC_RELAXED);
    do n->next = head;
    while (!__atomic_compare_exchange_n(&pending, &head, n, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    waitq_wake_all(&pending_wq);
}

static const struct vnode_ops shm_ops = { .stat = node_stat, .release = node_release };

int shm_file(struct shm *o, unsigned flags, struct file **out) {
    if (!(flags & C2O_O_READ) || (flags & ~(unsigned)(C2O_O_READ | C2O_O_WRITE))) return C2O_EINVAL;
    struct shm_node *n = kmalloc(sizeof *n);
    if (!n) return C2O_ENOMEM;
    n->v = (struct vnode){ &shm_ops, 1, C2O_T_SHM, 0 };
    n->o = o;
    n->next = 0;
    if (vfs_file_new(&n->v, flags, out)) {
        kfree(n);
        return C2O_ENOMEM;
    }
    shm_get(o);
    return 0;
}

struct shm *shm_of_file(const struct file *f) {
    return f && f->v->ops == &shm_ops ? container_of(f->v, struct shm_node, v)->o : 0;
}

/* Install f (its reference goes to the table) as the lowest free fd. */
static long install(struct process *p, struct file *f) {
    int fd = fd_install(&p->fds, f);
    if (fd < 0) vfs_close(f);
    return fd;
}

long shm_call_create(struct process *p, uint64_t size, uint64_t flags) {
    if (flags) return C2O_EINVAL;
    shm_flush();   /* objects whose last fd just closed no longer count against the limits */
    struct shm *o;
    int r = shm_create(size, p->pid, &o);
    if (r) return r;
    struct file *f;
    r = shm_file(o, C2O_O_READ | C2O_O_WRITE, &f);
    shm_put(o);   /* the file holds it now (or nothing does, and it is gone) */
    return r ? r : install(p, f);
}

long shm_call_restrict(struct process *p, long fd) {
    struct file *f = fd_get(&p->fds, fd);
    if (!f) return C2O_EBADF;
    struct shm *o = shm_of_file(f);
    struct file *ro = 0;
    int r = o ? shm_file(o, C2O_O_READ, &ro) : C2O_EINVAL;
    vfs_close(f);
    return r ? r : install(p, ro);
}

int vm_stats_get(struct process *self, long pid, struct c2o_vmstats *out) {
    memset(out, 0, sizeof *out);
    if (pid < 0 || pid > 0x7fffffff) return C2O_ESRCH;
    shm_flush();   /* counts with every closed object's put done */
    int want = pid ? (int)pid : self ? self->pid : -1, found = 0;
    /* The counters of a live process, read under proc_lock (its slot can't
     * be freed meanwhile); each is one aligned word, so a value racing an
     * update is old or new, never torn. */
    uint64_t fl = spin_lock_irqsave(&proc_lock);
    for (int i = 0; i < PROC_MAX; i++) {
        struct process *q = &procs[i];
        if (q->state == P_FREE || q->pid != want) continue;
        /* U1: another program's figures only with the right to control it */
        if (self && q != self && cred_control(self->cred, q->cred)) {
            spin_unlock_irqrestore(&proc_lock, fl);
            return C2O_EPRIV;
        }
        found = 1;
        out->private_pages = __atomic_load_n(&q->vm.pages, __ATOMIC_RELAXED);
        out->shared_pages = __atomic_load_n(&q->vm.shm_pages, __ATOMIC_RELAXED);
        out->shared_bytes = __atomic_load_n(&q->vm.shm_bytes, __ATOMIC_RELAXED);
        out->regions = (uint64_t)__atomic_load_n(&q->vm.n, __ATOMIC_RELAXED);
        break;
    }
    spin_unlock_irqrestore(&proc_lock, fl);
    if (!found) return C2O_ESRCH;
    shm_usage(want, &out->owned_objects, &out->owned_bytes);
    shm_totals(&out->all_objects, &out->all_pages);
    return 0;
}

long vm_stats_call(struct process *p, long pid, uint64_t at) {
    struct c2o_vmstats st;
    if (uaccess_check(&p->vm.pt, at, sizeof st, 1)) return C2O_EFAULT;
    int r = vm_stats_get(p, pid, &st);
    if (r) return r;
    return copy_to_user(&p->vm.pt, at, &st, sizeof st) ? C2O_EFAULT : 0;
}
