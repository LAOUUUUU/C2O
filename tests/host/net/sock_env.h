/* The kernel around its sockets (kernel/net/sock.c, stream.c), on the host:
 * the real files run on the real core, with POSIX threads for programs'
 * threads. What they need of the rest is here in its smallest form with the
 * same rules: wait queues that count, sleeping locks, open files with
 * references that tell a node when one goes, memory that can be bad, signals.
 * A deadline's ticks are nanoseconds. Our own code. */
#ifndef C2O_SOCK_ENV_H
#define C2O_SOCK_ENV_H
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>
#include "check.h"
#include "clock.h"
#include "cred.h"
#include "kmalloc.h"
#include "netk.h"
#include "net_tcp.h"
#include "process.h"
#include "timer.h"
#include "uaccess.h"

#define U(p) ((uint64_t)(uintptr_t)(p))
#define MS 1000000ull

/* ---- time ---- */
uint64_t clock_monotonic_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
uint64_t clock_ns_to_ticks(uint64_t ns, uint64_t freq) { (void)freq; return ns; }
uint64_t counter_freq(void) { return 1000000000u; }
uint64_t counter_now(void) { return clock_monotonic_ns(); }

/* ---- waiting: one lock for all, as the scheduler's ---- */
static pthread_mutex_t sched = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t moved = PTHREAD_COND_INITIALIZER;
static int asleep;                      /* threads in sched_block */
struct sig { int on; };                 /* a thread's pending signal, under sched */
static _Thread_local struct sig *my_sig;

uint32_t waitq_seq(struct waitq *q) { return __atomic_load_n(&q->seq, __ATOMIC_SEQ_CST); }
void waitq_wake_all(struct waitq *q)
{
    pthread_mutex_lock(&sched);
    __atomic_fetch_add(&q->seq, 1, __ATOMIC_SEQ_CST);
    pthread_cond_broadcast(&moved);
    pthread_mutex_unlock(&sched);
}
int sched_block(struct waitq *q, uint32_t seq, uint64_t deadline, int intr)
{
    int why = SCHED_WOKEN;
    pthread_mutex_lock(&sched);
    asleep++;
    if (intr && my_sig && my_sig->on)
        why = SCHED_INTR;               /* also when the count has moved */
    while (why == SCHED_WOKEN && waitq_seq(q) == seq) {
        if (intr && my_sig && my_sig->on) {
            why = SCHED_INTR;
            break;
        }
        uint64_t now = clock_monotonic_ns();
        if (deadline && now >= deadline) {
            why = SCHED_TIMEOUT;
            break;
        }
        if (!deadline) {
            pthread_cond_wait(&moved, &sched);
            continue;
        }
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        uint64_t at = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec + (deadline - now);
        t = (struct timespec){ (time_t)(at / 1000000000u), (long)(at % 1000000000u) };
        pthread_cond_timedwait(&moved, &sched, &t);
    }
    asleep--;
    pthread_mutex_unlock(&sched);
    return why;
}
static void interrupt(struct sig *s)
{
    pthread_mutex_lock(&sched);
    s->on = 1;
    pthread_cond_broadcast(&moved);
    pthread_mutex_unlock(&sched);
}
/* Until n threads sleep. */
static void until_asleep(int n)
{
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&sched);
        int have = asleep;
        pthread_mutex_unlock(&sched);
        if (have == n)
            return;
        nanosleep(&(struct timespec){ 0, 500000 }, NULL);
    }
    fprintf(stderr, "%d threads never slept\n", n);
    abort();
}

void kmutex_lock(struct kmutex *m)
{
    while (__atomic_exchange_n(&m->locked, 1, __ATOMIC_ACQUIRE))
        sched_yield();
}
void kmutex_unlock(struct kmutex *m) { __atomic_store_n(&m->locked, 0, __ATOMIC_RELEASE); }

/* ---- memory ---- */
static long heap_live;                  /* kmalloc's, not yet freed (atomic) */
static int heap_fails;                  /* the next so many are refused */
void *kmalloc(size_t n)
{
    if (__atomic_load_n(&heap_fails, __ATOMIC_RELAXED) > 0) {
        __atomic_fetch_sub(&heap_fails, 1, __ATOMIC_RELAXED);
        return NULL;
    }
    __atomic_fetch_add(&heap_live, 1, __ATOMIC_RELAXED);
    return malloc(n);
}
void kfree(void *p)
{
    if (p)
        __atomic_fetch_sub(&heap_live, 1, __ATOMIC_RELAXED);
    free(p);
}

/* A program's memory is the test's own, but for one bad stretch. late: only
 * copies meet it, not the checks before them (another thread unmapped it
 * between the two). */
static struct { uint64_t at, n; int late; } hole;
static int in_hole(uint64_t at, uint64_t n)
{
    return at < 4096 || (hole.n && at < hole.at + hole.n && hole.at < at + n);
}
int uaccess_check(const struct pgtable *pt, uint64_t at, uint64_t n, int write)
{
    (void)pt;
    (void)write;
    return n && (hole.late ? at < 4096 : in_hole(at, n)) ? -1 : 0;
}
int copy_from_user(const struct pgtable *pt, void *to, uint64_t at, uint64_t n)
{
    (void)pt;
    if (n && in_hole(at, n))
        return -1;
    memcpy(to, (const void *)(uintptr_t)at, n);
    return 0;
}
int copy_to_user(const struct pgtable *pt, uint64_t at, const void *from, uint64_t n)
{
    (void)pt;
    if (n && in_hole(at, n))
        return -1;
    memcpy((void *)(uintptr_t)at, from, n);
    return 0;
}
int io_in(const struct iobuf *io, uint64_t at, void *to, size_t n) { return copy_from_user(io->pt, to, io->addr + at, n); }
int io_out(const struct iobuf *io, uint64_t at, const void *from, size_t n)
{
    return copy_to_user(io->pt, io->addr + at, from, n);
}

/* ---- open files, with the VFS's rules for references ---- */
static pthread_mutex_t vfs = PTHREAD_MUTEX_INITIALIZER;
static int fd_most = FD_INLINE;
int vfs_file_new(struct vnode *v, unsigned flags, struct file **out)
{
    struct file *f = kmalloc(sizeof(*f));
    if (!f)
        return C2O_ENOMEM;
    memset(f, 0, sizeof(*f));
    f->refs = 1;
    f->flags = flags;
    f->v = v;
    *out = f;
    return 0;
}
void vfs_close(struct file *f)
{
    pthread_mutex_lock(&vfs);
    int last = --f->refs == 0;
    if (!last)
        f->v->ops->dropped(f->v, f->refs);
    pthread_mutex_unlock(&vfs);
    if (last) {
        f->v->ops->close(f->v);
        f->v->ops->release(f->v);
        kfree(f);
    }
}
uint32_t vfs_file_refs(const struct file *f)
{
    pthread_mutex_lock(&vfs);
    uint32_t n = f->refs;
    pthread_mutex_unlock(&vfs);
    return n;
}
int fd_install(struct fdtable *t, struct file *f)
{
    int r = C2O_EMFILE;
    pthread_mutex_lock(&vfs);
    for (int i = 0; i < fd_most && r < 0; i++)
        if (!t->fd[i]) {
            t->fd[i] = f;
            r = i;
        }
    pthread_mutex_unlock(&vfs);
    return r;
}
struct file *fd_get(struct fdtable *t, long fd)
{
    if (fd < 0 || fd >= FD_INLINE)
        return NULL;
    pthread_mutex_lock(&vfs);
    struct file *f = t->fd[fd];
    if (f)
        f->refs++;
    pthread_mutex_unlock(&vfs);
    return f;
}

/* ---- the stack ---- */
static struct net_stack *stack;
static pthread_mutex_t net_mutex = PTHREAD_MUTEX_INITIALIZER;
static long core_live;                  /* the core's allocations, under net_mutex */
static void *e_alloc(void *c, size_t n)
{
    (void)c;
    __atomic_fetch_add(&core_live, 1, __ATOMIC_RELAXED);
    return malloc(n);
}
static void e_free(void *c, void *p, size_t n)
{
    (void)c;
    (void)n;
    __atomic_fetch_sub(&core_live, 1, __ATOMIC_RELAXED);
    free(p);
}
static void e_lock(void *c) { (void)c; pthread_mutex_lock(&net_mutex); }
/* Something that happens right after this thread's next look at the core,
 * before it can sleep: the moment in which a wake-up could be lost. */
static _Thread_local void (*after_look)(void);
static void e_unlock(void *c)
{
    (void)c;
    pthread_mutex_unlock(&net_mutex);
    void (*f)(void) = after_look;
    after_look = NULL;
    if (f)
        f();
}
static void e_random(void *c, void *b, size_t n)
{
    static uint32_t x = 1;
    (void)c;
    for (size_t i = 0; i < n; i++)
        ((uint8_t *)b)[i] = (uint8_t)((x = x * 1103515245u + 12345u) >> 16);
}
static uint64_t e_usec(void *c) { (void)c; return clock_monotonic_ns() / 1000; }
static int e_xmit(void *c, struct pbuf *b) { (void)c; pb_free(b); return 0; }   /* a cable to nowhere */

struct net_stack *netk_stack(void) { return stack; }
uint64_t netk_now(void) { return clock_monotonic_ns() / MS; }
static int kicks;
void netk_kick(void) { __atomic_fetch_add(&kicks, 1, __ATOMIC_RELAXED); }

static int over;
static void *ticker(void *arg)          /* the net thread */
{
    (void)arg;
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        net_tick(stack, netk_now());
        nanosleep(&(struct timespec){ 0, 300000 }, NULL);
    }
    return NULL;
}
static pthread_t tick;
static void env_up(size_t tcp)
{
    static const struct net_env env = { .alloc = e_alloc, .free = e_free, .lock = e_lock, .unlock = e_unlock,
                                        .random = e_random, .usec = e_usec };
    static const struct net_config none;
    struct net_config cfg = none;
    struct net_ifconf c = { .mac = { 2, 0, 0, 0, 0, 1 }, .mtu = 1500, .xmit = e_xmit };
    cfg.tcp_limit = tcp;
    cfg.tcp_reserve = 8;                /* as netk.c */
    stack = net_new(&env, &cfg);
    int i = net_if_add(stack, &c);
    CHECK(net_if_setup(stack, i, 0x0a000001, 24, 0, netk_now()) == NET_OK);
    over = 0;
    pthread_create(&tick, NULL, ticker, NULL);
}
/* Everything was given back. */
static void env_down(void)
{
    struct net_tcp_usage u;
    __atomic_store_n(&over, 1, __ATOMIC_RELAXED);
    pthread_join(tick, NULL);
    CHECK(sock_count() == 0);
    net_tcp_drop_closed(stack, netk_now());
    net_tcp_usage_get(stack, &u);
    CHECK(u.conns == 0 && u.syns == 0 && u.bytes == 0);
    net_free(stack);
    CHECK(core_live == 0 && heap_live == 0 && asleep == 0);
}

/* ---- programs ---- */
struct prog { struct process p; struct cred c; };
static struct process *prog(struct prog *g, int pid, uint32_t uid, uint64_t privs)
{
    memset(g, 0, sizeof(*g));
    g->p.pid = pid;
    g->c.uid = uid;
    g->c.privs = privs;
    g->p.cred = &g->c;
    return &g->p;
}
static long p_close(struct process *p, long fd)
{
    pthread_mutex_lock(&vfs);
    struct file *f = p->fds.fd[fd];
    p->fds.fd[fd] = NULL;
    pthread_mutex_unlock(&vfs);
    if (!f)
        return C2O_EBADF;
    vfs_close(f);
    return 0;
}
static void p_end(struct process *p)
{
    for (int i = 0; i < FD_INLINE; i++)
        p_close(p, i);
}
/* The same open file in another place (dup2, a child's map, a channel). */
static long p_dup(struct process *from, long fd, struct process *to)
{
    return fd_install(&to->fds, fd_get(&from->fds, fd));
}
static long p_rw(struct process *p, long fd, void *b, size_t n, int write)
{
    struct file *f = fd_get(&p->fds, fd);
    if (!f)
        return C2O_EBADF;
    struct iobuf io = { &p->vm.pt, U(b) };
    long r = write ? f->v->ops->write(f->v, 0, &io, n) : f->v->ops->read(f->v, 0, &io, n);
    vfs_close(f);
    return r;
}
static long p_read(struct process *p, long fd, void *b, size_t n) { return p_rw(p, fd, b, n, 0); }
static long p_write(struct process *p, long fd, const void *b, size_t n) { return p_rw(p, fd, (void *)(uintptr_t)b, n, 1); }
static unsigned p_ready(struct process *p, long fd)
{
    struct waitq *q;
    struct file *f = fd_get(&p->fds, fd);
    unsigned r = f->v->ops->ready(f->v, &q);
    vfs_close(f);
    return r;
}
#endif
