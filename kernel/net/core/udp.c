/* UDP (RFC 768, RFC 1122 4.1) and the sockets, ICMP echo sockets included.
 * Ports and echo identifiers come from the random source (RFC 6056,
 * algorithm 1). Our own code. */
#include "internal.h"
#ifdef C2O_NET_TCP
#include "tcp_int.h"
#endif

/* ---- queues and errors ---- */

/* What a queue of so many bytes takes from the shared room: all but its own
 * minimum. */
static size_t shared(const struct net_stack *s, size_t bytes) { return bytes > s->rq_min ? bytes - s->rq_min : 0; }

/* All queues together have a part of the pool, so what nobody reads can't
 * take the buffers that arriving frames need. In it, the first rq_min bytes
 * of every queue are its own: an empty queue always takes one datagram of an
 * Ethernet frame's size. The rest is shared, and a queue may take as much
 * of it as is still free (dynamic threshold): one that nobody reads leaves
 * half of it to the others, n of them leave 1/(n+1). */
void sock_deliver(struct net_stack *s, struct net_sock *k, struct pbuf *b)
{
    uint32_t n = (uint32_t)pb_charge(b);
    size_t was = shared(s, k->rq_bytes), then = shared(s, k->rq_bytes + (size_t)n);
    if (k->rq_n >= NET_RQ_PACKETS || n > NET_RQ_BYTES - k->rq_bytes || then > s->rq_room - s->rq_shared) {
        s->st.rq_full++;
        pb_free(b);
        return;
    }
    b->next = NULL;
    if (k->rq_tail)
        k->rq_tail->next = b;
    else
        k->rq_head = b;
    k->rq_tail = b;
    k->rq_n++;
    k->rq_bytes += n;
    s->rq_bytes += n;
    s->rq_shared += then - was;
    if (k->ready)
        k->ready(k->ready_ctx);
}

/* ip[0..len) is a datagram of ours, or the start of one: which socket sent
 * it, and tell it. */
void sock_fail(struct net_stack *s, const uint8_t *ip, size_t len, const struct net_sock_err *e,
               uint32_t arrived, int ifindex)
{
    if (len < IP_HLEN || ip[0] >> 4 != 4)
        return;
    size_t hlen = (size_t)(ip[0] & 15) * 4;
    if (hlen < IP_HLEN || len < hlen + 8 || (get16(ip + 6) & IP_OFFMASK))
        return;
    uint32_t src = get32(ip + 12), dst = get32(ip + 16);
    const uint8_t *t = ip + hlen;
    /* An ICMP error must come to the address the datagram left from, and
     * nothing from the wire speaks about the loopback. */
    if ((arrived && src != arrived) || (ip_is_loop(src) && ifindex != NET_LOOPBACK))
        return;
#ifdef C2O_NET_TCP
    if (ip[9] == IP_TCP) {
        if (!arrived)           /* those from the wire go to tcp_icmp, which looks closer */
            tcp_unsent(s, src, dst, t, e);
        return;
    }
#endif
    int type = ip[9] == IP_UDP ? NET_SOCK_UDP : ip[9] == IP_ICMP && t[0] == 8 ? NET_SOCK_ECHO : 0;
    if (!type)
        return;
    uint16_t lport = get16(type == NET_SOCK_UDP ? t : t + 4);
    uint16_t rport = type == NET_SOCK_UDP ? get16(t + 2) : get16(t + 6);
    if (!lport)
        return;                 /* that would be every socket without a port yet */
    struct net_sock *best = NULL;
    for (struct net_sock *k = s->socks; k; k = k->next) {
        if (k->type != type || k->lport != lport || (k->laddr && k->laddr != src)
            || (k->ifindex && k->ifindex != ifindex && ifindex != NET_LOOPBACK))
            continue;
        if (k->connected && (k->raddr != dst || (type == NET_SOCK_UDP && k->rport != rport)))
            continue;
        if (!best || k->connected)
            best = k;
    }
    if (!best)
        return;
    best->error = *e;
    best->error.dst = net_addr4(dst);
    best->error.port = rport;
    best->has_err = 1;
    if (best->ready)
        best->ready(best->ready_ctx);
}

/* ---- input ---- */

void udp_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now)
{
    const uint8_t *u = b->data + in->hlen;
    uint32_t len = b->len - in->hlen;
    s->st.udp_rx++;
    uint32_t ulen = len >= UDP_HLEN ? get16(u + 4) : 0;
    if (ulen < UDP_HLEN || ulen > len || !get16(u + 2)) {
        s->st.udp_bad++;
        pb_free(b);
        return;
    }
    if (get16(u + 6) && ck_finish(ck_add(ck_pseudo4(in->src, in->dst, IP_UDP, (uint16_t)ulen), u, ulen))) {
        s->st.udp_bad_checksum++;
        pb_free(b);
        return;
    }
    uint16_t sport = get16(u), dport = get16(u + 2);
    /* At most one socket can match: bind, connect and the interface option
     * refuse two that could. */
    struct net_sock *best = NULL;
    for (struct net_sock *k = s->socks; k; k = k->next) {
        if (k->type != NET_SOCK_UDP || k->lport != dport || (k->ifindex && k->ifindex != in->ifindex)
            || (in->unconfigured && !k->ifindex))
            continue;
        if (k->connected && (k->raddr != in->src || k->rport != sport))
            continue;
        if (k->laddr && k->laddr != in->dst)
            continue;
        best = k;
        break;
    }
    if (!best) {
        s->st.udp_no_port++;
        icmp_send_error(s, b, in, 3, 3, now);
        pb_free(b);
        return;
    }
    pb_pull(b, in->hlen + UDP_HLEN);
    pb_trim(b, ulen - UDP_HLEN);
    b->from = in->src;
    b->from_port = sport;
    b->ifindex = in->ifindex;
    b->ttl = in->ttl;
    sock_deliver(s, best, b);
}

/* ---- sockets ---- */

struct net_sock *net_sock_open(struct net_stack *s, int type)
{
    if (type != NET_SOCK_UDP && type != NET_SOCK_ECHO)
        return NULL;
    net_lock(s);
    struct net_sock *k = NULL;
    if (s->nsocks < s->sock_max)
        k = s->env.alloc(s->env.ctx, sizeof(*k));
    if (k) {
        memset(k, 0, sizeof(*k));
        k->type = (uint8_t)type;
        k->ttl = 64;
        k->next = s->socks;
        s->socks = k;
        s->nsocks++;
    }
    net_unlock(s);
    return k;
}

unsigned net_sock_max(const struct net_stack *s) { return s->sock_max; }

static void destroy(struct net_stack *s, struct net_sock *k)
{
    while (k->rq_head) {
        struct pbuf *b = k->rq_head;
        k->rq_head = b->next;
        pb_free(b);
    }
    s->rq_bytes -= k->rq_bytes;
    s->rq_shared -= shared(s, k->rq_bytes);
    s->nsocks--;
    s->env.free(s->env.ctx, k, sizeof(*k));
}

void net_sock_close(struct net_stack *s, struct net_sock *k)
{
    if (!k)
        return;
    net_lock(s);
    struct net_sock **at = &s->socks;
    while (*at && *at != k)
        at = &(*at)->next;
    if (*at) {
        *at = k->next;
        destroy(s, k);
    }
    net_unlock(s);
}

void sock_close_all(struct net_stack *s)
{
    while (s->socks) {
        struct net_sock *k = s->socks;
        s->socks = k->next;
        destroy(s, k);
    }
}

void net_sock_notify(struct net_stack *s, struct net_sock *k, void (*ready)(void *), void *ctx)
{
    net_lock(s);
    k->ready = ready;
    k->ready_ctx = ctx;
    net_unlock(s);
}

/* Would k, at (addr, port), take what another socket has? */
static int taken(const struct net_stack *s, const struct net_sock *k, uint32_t addr, uint16_t port)
{
    for (const struct net_sock *o = s->socks; o; o = o->next)
        if (o != k && o->type == k->type && o->lport == port && (!o->laddr || !addr || o->laddr == addr)
            && (!o->ifindex || !k->ifindex || o->ifindex == k->ifindex))
            return 1;
    return 0;
}

int net_sock_set(struct net_stack *s, struct net_sock *k, int opt, int value)
{
    net_lock(s);
    int err = NET_OK;
    if (opt == NET_OPT_TTL && value >= 1 && value <= 255)
        k->ttl = (uint8_t)value;
    else if (opt == NET_OPT_BROADCAST)
        k->broadcast = !!value;
    else if (opt == NET_OPT_IFINDEX && value && !net_ifc(s, value))
        err = NET_ENODEV;
    else if (opt == NET_OPT_IFINDEX) {
        uint8_t was = k->ifindex;
        k->ifindex = (uint8_t)value;
        if (k->lport && taken(s, k, k->laddr, k->lport)) {
            k->ifindex = was;
            err = NET_EADDRINUSE;
        }
    } else
        err = NET_EINVAL;
    net_unlock(s);
    return err;
}

/* port 0: a free one, from a random start. */
static int bind_port(struct net_stack *s, struct net_sock *k, uint32_t addr, uint16_t port)
{
    if (!port) {
        uint32_t lo = k->type == NET_SOCK_UDP ? NET_EPHEMERAL_LO : 1, span = 65536 - lo, r;
        s->env.random(s->env.ctx, &r, sizeof(r));
        r %= span;
        /* At most NET_SOCK_MAX ports are taken, so this ends soon. */
        for (uint32_t i = 0; i < span; i++) {
            port = (uint16_t)(lo + (r + i) % span);
            if (!taken(s, k, addr, port))
                break;
        }
    }
    if (taken(s, k, addr, port))
        return NET_EADDRINUSE;
    k->lport = port;
    k->laddr = addr;
    k->bound_addr = !!addr;
    return NET_OK;
}

int net_sock_bind(struct net_stack *s, struct net_sock *k, const struct net_addr *a, uint16_t port)
{
    if (a && a->family != NET_AF_INET4)
        return NET_EINVAL;
    uint32_t addr = a ? a->u.v4 : 0;
    net_lock(s);
    int err;
    if (k->lport)
        err = NET_EINVAL;
    else if (addr && !ip_is_loop(addr) && !net_is_local(s, addr))
        err = NET_EADDRNOTAVAIL;
    else
        err = bind_port(s, k, addr, port);
    net_unlock(s);
    return err;
}

int net_sock_connect(struct net_stack *s, struct net_sock *k, const struct net_addr *a, uint16_t port)
{
    if (!a || a->family != NET_AF_INET4 || !a->u.v4 || (k->type == NET_SOCK_UDP && !port))
        return NET_EINVAL;
    net_lock(s);
    struct ip4_path p;
    int err = ip4_path(s, a->u.v4, k->ifindex, k->bound_addr ? k->laddr : 0, &p);
    if (!err && p.bcast && !k->broadcast)
        err = NET_EACCES;
    if (!err && !k->lport)
        err = bind_port(s, k, 0, 0);
    if (!err && taken(s, k, p.src, k->lport))
        err = NET_EADDRINUSE;
    if (!err) {
        k->laddr = p.src;
        k->raddr = a->u.v4;
        k->rport = k->type == NET_SOCK_UDP ? port : 0;
        k->connected = 1;
        k->has_err = 0;
    }
    net_unlock(s);
    return err;
}

/* The datagram's bytes are in *given (taken, and *given cleared, once the
 * datagram goes to IP), or at buf. later: net_sock_take's. */
static int send_locked(struct net_stack *s, struct net_sock *k, const void *buf, size_t len, struct pbuf **given,
                       const struct net_addr *to, uint16_t port, int later, uint64_t now)
{
    if (k->connected && k->has_err) {
        if (later)
            return NET_EAGAIN;
        k->has_err = 0;
        return k->error.err;
    }
    uint32_t dst;
    if (to) {
        if (to->family != NET_AF_INET4 || !to->u.v4 || (k->type == NET_SOCK_UDP && !port))
            return NET_EINVAL;
        dst = to->u.v4;
    } else if (k->connected) {
        dst = k->raddr;
        if (k->type == NET_SOCK_UDP)
            port = k->rport;
    } else {
        return NET_EDESTADDRREQ;
    }
    if (len > NET_UDP_MAX)
        return NET_EMSGSIZE;    /* the same for both: 65535 - 20 - 8 */
    if (dst == IP_BCAST && !k->broadcast)
        return NET_EACCES;
    struct ip4_path p;
    int err = ip4_path(s, dst, k->ifindex, k->laddr, &p);
    if (err)
        return err;
    if (p.bcast && !k->broadcast)
        return NET_EACCES;
    if (!k->lport && (err = bind_port(s, k, 0, 0)))
        return err;
    struct pbuf *b = given ? *given : net_txbuf(s, (uint32_t)len + UDP_HLEN, 1);
    if (!b)
        return NET_ENOMEM;
    uint8_t *h = given ? pb_push(b, UDP_HLEN) : b->data;
    if (!h)
        return NET_EINVAL;
    if (given)
        *given = NULL;
    else if (len)
        memcpy(h + UDP_HLEN, buf, len);
    uint8_t proto;
    if (k->type == NET_SOCK_UDP) {
        proto = IP_UDP;
        put16(h, k->lport);
        put16(h + 2, port);
        put16(h + 4, (uint16_t)b->len);
        uint16_t c = ck_finish(ck_add(ck_pseudo4(p.src, dst, IP_UDP, (uint16_t)b->len), h, b->len));
        put16(h + 6, c ? c : 0xffff);
    } else {
        proto = IP_ICMP;
        h[0] = 8;
        h[1] = 0;
        put16(h + 2, 0);
        put16(h + 4, k->lport);
        put16(h + 6, port);
        put16(h + 2, ck_of(h, b->len));
    }
    return ip4_send(s, b, &p, dst, proto, k->ttl, now);
}

int net_sock_send(struct net_stack *s, struct net_sock *k, const void *buf, size_t len,
                  const struct net_addr *to, uint16_t port, uint64_t now)
{
    net_lock(s);
    int err = send_locked(s, k, buf, len, NULL, to, port, 0, now);
    net_finish(s, now);
    net_unlock(s);
    return err;
}

struct pbuf *net_sock_buf(struct net_stack *s, uint32_t len)
{
    /* The UDP or ICMP header goes in front, before the others. */
    if (len > NET_UDP_MAX)
        return NULL;
    return pb_alloc_keep(&s->pool, NET_HEADROOM + UDP_HLEN, len, ETH_MIN, s->pool.limit / NET_POOL_KEEP);
}

int net_sock_send_buf(struct net_stack *s, struct net_sock *k, struct pbuf *b, const struct net_addr *to,
                      uint16_t port, int later, uint64_t now)
{
    net_lock(s);
    int err = send_locked(s, k, NULL, b->len, &b, to, port, later, now);
    net_finish(s, now);
    net_unlock(s);
    pb_free(b);                 /* still ours: it was refused */
    return err;
}

int net_sock_take(struct net_stack *s, struct net_sock *k, struct pbuf **out, struct net_msg *m, int later)
{
    net_lock(s);
    int err = NET_EAGAIN;
    struct pbuf *b = k->rq_head;
    if (k->connected && k->has_err) {
        if (!later) {
            k->has_err = 0;
            err = k->error.err;
        }
        b = NULL;
    } else if (b) {
        k->rq_head = b->next;
        if (!k->rq_head)
            k->rq_tail = NULL;
        b->next = NULL;
        k->rq_n--;
        uint32_t n = (uint32_t)pb_charge(b);
        s->rq_shared -= shared(s, k->rq_bytes) - shared(s, k->rq_bytes - n);
        k->rq_bytes -= n;
        s->rq_bytes -= n;
        err = NET_OK;
    }
    net_unlock(s);
    if (b && m) {
        memset(m, 0, sizeof(*m));
        m->from = net_addr4(b->from);
        m->port = b->from_port;
        m->ifindex = b->ifindex;
        m->ttl = b->ttl;
        m->len = b->len;
    }
    *out = b;
    return err;
}

long net_sock_recv(struct net_stack *s, struct net_sock *k, void *buf, size_t cap, struct net_msg *m)
{
    struct pbuf *b;
    int err = net_sock_take(s, k, &b, m, 0);
    if (err)
        return err;
    uint32_t n = b->len < cap ? b->len : (uint32_t)cap;
    if (n)
        memcpy(buf, b->data, n);
    pb_free(b);
    return n;
}

int net_sock_ready(struct net_stack *s, struct net_sock *k)
{
    net_lock(s);
    int r = k->rq_head || (k->connected && k->has_err);
    net_unlock(s);
    return r;
}

int net_sock_error(struct net_stack *s, struct net_sock *k, struct net_sock_err *e)
{
    net_lock(s);
    int r = k->has_err;
    if (r)
        *e = k->error;
    k->has_err = 0;
    net_unlock(s);
    return r;
}

int net_sock_name(struct net_stack *s, struct net_sock *k, struct net_addr *a, uint16_t *port)
{
    net_lock(s);
    *a = net_addr4(k->laddr);
    *port = k->lport;
    net_unlock(s);
    return NET_OK;
}

void net_sock_info(struct net_stack *s, struct net_sock *k, struct net_sock_info *out)
{
    memset(out, 0, sizeof(*out));
    net_lock(s);
    out->laddr = net_addr4(k->laddr);
    out->raddr = net_addr4(k->raddr);
    out->lport = k->lport;
    out->rport = k->rport;
    out->connected = k->connected;
    out->broadcast = k->broadcast;
    out->ttl = k->ttl;
    out->ifindex = k->ifindex;
    out->error = k->connected && k->has_err;
    net_unlock(s);
}
