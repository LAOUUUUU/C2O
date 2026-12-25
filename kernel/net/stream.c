/* TCP sockets (N2b, decision 037): what a call does when it may have to wait,
 * and the way of a program's bytes into and out of the core's buffers. The
 * descriptors and the calls are sock.c's. Our own code.
 *
 * Nothing in the core waits. Every loop here has the same shape: the queue's
 * count, a look at the core, sleep until the count moves; so no wake-up is
 * lost, whenever it comes. Bytes are copied without the stack's lock, between
 * a get and its put, and one lock for each direction lets several threads
 * take turns. The caller's reference to the open file keeps the core's handle
 * all the while. */
#include "sock_int.h"
#include "kernel.h"

/* All of the largest read in one get, however its text lies in the chunks. */
#define RX_SPANS (C2O_IO_MAX / 4064 + 2)
#define TX_SPANS 8                      /* 32 KiB copied, then sent, then the next */

/* TCP's account is the user's (net_tcp_open). The one number that has no
 * limits there is not for people. */
static uint32_t account(uint32_t uid) { return uid == NET_TCP_NO_OWNER ? uid - 1 : uid; }

long stream_open(struct sockfd *s)
{
    int e = s->admin ? net_tcp_open_reserved(netk_stack(), account(s->uid), &s->t, netk_now())
                     : net_tcp_open(netk_stack(), account(s->uid), &s->t, netk_now());
    return e == NET_ENOSPC ? C2O_EAGAIN : netabi_err(e);        /* a limit, as NET_EDQUOT is */
}

static int to_there(struct sockfd *s, const struct net_addr *a, uint16_t port)
{
    struct net_tcp_info i;
    net_tcp_info(netk_stack(), s->t, &i);
    return i.raddr.u.v4 == a->u.v4 && i.rport == port;
}

long stream_connect(struct sockfd *s, const struct net_addr *a, uint16_t port, struct sock_wait *w)
{
    for (int waited = 0;; waited = 1) {
        uint32_t seq = waitq_seq(&s->q);
        if (sock_gone(s))
            return C2O_EBADF;
        int e = net_tcp_connect(netk_stack(), s->t, a, port, netk_now());
        netk_kick();
        /* Connected: news for the call that waited, or for the first after one
         * that had to end before it was decided. */
        if (e == NET_EISCONN
            && (waited || (__atomic_load_n(&s->untold, __ATOMIC_RELAXED) && to_there(s, a, port)))) {
            __atomic_store_n(&s->untold, 0, __ATOMIC_RELAXED);
            return 0;
        }
        if (waited && e == NET_EINVAL)
            return C2O_ENOTCONN;        /* it is over, and another call was told why */
        if (e == NET_EALREADY && !waited) {
            /* After a signal or a deadline the same call goes on waiting. */
            if (w->now || __atomic_load_n(&s->nonblock, __ATOMIC_RELAXED) || !to_there(s, a, port))
                return C2O_EALREADY;
        } else if (e != NET_EINPROGRESS && e != NET_EALREADY) {
            return netabi_err(e);
        }
        long r = sock_block(s, seq, w);
        if (r) {
            __atomic_store_n(&s->untold, 1, __ATOMIC_RELAXED);
            return r == C2O_EAGAIN ? C2O_EINPROGRESS : r;
        }
    }
}

long stream_accept(struct sockfd *s, struct net_tcp **out, struct sock_wait *w)
{
    for (;;) {
        uint32_t seq = waitq_seq(&s->q);
        if (sock_gone(s))
            return C2O_EBADF;
        int e = net_tcp_accept(netk_stack(), s->t, out);
        if (e != NET_EAGAIN)
            return netabi_err(e);
        long r = sock_block(s, seq, w);
        if (r)
            return r;
    }
}

/* One get, copy and put: the bytes taken over (0: the connection ended while
 * they were copied, the next get says how), or an error (C2O_EAGAIN: no room).
 * *bad: the program's memory went away after them. */
static long send_some(struct sockfd *s, const struct iobuf *io, uint64_t at, uint64_t n, int more, int later, int *bad)
{
    struct net_span v[TX_SPANS];
    uint32_t k = 0;
    kmutex_lock(&s->tx);
    long r = net_tcp_send_get(netk_stack(), s->t, n, v, TX_SPANS, later);
    if (r > 0) {
        for (int i = 0; i < TX_SPANS && !*bad; i++) {
            if (v[i].n && io_in(io, at + k, v[i].p, v[i].n))
                *bad = 1;
            else
                k += v[i].n;
        }
        k = net_tcp_send_put(netk_stack(), s->t, k, more || k < n, netk_now());
    }
    kmutex_unlock(&s->tx);
    if (r <= 0)
        return netabi_err((int)r);
    netk_kick();
    return k;
}

void stream_flush(struct sockfd *s)
{
    kmutex_lock(&s->tx);
    net_tcp_send_put(netk_stack(), s->t, 0, 0, netk_now());
    kmutex_unlock(&s->tx);
    netk_kick();
}

long stream_send(struct sockfd *s, const struct iobuf *io, uint64_t n, int more, int later, struct sock_wait *w)
{
    uint64_t done = 0;
    long r = 0;
    int bad = 0;
    while (done < n) {
        uint32_t seq = waitq_seq(&s->q);
        if (sock_gone(s)) {
            r = C2O_EBADF;
            break;
        }
        /* The peer may read as fast as this sends: it need never wait, but
         * must hear of its deadline and of signals. */
        if ((done || later) && (r = sock_pause(s, w)))
            break;
        r = send_some(s, io, done, n - done, more, later || done, &bad);
        if (r >= 0)
            done += (uint64_t)r;
        else if (r == C2O_EAGAIN)
            r = sock_block(s, seq, w);
        if (bad)
            r = C2O_EFAULT;
        if (r < 0)
            break;
    }
    if (done && done < n && !more)
        stream_flush(s);
    return done || !n ? (long)done : r;
}

/* v's bytes to the pieces: how many before the first that can't be written. */
static uint32_t hand_out(const struct net_span *v, const struct stream_piece *p)
{
    uint32_t done = 0;
    uint64_t at = 0;                    /* in *p */
    for (int i = 0; i < RX_SPANS; i++)
        for (uint32_t k = 0; k < v[i].n;) {
            while (at == p->n) {        /* the sum of the pieces is no less than v's */
                p++;
                at = 0;
            }
            uint64_t left = p->n - at;
            uint32_t n = left < v[i].n - k ? (uint32_t)left : v[i].n - k;
            if (io_out(&p->io, at, v[i].p + k, n))
                return done;
            k += n;
            at += n;
            done += n;
        }
    return done;
}

long stream_recv(struct sockfd *s, const struct stream_piece *p, int np, int peek, struct sock_wait *w)
{
    uint64_t want = 0;
    for (int i = 0; i < np; i++)
        want += p[i].n;
    if (want > C2O_IO_MAX)
        want = C2O_IO_MAX;
    if (!want)
        return 0;
    for (;;) {
        struct net_span v[RX_SPANS];
        uint32_t seq = waitq_seq(&s->q);
        if (sock_gone(s))
            return C2O_EBADF;
        kmutex_lock(&s->rx);
        long r = net_tcp_recv_get(netk_stack(), s->t, want, v, RX_SPANS);
        uint32_t k = 0;
        if (r > 0) {
            k = hand_out(v, p);
            net_tcp_recv_put(netk_stack(), s->t, peek ? 0 : k, netk_now());
        }
        kmutex_unlock(&s->rx);
        if (r > 0) {
            netk_kick();
            return k ? (long)k : C2O_EFAULT;
        }
        if (r != NET_EAGAIN)
            return netabi_err((int)r);
        r = sock_block(s, seq, w);
        if (r)
            return r;
    }
}

unsigned stream_ready(struct sockfd *s)
{
    unsigned e = net_tcp_events(netk_stack(), s->t);
    return (e & NET_TCP_IN ? C2O_WAIT_READ : 0) | (e & NET_TCP_OUT ? C2O_WAIT_WRITE : 0)
           | (e & NET_TCP_HUP ? C2O_WAIT_HUP : 0);
}

/* ---- options ---- */

static const struct { uint8_t core; uint32_t max; } opts[] = {
    [C2O_SO_TTL] = { NET_TCP_TTL, 255 },
    [C2O_SO_IFINDEX] = { NET_TCP_IFINDEX, ~0u },
    [C2O_SO_NODELAY] = { NET_TCP_NODELAY, 1 },
    [C2O_SO_KEEPALIVE] = { NET_TCP_KEEPALIVE, 1 },
    [C2O_SO_KEEPIDLE] = { NET_TCP_KEEPIDLE, ~0u },
    [C2O_SO_KEEPINTVL] = { NET_TCP_KEEPINTVL, ~0u },
    [C2O_SO_KEEPCNT] = { NET_TCP_KEEPCNT, ~0u },
    [C2O_SO_USER_TIMEOUT] = { NET_TCP_USER_TIMEOUT, ~0u },
    [C2O_SO_SNDBUF] = { NET_TCP_SNDBUF, ~0u },
    [C2O_SO_RCVBUF] = { NET_TCP_RCVBUF, ~0u },
};
#define NOPTS (sizeof(opts) / sizeof(opts[0]))

long stream_set(struct sockfd *s, uint64_t opt, uint32_t v)
{
    /* What it asks for elsewhere is always so here. */
    if (opt == C2O_SO_REUSEADDR)
        return v > 1 ? C2O_EINVAL : 0;
    if (opt >= NOPTS || !opts[opt].core || v > opts[opt].max)
        return C2O_EINVAL;
    int e = net_tcp_set(netk_stack(), s->t, opts[opt].core, v, netk_now());
    netk_kick();
    return netabi_err(e);
}

long stream_get(struct sockfd *s, uint64_t opt, uint32_t *v)
{
    if (opt == C2O_SO_REUSEADDR) {
        *v = 1;
        return 0;
    }
    if (opt >= NOPTS || !opts[opt].core)
        return C2O_EINVAL;
    return netabi_err(net_tcp_get(netk_stack(), s->t, opts[opt].core, v));
}

_Static_assert(C2O_TCP_LISTEN == NET_TCP_LISTEN && C2O_TCP_ESTABLISHED == NET_TCP_ESTABLISHED
               && C2O_TCP_TIME_WAIT == NET_TCP_TIME_WAIT, "the states have the core's numbers");

void stream_info(struct sockfd *s, struct c2o_tcpinfo *out)
{
    struct net_tcp_info i;
    net_tcp_info(netk_stack(), s->t, &i);
    *out = (struct c2o_tcpinfo){
        .state = i.state, .error = netabi_err(i.error), .soft_error = netabi_err(i.soft_error),
        .flags = (i.sack ? C2O_TCPI_SACK : 0) | (i.timestamps ? C2O_TCPI_TIMESTAMPS : 0) | (i.ecn ? C2O_TCPI_ECN : 0),
        .unread = i.unread, .unsent = i.unsent, .unacked = i.unacked, .waiting = i.accept_waiting, .mss = i.mss,
        .cwnd = i.cwnd, .snd_wnd = i.snd_wnd, .rcv_wnd = i.rcv_wnd, .rtt_us = i.srtt_us, .rto_ms = i.rto_ms,
        .retries = i.retries, .mem = i.mem,
    };
}
