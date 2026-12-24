/* Sockets as file descriptors (N1, decision 034): the calls 78 to 84, and
 * read, write, wait_many and close on them. Our own code.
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
#include "c2o_abi.h"
#include "cred.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "netabi.h"
#include "netk.h"
#include "process.h"
#include "thread.h"
#include "uaccess.h"
#include "vfs.h"

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))
_Static_assert(C2O_DGRAM_MAX == NET_UDP_MAX, "one datagram");

struct sockfd {
    struct vnode v;
    struct net_sock *k;
    struct waitq q;                     /* something can be read, or no fd is left */
    const struct file *file;            /* its open file */
    uint32_t blocked;                   /* calls waiting in q, each with a reference to file (atomic) */
    int gone;                           /* only theirs are left (atomic) */
    int nonblock;                       /* atomic */
    uint8_t echo;
    int owner;                          /* the pid that made it ... */
    uint32_t uid;                       /* ... and its user, whoever has it now ... */
    int admin;                          /* ... or a holder of NET_ADMIN: not in the user's count */
    uint64_t id;
    struct sockfd *next;
};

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

/* ---- waiting ---- */

/* The core's callback, its lock held. */
static void sock_wake(void *ctx) { waitq_wake_all(&((struct sockfd *)ctx)->q); }

/* refs references to the file are left: is anybody but the blocked calls
 * among them? Once not, never again. */
static void sock_orphan(struct sockfd *s, uint32_t refs)
{
    if (refs > __atomic_load_n(&s->blocked, __ATOMIC_SEQ_CST))
        return;
    __atomic_store_n(&s->gone, 1, __ATOMIC_SEQ_CST);
    waitq_wake_all(&s->q);
}

static void sock_dropped(struct vnode *v, uint32_t refs) { sock_orphan(container_of(v, struct sockfd, v), refs); }

/* The first datagram, waiting for one unless nowait: 0 and *b (free it), or
 * an error. later (with nowait): a pending error is for the next call to
 * tell, and gives C2O_EAGAIN here (net_sock_take). */
static long sock_take(struct sockfd *s, int nowait, int later, struct pbuf **b, struct net_msg *m)
{
    for (;;) {
        uint32_t seq = waitq_seq(&s->q);
        if (__atomic_load_n(&s->gone, __ATOMIC_SEQ_CST))
            return C2O_EBADF;
        int e = net_sock_take(netk_stack(), s->k, b, m, later);
        if (e != NET_EAGAIN)
            return netabi_err(e);
        if (nowait || __atomic_load_n(&s->nonblock, __ATOMIC_RELAXED))
            return C2O_EAGAIN;
        /* Counted first, then the references: whoever drops the last other
         * one sees the count, or we see that it went. */
        __atomic_fetch_add(&s->blocked, 1, __ATOMIC_SEQ_CST);
        sock_orphan(s, vfs_file_refs(s->file));
        int why = waitq_wait_intr(&s->q, seq);
        __atomic_fetch_sub(&s->blocked, 1, __ATOMIC_SEQ_CST);
        if (why == SCHED_INTR)
            return C2O_EINTR;
    }
}

static unsigned sock_ready(struct vnode *v, struct waitq **q)
{
    struct sockfd *s = container_of(v, struct sockfd, v);
    *q = &s->q;
    /* A datagram is sent or refused at once: writing never waits. */
    return C2O_WAIT_WRITE | (net_sock_ready(netk_stack(), s->k) ? C2O_WAIT_READ : 0);
}

/* ---- as a file ---- */

static long sock_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n)
{
    (void)off;
    struct pbuf *b;
    if (!n)
        return 0;
    long r = sock_take(container_of(v, struct sockfd, v), 0, 0, &b, 0);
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
    long r = sock_send(container_of(v, struct sockfd, v), io, n, 0, 0, 0);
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
    net_sock_close(netk_stack(), s->k);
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

long sock_create(struct process *p, uint64_t family, uint64_t type, uint64_t proto, uint64_t flags)
{
    if (flags & ~(uint64_t)C2O_SOCK_NONBLOCK)
        return C2O_EINVAL;
    if (family != C2O_AF_INET)
        return C2O_EAFNOSUPPORT;
    if (type != C2O_SOCK_DGRAM || (proto && proto != C2O_PROTO_UDP && proto != C2O_PROTO_ICMP))
        return C2O_EPROTONOSUPPORT;
    if (!netk_stack())
        return C2O_ENOMEM;
    struct sockfd *s = kmalloc(sizeof(*s));
    if (!s)
        return C2O_ENOMEM;
    memset(s, 0, sizeof(*s));
    s->v = (struct vnode){ &sock_ops, 1, C2O_T_SOCKET, 0 };
    s->echo = proto == C2O_PROTO_ICMP;
    s->nonblock = !!(flags & C2O_SOCK_NONBLOCK);
    s->owner = p->pid;
    s->uid = p->cred ? p->cred->uid : 0;
    s->admin = cred_has(p->cred, C2O_PRIV_NET_ADMIN);
    unsigned proc = 0, user = 0, all = 0;
    kmutex_lock(&list_lock);
    for (struct sockfd *x = list; x; x = x->next) {
        all++;
        proc += x->owner == p->pid;
        user += !x->admin && x->uid == s->uid;
    }
    int ok = netabi_sock_ok(net_sock_max(netk_stack()), all, proc, user, s->admin);
    if (ok && (s->k = net_sock_open(netk_stack(), s->echo ? NET_SOCK_ECHO : NET_SOCK_UDP))) {
        s->id = next_id++;
        s->next = list;
        list = s;
    }
    kmutex_unlock(&list_lock);
    if (!s->k) {
        kfree(s);
        return ok ? C2O_ENOMEM : C2O_EAGAIN;
    }
    struct file *f;
    if (vfs_file_new(&s->v, C2O_O_READ | C2O_O_WRITE, &f)) {
        sock_closed(&s->v);
        kfree(s);
        return C2O_ENOMEM;
    }
    s->file = f;
    net_sock_notify(netk_stack(), s->k, sock_wake, s);
    int fd = fd_install(&p->fds, f);
    if (fd < 0)
        vfs_close(f);
    return fd;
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
        r = netabi_err(net_sock_bind(netk_stack(), s->k, &a, port));
    vfs_close(f);
    return r;
}

long sock_connect(struct process *p, long fd, uint64_t addr, uint64_t len)
{
    struct file *f;
    struct sockfd *s;
    struct net_addr a;
    uint16_t port;
    long r = sock_get(p, fd, &f, &s);
    if (r)
        return r;
    r = addr_from_user(p, addr, len, &a, &port);
    if (!r)
        r = netabi_err(net_sock_connect(netk_stack(), s->k, &a, port));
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

long sock_send_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags)
{
    struct file *f;
    struct sockfd *s;
    if (flags & ~(uint64_t)C2O_MSG_DONTWAIT)
        return C2O_EINVAL;
    long r = batch_check(p, msgs, n);
    if (r || (r = sock_get(p, fd, &f, &s)))
        return r;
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

static uint64_t min64(uint64_t a, uint64_t b) { return a < b ? a : b; }

/* One datagram for the message at at: 0 or an error. later: as for sock_take. */
static long recv_one(struct process *p, struct sockfd *s, uint64_t at, int nowait, int later)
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
    if ((r = sock_take(s, nowait, later, &b, &nm)))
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

long sock_recv_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags)
{
    struct file *f;
    struct sockfd *s;
    if (flags & ~(uint64_t)C2O_MSG_DONTWAIT)
        return C2O_EINVAL;
    long r = batch_check(p, msgs, n);
    if (r || (r = sock_get(p, fd, &f, &s)))
        return r;
    uint64_t i = 0;
    /* Behind the first message nothing waits, and an error is the next call's. */
    for (; i < n; i++) {
        uint64_t at = msgs + i * sizeof(struct c2o_sockmsg);
        if ((r = recv_one(p, s, at, i || (flags & C2O_MSG_DONTWAIT), i != 0)))
            break;
    }
    vfs_close(f);
    return i ? (long)i : r;
}

/* An address to the program: its real size, at most len bytes of it. */
static long addr_to_user(struct process *p, const struct net_addr *a, uint16_t port, uint64_t at, uint64_t len)
{
    struct c2o_sockaddr sa;
    netabi_addr_out(a, port, &sa);
    len = min64(len, sizeof(sa));
    return len && copy_to_user(&p->vm.pt, at, &sa, len) ? C2O_EFAULT : (long)sizeof(sa);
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
    net_sock_info(netk_stack(), s->k, &i);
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
        if (net_sock_error(netk_stack(), s->k, &e)) {
            out.error = netabi_err(e.err);
            out.icmp_type = e.icmp_type;
            out.icmp_code = e.icmp_code;
            out.mtu = e.mtu;
            netabi_addr_out(&e.dst, e.port, &out.dst);
        }
        return copy_to_user(&p->vm.pt, buf, &out, sizeof(out)) ? C2O_EFAULT : (long)sizeof(out);
    }
    struct net_sock_info i;
    net_sock_info(netk_stack(), s->k, &i);
    uint32_t v;
    switch (opt) {
    case C2O_SO_NONBLOCK: v = (uint32_t)__atomic_load_n(&s->nonblock, __ATOMIC_RELAXED); break;
    case C2O_SO_TTL: v = i.ttl; break;
    case C2O_SO_BROADCAST: v = i.broadcast; break;
    case C2O_SO_IFINDEX: v = i.ifindex; break;
    default: return C2O_EINVAL;
    }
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
