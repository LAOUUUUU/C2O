/* Sockets as file descriptors (N1, decision 034; TCP: N2b, decision 037): the
 * calls 78 to 84 and 86 to 88, and read, write, wait_many and close on them.
 * What is TCP's own is in stream.c. Our own code.
 *
 * A socket is a vnode (C2O_T_SOCKET) with exactly one open file, however
 * many fds share it. Every call holds a reference to that file, and the
 * core's socket is closed when the last one goes (sock_closed, outside the
 * VFS lock), so the core's rule holds: close comes last.
 *
 * Reads that block when the last fd is closed: their own references keep
 * the file, so nobody would ever wake them. The VFS tells how many
 * references are left whenever one goes (sock_dropped); once there are only
 * those of blocked calls, no fd can lead here again, and they end with
 * C2O_EBADF. (A wait_many on the socket counts as one that still may.)
 *
 * Bytes go straight between the program's memory and the packet's buffer,
 * outside the stack's lock. */
#include "sock_int.h"
#include "clock.h"
#include "cred.h"
#include "kernel.h"
#include "kmalloc.h"
#include "process.h"
#include "timer.h"
#include "uaccess.h"

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))
_Static_assert(C2O_DGRAM_MAX == NET_UDP_MAX, "one datagram");

static struct kmutex list_lock = KMUTEX_INIT("sockets");
static struct sockfd *list;
static uint64_t next_id = 1;

unsigned sock_count(void)
{
    unsigned n = 0;
    kmutex_lock(&list_lock);
    for (struct sockfd *s = list; s; s = s->next)
        n++;
    kmutex_unlock(&list_lock);
    return n;
}

static uint64_t min64(uint64_t a, uint64_t b) { return a < b ? a : b; }

/* ---- waiting ---- */

/* The core's callback, its lock held. */
static void sock_wake(void *ctx) { waitq_wake_all(&((struct sockfd *)ctx)->q); }

/* refs references to the file are left: is anybody but the blocked calls
 * among them? Once not, never again. */
static void sock_orphan(struct sockfd *s, uint32_t refs)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);    /* the count after the reference that went */
    if (refs > __atomic_load_n(&s->blocked, __ATOMIC_SEQ_CST))
        return;
    __atomic_store_n(&s->gone, 1, __ATOMIC_SEQ_CST);
    waitq_wake_all(&s->q);
}

static int late(const struct sock_wait *w) { return w->until && counter_now() >= w->until; }

long sock_block(struct sockfd *s, uint32_t seq, struct sock_wait *w)
{
    if (w->now || __atomic_load_n(&s->nonblock, __ATOMIC_RELAXED))
        return C2O_EAGAIN;
    /* Counted first, then the references: whoever drops the last other one
     * sees the count, or we see that it went. */
    __atomic_fetch_add(&s->blocked, 1, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);    /* also under emulation (kmutex.c) */
    sock_orphan(s, vfs_file_refs(s->file));
    int why = sched_block(&s->q, seq, w->until, 1);
    __atomic_fetch_sub(&s->blocked, 1, __ATOMIC_SEQ_CST);
    /* Also when it was woken, or many wakes for nothing would hide the time. */
    if (why == SCHED_TIMEOUT || late(w))
        w->now = 1;                     /* one last look */
    return why == SCHED_INTR ? C2O_EINTR : 0;
}

long sock_pause(struct sockfd *s, const struct sock_wait *w)
{
    if (late(w))
        return C2O_EAGAIN;
    /* With a count that is past it doesn't sleep, but says if a signal is there. */
    return sched_block(&s->q, waitq_seq(&s->q) - 1, 0, 1) == SCHED_INTR ? C2O_EINTR : 0;
}

static void sock_dropped(struct vnode *v, uint32_t refs) { sock_orphan(container_of(v, struct sockfd, v), refs); }

/* The first datagram, waiting for one as w says: 0 and *b (free it), or an
 * error. later (w->now is set then): a pending error is for the next call to
 * tell, and gives C2O_EAGAIN here (net_sock_take). */
static long sock_take(struct sockfd *s, struct sock_wait *w, int later, struct pbuf **b, struct net_msg *m)
{
    for (;;) {
        uint32_t seq = waitq_seq(&s->q);
        if (sock_gone(s))
            return C2O_EBADF;
        int e = net_sock_take(netk_stack(), s->k, b, m, later);
        if (e != NET_EAGAIN)
            return netabi_err(e);
        long r = sock_block(s, seq, w);
        if (r)
            return r;
    }
}

static unsigned sock_ready(struct vnode *v, struct waitq **q)
{
    struct sockfd *s = container_of(v, struct sockfd, v);
    *q = &s->q;
    if (s->t)
        return stream_ready(s);
    /* A datagram is sent or refused at once: writing never waits. */
    return C2O_WAIT_WRITE | (net_sock_ready(netk_stack(), s->k) ? C2O_WAIT_READ : 0);
}

/* ---- as a file ---- */

static long sock_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n)
{
    (void)off;
    struct sockfd *s = container_of(v, struct sockfd, v);
    struct sock_wait w = { 0 };
    struct pbuf *b;
    if (!n)
        return 0;
    if (s->t)
        return stream_recv(s, &(struct stream_piece){ *io, n }, 1, 0, &w);
    long r = sock_take(s, &w, 0, &b, 0);
    if (r)
        return r;
    if (n > b->len)
        n = b->len;
    r = n && io_out(io, 0, b->data, n) ? C2O_EFAULT : (long)n;
    pb_free(b);
    return r;
}

/* One datagram of len bytes from io to to (0: the peer): 0 or an error.
 * later: as for sock_take. */
static long sock_send(struct sockfd *s, const struct iobuf *io, uint64_t len, const struct net_addr *to,
                      uint16_t port, int later)
{
    if (len > C2O_DGRAM_MAX)
        return C2O_EMSGSIZE;
    struct pbuf *b = net_sock_buf(netk_stack(), (uint32_t)len);
    if (!b)
        return C2O_ENOMEM;
    if (len && io_in(io, 0, b->data, len)) {
        pb_free(b);
        return C2O_EFAULT;
    }
    int e = net_sock_send_buf(netk_stack(), s->k, b, to, port, later, netk_now());
    netk_kick();
    return netabi_err(e);
}

static long sock_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n)
{
    (void)off;
    struct sockfd *s = container_of(v, struct sockfd, v);
    if (s->t)
        return stream_send(s, io, n, 0, 0, &(struct sock_wait){ 0 });
    long r = sock_send(s, io, n, 0, 0, 0);
    return r ? r : (long)n;
}

static void sock_stat(struct vnode *v, struct c2o_stat *st)
{
    st->type = C2O_T_SOCKET;
    st->nlink = 0;
    st->size = 0;
    st->ino = container_of(v, struct sockfd, v)->id;
}

/* The last reference went: no call is in here, and none can come. */
static void sock_closed(struct vnode *v)
{
    struct sockfd *s = container_of(v, struct sockfd, v);
    if (s->t) {
        net_tcp_close(netk_stack(), s->t, netk_now());
        netk_kick();
    } else if (s->k) {
        net_sock_close(netk_stack(), s->k);
    }
    kmutex_lock(&list_lock);
    struct sockfd **pp = &list;
    while (*pp != s)
        pp = &(*pp)->next;
    *pp = s->next;
    kmutex_unlock(&list_lock);
}
static void sock_release(struct vnode *v) { kfree(container_of(v, struct sockfd, v)); }

static const struct vnode_ops sock_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_WHOLE_IO, .read = sock_read, .write = sock_write, .stat = sock_stat,
    .ready = sock_ready, .dropped = sock_dropped, .close = sock_closed, .release = sock_release,
};

/* ---- the calls ---- */

/* A socket without anything of the core's yet, for a program of p. */
static struct sockfd *sock_new(struct process *p, int stream, int nonblock)
{
    struct sockfd *s = kmalloc(sizeof(*s));
    if (!s)
        return 0;
    memset(s, 0, sizeof(*s));
    s->v = (struct vnode){ &sock_ops, 1, C2O_T_SOCKET, 0 };
    s->rx = (struct kmutex)KMUTEX_INIT("socket read");
    s->tx = (struct kmutex)KMUTEX_INIT("socket write");
    s->stream = !!stream;
    s->nonblock = nonblock;
    s->owner = p->pid;
    s->uid = p->cred ? p->cred->uid : 0;
    s->admin = cred_has(p->cred, C2O_PRIV_NET_ADMIN);
    return s;
}

/* With list_lock. */
static void sock_list(struct sockfd *s)
{
    s->id = next_id++;
    s->next = list;
    list = s;
}

/* A datagram socket of the core's: 0 or an error. The limits are ours. */
static long dgram_open(struct sockfd *s)
{
    unsigned proc = 0, user = 0, all = 0;
    kmutex_lock(&list_lock);
    for (struct sockfd *x = list; x; x = x->next) {
        if (x->stream)
            continue;                   /* those have TCP's limits */
        all++;
        proc += x->owner == s->owner;
        user += !x->admin && x->uid == s->uid;
    }
    int ok = netabi_sock_ok(net_sock_max(netk_stack()), all, proc, user, s->admin);
    if (ok && (s->k = net_sock_open(netk_stack(), s->echo ? NET_SOCK_ECHO : NET_SOCK_UDP)))
        sock_list(s);
    kmutex_unlock(&list_lock);
    return s->k ? 0 : ok ? C2O_ENOMEM : C2O_EAGAIN;
}

/* An fd for s, which is in the list: the fd, or an error and s is closed. */
static long sock_install(struct process *p, struct sockfd *s)
{
    struct file *f;
    if (vfs_file_new(&s->v, C2O_O_READ | C2O_O_WRITE, &f)) {
        sock_closed(&s->v);
        kfree(s);
        return C2O_ENOMEM;
    }
    s->file = f;
    if (s->t)
        net_tcp_notify(netk_stack(), s->t, sock_wake, s);
    else
        net_sock_notify(netk_stack(), s->k, sock_wake, s);
    int fd = fd_install(&p->fds, f);
    if (fd < 0)
        vfs_close(f);
    return fd;
}

long sock_create(struct process *p, uint64_t family, uint64_t type, uint64_t proto, uint64_t flags)
{
    if (flags & ~(uint64_t)C2O_SOCK_NONBLOCK)
        return C2O_EINVAL;
    if (family != C2O_AF_INET)
        return C2O_EAFNOSUPPORT;
    int stream = type == C2O_SOCK_STREAM && (!proto || proto == C2O_PROTO_TCP);
    if (!stream && (type != C2O_SOCK_DGRAM || (proto && proto != C2O_PROTO_UDP && proto != C2O_PROTO_ICMP)))
        return C2O_EPROTONOSUPPORT;
    if (!netk_stack())
        return C2O_ENOMEM;
    struct sockfd *s = sock_new(p, stream, !!(flags & C2O_SOCK_NONBLOCK));
    if (!s)
        return C2O_ENOMEM;
    s->echo = !stream && proto == C2O_PROTO_ICMP;
    long r = stream ? stream_open(s) : dgram_open(s);
    if (r) {
        kfree(s);
        return r;
    }
    if (stream) {
        kmutex_lock(&list_lock);
        sock_list(s);
        kmutex_unlock(&list_lock);
    }
    return sock_install(p, s);
}

/* fd's file with a reference (vfs_close it) and its socket, or an error. */
static long sock_get(struct process *p, long fd, struct file **f, struct sockfd **s)
{
    *f = fd_get(&p->fds, fd);
    if (!*f)
        return C2O_EBADF;
    if ((*f)->v->ops != &sock_ops) {
        vfs_close(*f);
        return C2O_ENOTSOCK;
    }
    *s = container_of((*f)->v, struct sockfd, v);
    return 0;
}

static long addr_from_user(struct process *p, uint64_t at, uint64_t len, struct net_addr *a, uint16_t *port)
{
    struct c2o_sockaddr sa;
    if (len != sizeof(sa))
        return C2O_EINVAL;
    if (copy_from_user(&p->vm.pt, &sa, at, sizeof(sa)))
        return C2O_EFAULT;
    return netabi_addr_in(&sa, len, a, port);
}

/* An address to the program: its real size, at most len bytes of it. */
static long addr_to_user(struct process *p, const struct net_addr *a, uint16_t port, uint64_t at, uint64_t len)
{
    struct c2o_sockaddr sa;
    netabi_addr_out(a, port, &sa);
    len = min64(len, sizeof(sa));
    return len && copy_to_user(&p->vm.pt, at, &sa, len) ? C2O_EFAULT : (long)sizeof(sa);
}

/* A call's flags and deadline (C2O_MSG_*; known: the ones it has): 0 or an
 * error. */
static long wait_from(uint64_t flags, uint64_t known, uint64_t deadline, struct sock_wait *w)
{
    if (flags & ~(known | C2O_MSG_DEADLINE))
        return C2O_EINVAL;
    *w = (struct sock_wait){ .now = !!(flags & known & C2O_MSG_DONTWAIT) };
    if (!(flags & C2O_MSG_DEADLINE) || deadline == ~0ull)
        return 0;
    w->until = clock_ns_to_ticks(deadline, counter_freq());
    if (w->until == ~0ull)
        w->until = 0;                   /* the clock never gets there */
    else if (!w->until)
        w->now = 1;
    return 0;
}

long sock_bind(struct process *p, long fd, uint64_t addr, uint64_t len)
{
    struct file *f;
    struct sockfd *s;
    struct net_addr a;
    uint16_t port;
    long r = sock_get(p, fd, &f, &s);
    if (r)
        return r;
    r = addr_from_user(p, addr, len, &a, &port);
    if (!r && !s->echo && port && port < C2O_PORT_RESERVED && !cred_has(p->cred, C2O_PRIV_NET_ADMIN))
        r = C2O_EPRIV;
    if (!r)
        r = netabi_err(s->t ? net_tcp_bind(netk_stack(), s->t, &a, port)
                            : net_sock_bind(netk_stack(), s->k, &a, port));
    vfs_close(f);
    return r;
}

long sock_connect(struct process *p, long fd, uint64_t addr, uint64_t len, uint64_t flags, uint64_t deadline)
{
    struct file *f;
    struct sockfd *s;
    struct sock_wait w;
    struct net_addr a;
    uint16_t port;
    long r = wait_from(flags, C2O_MSG_DONTWAIT, deadline, &w);
    if (r || (r = sock_get(p, fd, &f, &s)))
        return r;
    r = addr_from_user(p, addr, len, &a, &port);
    if (!r)
        r = s->t ? stream_connect(s, &a, port, &w) : netabi_err(net_sock_connect(netk_stack(), s->k, &a, port));
    vfs_close(f);
    return r;
}

/* The same for a call that only streams have. */
static long stream_of(struct process *p, long fd, struct file **f, struct sockfd **s)
{
    long r = sock_get(p, fd, f, s);
    if (!r && !(*s)->t) {
        vfs_close(*f);
        r = C2O_EINVAL;
    }
    return r;
}

long sock_listen(struct process *p, long fd, uint64_t backlog, uint64_t flags)
{
    struct file *f;
    struct sockfd *s;
    if (flags)
        return C2O_EINVAL;
    long r = stream_of(p, fd, &f, &s);
    if (r)
        return r;
    r = netabi_err(net_tcp_listen(netk_stack(), s->t, (int)min64(backlog, C2O_BACKLOG_MAX)));
    vfs_close(f);
    return r;
}

long sock_shutdown(struct process *p, long fd, uint64_t how)
{
    struct file *f;
    struct sockfd *s;
    if (!how || (how != C2O_SHUT_ABORT && (how & ~(uint64_t)(C2O_SHUT_RD | C2O_SHUT_WR))))
        return C2O_EINVAL;
    long r = stream_of(p, fd, &f, &s);
    if (r)
        return r;
    /* The end goes behind what another thread is just copying, not into the
     * middle of it: a send counts that. (Nobody waits for the peer with this
     * lock.) A reset loses what is on its way in any case, and waits for
     * nothing. */
    if (how & C2O_SHUT_WR)
        kmutex_lock(&s->tx);
    if (how == C2O_SHUT_ABORT)
        net_tcp_abort(netk_stack(), s->t, netk_now());
    else
        r = netabi_err(net_tcp_shutdown(netk_stack(), s->t, (int)how, netk_now()));
    if (how & C2O_SHUT_WR)
        kmutex_unlock(&s->tx);
    netk_kick();
    vfs_close(f);
    return r;
}

long sock_accept(struct process *p, long fd, uint64_t addr, uint64_t len, uint64_t flags, uint64_t deadline)
{
    struct file *f;
    struct sockfd *l;
    struct sock_wait w;
    struct net_tcp *t = 0;
    long r = wait_from(flags & ~(uint64_t)C2O_SOCK_NONBLOCK, 0, deadline, &w);
    len = addr ? min64(len, sizeof(struct c2o_sockaddr)) : 0;
    if (!r && len && uaccess_check(&p->vm.pt, addr, len, 1))
        r = C2O_EFAULT;
    if (r || (r = stream_of(p, fd, &f, &l)))
        return r;
    /* All that can fail comes first, or the connection goes back. */
    struct sockfd *s = sock_new(p, 1, !!(flags & C2O_SOCK_NONBLOCK));
    r = s ? stream_accept(l, &t, &w) : C2O_ENOMEM;
    if (!r) {
        struct net_tcp_info i;
        net_tcp_info(netk_stack(), t, &i);
        r = len ? addr_to_user(p, &i.raddr, i.rport, addr, len) : 0;
        r = r < 0 ? r : 0;
    }
    struct file *nf = 0;
    if (!r)
        r = vfs_file_new(&s->v, C2O_O_READ | C2O_O_WRITE, &nf);
    if (!r) {
        kmutex_lock(&list_lock);
        sock_list(s);
        kmutex_unlock(&list_lock);
        s->file = nf;
        s->t = t;
        net_tcp_notify(netk_stack(), t, sock_wake, s);
        r = fd_install(&p->fds, nf);
        if (r < 0) {
            /* Closing it leaves the connection alone. */
            net_tcp_notify(netk_stack(), t, 0, 0);
            s->t = 0;
            vfs_close(nf);
        }
        s = 0;
    }
    if (r < 0 && t) {
        net_tcp_unaccept(netk_stack(), l->t, t, netk_now());
        netk_kick();
    }
    kfree(s);
    vfs_close(f);
    return r;
}

/* The next message of a batch, and what may be wrong with it. (recv's flags
 * are only an answer, so that a program may use its array again.) */
static long msg_in(struct process *p, uint64_t at, struct c2o_sockmsg *m, int sending)
{
    if (copy_from_user(&p->vm.pt, m, at, sizeof(*m)))
        return C2O_EFAULT;
    return (sending && m->flags) || m->ctl || m->ctl_len ? C2O_EINVAL : 0;
}

static long batch_check(struct process *p, uint64_t msgs, uint64_t n)
{
    if (!n || n > C2O_SOCK_BATCH)
        return C2O_EINVAL;
    return uaccess_check(&p->vm.pt, msgs, n * sizeof(struct c2o_sockmsg), 1) ? C2O_EFAULT : 0;
}

/* The messages as pieces of a stream: how many went, the last perhaps in
 * part, or an error if nothing did. */
static long stream_send_batch(struct process *p, struct sockfd *s, uint64_t msgs, uint64_t n, int more,
                              struct sock_wait *w)
{
    uint64_t i = 0;
    int held = 0, cut = 0;              /* held: the last text went with "more follows" */
    long r = 0;
    for (; i < n && !cut; i++) {
        uint64_t at = msgs + i * sizeof(struct c2o_sockmsg);
        struct c2o_sockmsg m;
        r = msg_in(p, at, &m, 1);
        if (!r && m.addr)
            r = C2O_EINVAL;
        struct iobuf io = { &p->vm.pt, m.buf };
        /* An error behind the first message is for the next call. */
        if (!r)
            r = stream_send(s, &io, m.len, more || i + 1 < n, i != 0, w);
        if (r >= 0) {
            if (r > 0)
                held = i + 1 < n;
            m.done = (uint64_t)r;
            cut = m.done < m.len;
            if (copy_to_user(&p->vm.pt, at, &m, sizeof(m)))
                r = C2O_EFAULT;         /* unmapped meanwhile; it was sent */
        }
        if (r < 0)
            break;
    }
    if (held && !more)
        stream_flush(s);                /* nothing followed after all */
    return i ? (long)i : r;
}

long sock_send_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags, uint64_t deadline)
{
    struct file *f;
    struct sockfd *s;
    struct sock_wait w;
    long r = wait_from(flags, C2O_MSG_DONTWAIT | C2O_MSG_MORE, deadline, &w);
    if (r || (r = batch_check(p, msgs, n)) || (r = sock_get(p, fd, &f, &s)))
        return r;
    if (s->t || (flags & C2O_MSG_MORE)) {
        r = s->t ? stream_send_batch(p, s, msgs, n, !!(flags & C2O_MSG_MORE), &w) : C2O_EINVAL;
        vfs_close(f);
        return r;
    }
    uint64_t i = 0;
    for (; i < n; i++) {
        uint64_t at = msgs + i * sizeof(struct c2o_sockmsg);
        struct c2o_sockmsg m;
        struct net_addr to;
        uint16_t port = 0;
        if ((r = msg_in(p, at, &m, 1)) || (m.addr && (r = addr_from_user(p, m.addr, m.addr_len, &to, &port))))
            break;
        struct iobuf io = { &p->vm.pt, m.buf };
        /* An earlier datagram's error, whenever it arrives, is for the next
         * call to report, not to be lost behind this one's count. */
        if ((r = sock_send(s, &io, m.len, m.addr ? &to : 0, port, i != 0)))
            break;
        m.done = m.len;
        if (copy_to_user(&p->vm.pt, at, &m, sizeof(m))) {
            r = C2O_EFAULT;             /* unmapped meanwhile; it was sent */
            i++;
            break;
        }
    }
    vfs_close(f);
    return i ? (long)i : r;
}

/* One datagram for the message at at: 0 or an error. later: as for sock_take. */
static long recv_one(struct process *p, struct sockfd *s, uint64_t at, struct sock_wait *w, int later)
{
    struct c2o_sockmsg m;
    long r = msg_in(p, at, &m, 0);
    if (r)
        return r;
    /* Everything found bad here takes no datagram. */
    uint64_t room = min64(m.len, C2O_DGRAM_MAX), alen = min64(m.addr_len, sizeof(struct c2o_sockaddr));
    if ((room && uaccess_check(&p->vm.pt, m.buf, room, 1)) ||
        (m.addr && alen && uaccess_check(&p->vm.pt, m.addr, alen, 1)))
        return C2O_EFAULT;
    struct pbuf *b;
    struct net_msg nm;
    if ((r = sock_take(s, w, later, &b, &nm)))
        return r;
    struct c2o_sockaddr from;
    netabi_addr_out(&nm.from, nm.port, &from);
    m.done = min64(b->len, room);
    m.full = b->len;
    m.flags = m.done < m.full ? C2O_MSG_TRUNC : 0;
    m.ifindex = nm.ifindex;
    m.ttl = nm.ttl;
    m.addr_len = m.addr ? sizeof(from) : 0;
    if ((m.done && copy_to_user(&p->vm.pt, m.buf, b->data, m.done)) ||
        (m.addr && alen && copy_to_user(&p->vm.pt, m.addr, &from, alen)) ||
        copy_to_user(&p->vm.pt, at, &m, sizeof(m)))
        r = C2O_EFAULT;                 /* unmapped meanwhile: the datagram is gone */
    pb_free(b);
    return r;
}

/* The messages as pieces of a stream, filled from one look at it: how many
 * got something (at the end: 1, with nothing in it), or an error. */
static long stream_recv_batch(struct process *p, struct sockfd *s, uint64_t msgs, uint64_t n, int peek,
                              struct sock_wait *w)
{
    struct stream_piece *v = kmalloc(n * sizeof(*v));
    struct c2o_sockmsg m;
    long r = 0;
    uint64_t want = 0, i;
    if (!v)
        return C2O_ENOMEM;
    /* Everything found bad here takes no bytes. */
    for (i = 0; i < n && !r; i++) {
        r = msg_in(p, msgs + i * sizeof(m), &m, 0);
        uint64_t len = min64(m.len, C2O_IO_MAX - want);
        if (!r && len && uaccess_check(&p->vm.pt, m.buf, len, 1))
            r = C2O_EFAULT;
        v[i] = (struct stream_piece){ { &p->vm.pt, m.buf }, len };
        want += len;
    }
    long got = r ? r : stream_recv(s, v, (int)n, peek, w);
    long left = got;
    for (i = 0; i < n && got >= 0; i++) {
        uint64_t at = msgs + i * sizeof(m), k = min64((uint64_t)left, v[i].n);
        if (msg_in(p, at, &m, 0) || (m.done = m.full = k, m.flags = 0, m.addr_len = 0, m.ifindex = m.ttl = 0,
                                     copy_to_user(&p->vm.pt, at, &m, sizeof(m))))
            got = C2O_EFAULT;           /* unmapped meanwhile: the bytes are gone */
        left -= (long)k;
        if (!left) {
            i++;
            break;
        }
    }
    kfree(v);
    return got < 0 ? got : (long)i;
}

long sock_recv_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags, uint64_t deadline)
{
    struct file *f;
    struct sockfd *s;
    struct sock_wait w;
    long r = wait_from(flags, C2O_MSG_DONTWAIT | C2O_MSG_PEEK, deadline, &w);
    if (r || (r = batch_check(p, msgs, n)) || (r = sock_get(p, fd, &f, &s)))
        return r;
    if (s->t || (flags & C2O_MSG_PEEK)) {
        r = s->t ? stream_recv_batch(p, s, msgs, n, !!(flags & C2O_MSG_PEEK), &w) : C2O_EINVAL;
        vfs_close(f);
        return r;
    }
    uint64_t i = 0;
    /* Behind the first message nothing waits, and an error is the next call's. */
    for (; i < n; i++) {
        uint64_t at = msgs + i * sizeof(struct c2o_sockmsg);
        if ((r = recv_one(p, s, at, &w, i != 0)))
            break;
        w.now = 1;
    }
    vfs_close(f);
    return i ? (long)i : r;
}

long sock_name(struct process *p, long fd, uint64_t which, uint64_t addr, uint64_t len)
{
    struct file *f;
    struct sockfd *s;
    struct net_sock_info i;
    if (which != C2O_NAME_LOCAL && which != C2O_NAME_PEER)
        return C2O_EINVAL;
    long r = sock_get(p, fd, &f, &s);
    if (r)
        return r;
    if (s->t) {
        struct net_tcp_info t;
        net_tcp_info(netk_stack(), s->t, &t);
        i = (struct net_sock_info){ .laddr = t.laddr, .raddr = t.raddr, .lport = t.lport, .rport = t.rport,
                                    .connected = t.state >= NET_TCP_ESTABLISHED };
    } else {
        net_sock_info(netk_stack(), s->k, &i);
    }
    if (which == C2O_NAME_LOCAL)
        r = addr_to_user(p, &i.laddr, i.lport, addr, len);
    else
        r = i.connected ? addr_to_user(p, &i.raddr, i.rport, addr, len) : C2O_ENOTCONN;
    vfs_close(f);
    return r;
}

static long opt_set(struct sockfd *s, uint64_t opt, uint32_t v)
{
    int core;
    if (s->t && opt != C2O_SO_NONBLOCK)
        return stream_set(s, opt, v);
    switch (opt) {
    case C2O_SO_NONBLOCK:
        if (v > 1)
            return C2O_EINVAL;
        __atomic_store_n(&s->nonblock, (int)v, __ATOMIC_RELAXED);
        return 0;
    case C2O_SO_TTL: core = NET_OPT_TTL; break;
    case C2O_SO_BROADCAST: core = NET_OPT_BROADCAST; break;
    case C2O_SO_IFINDEX: core = NET_OPT_IFINDEX; break;
    default: return C2O_EINVAL;
    }
    if (v > 255 || (opt == C2O_SO_BROADCAST && v > 1))
        return opt == C2O_SO_IFINDEX ? C2O_ENODEV : C2O_EINVAL;
    return netabi_err(net_sock_set(netk_stack(), s->k, core, (int)v));
}

static long opt_get(struct process *p, struct sockfd *s, uint64_t opt, uint64_t buf, uint64_t len)
{
    if (opt == C2O_SO_ERROR) {
        struct net_sock_err e;
        struct c2o_sockerr out = { 0 };
        if (len != sizeof(out))
            return C2O_EINVAL;
        if (uaccess_check(&p->vm.pt, buf, len, 1))
            return C2O_EFAULT;          /* and the error stays */
        if (s->t) {
            struct net_tcp_info i;
            net_tcp_info(netk_stack(), s->t, &i);
            out.error = netabi_err(net_tcp_error(netk_stack(), s->t));
            if (out.error)
                netabi_addr_out(&i.raddr, i.rport, &out.dst);
        } else if (net_sock_error(netk_stack(), s->k, &e)) {
            out.error = netabi_err(e.err);
            out.icmp_type = e.icmp_type;
            out.icmp_code = e.icmp_code;
            out.mtu = e.mtu;
            netabi_addr_out(&e.dst, e.port, &out.dst);
        }
        return copy_to_user(&p->vm.pt, buf, &out, sizeof(out)) ? C2O_EFAULT : (long)sizeof(out);
    }
    if (s->t && opt == C2O_SO_INFO) {
        struct c2o_tcpinfo i;
        stream_info(s, &i);
        len = min64(len, sizeof(i));
        return len && copy_to_user(&p->vm.pt, buf, &i, len) ? C2O_EFAULT : (long)sizeof(i);
    }
    uint32_t v;
    if (s->t && opt != C2O_SO_NONBLOCK) {
        long r = stream_get(s, opt, &v);
        if (r)
            return r;
        goto give;
    }
    struct net_sock_info i;
    if (s->k)
        net_sock_info(netk_stack(), s->k, &i);
    switch (opt) {
    case C2O_SO_NONBLOCK: v = (uint32_t)__atomic_load_n(&s->nonblock, __ATOMIC_RELAXED); break;
    case C2O_SO_TTL: v = i.ttl; break;
    case C2O_SO_BROADCAST: v = i.broadcast; break;
    case C2O_SO_IFINDEX: v = i.ifindex; break;
    default: return C2O_EINVAL;
    }
give:
    if (len != sizeof(v))
        return C2O_EINVAL;
    return copy_to_user(&p->vm.pt, buf, &v, sizeof(v)) ? C2O_EFAULT : (long)sizeof(v);
}

long sock_opt(struct process *p, long fd, uint64_t opt, uint64_t buf, uint64_t len, uint64_t set)
{
    struct file *f;
    struct sockfd *s;
    uint32_t v;
    if (set > 1)
        return C2O_EINVAL;
    long r = sock_get(p, fd, &f, &s);
    if (r)
        return r;
    if (!set)
        r = opt_get(p, s, opt, buf, len);
    else if (len != sizeof(v))
        r = C2O_EINVAL;
    else if (copy_from_user(&p->vm.pt, &v, buf, sizeof(v)))
        r = C2O_EFAULT;
    else
        r = opt_set(s, opt, v);
    vfs_close(f);
    return r;
}
