/* IPv4 (RFC 791, RFC 1122 3.2): input checks, output, source selection and
 * fragmentation. A host, never a router: nothing is forwarded. Our own code. */
#include "internal.h"
#ifdef C2O_NET_TCP
#include "tcp_int.h"
#endif

/* Identification (RFC 7739 5.3): an offset of its own for each source,
 * destination and protocol from a keyed function, plus a counter shared by
 * those that fall in the same bucket. Who reads its own can tell how many
 * were sent in that bucket, but not what another destination gets next. */
static uint16_t next_id(struct net_stack *s, uint32_t src, uint32_t dst, uint8_t proto)
{
    uint8_t who[9];
    put32(who, src);
    put32(who + 4, dst);
    who[8] = proto;
    uint64_t h = net_siphash(s->id_key, who, sizeof(who));
    return (uint16_t)(h + s->id_next[h >> 58]++);       /* offset: low bits; bucket: high */
}

/* The interface and next hop for dst, and the address to send from. */
int ip4_path(struct net_stack *s, uint32_t dst, int bound_if, uint32_t bound_src, struct ip4_path *p)
{
    memset(p, 0, sizeof(*p));
    if (!ip_is_host(dst) && dst != IP_BCAST)
        return NET_EINVAL;      /* 0.x, multicast and reserved: not sent */
    int src_if = 0;
    if (bound_src) {
        for (int i = 1; i <= NET_MAX_IF && !src_if; i++) {
            const struct netif *n = net_ifc(s, i);
            if (n && n->up && net_if_has(n, bound_src))
                src_if = i;
        }
        if (ip_is_loop(bound_src))
            src_if = NET_LOOPBACK;
        if (!src_if)
            return NET_EADDRNOTAVAIL;
    }
    if (ip_is_loop(dst) || net_is_local(s, dst)) {
        if (ip_is_loop(dst) && bound_src && !ip_is_loop(bound_src))
            return NET_EADDRNOTAVAIL;
        p->ifindex = NET_LOOPBACK;
        p->src = bound_src ? bound_src : ip_is_loop(dst) ? 0x7f000001 : dst;
        p->nexthop = dst;
        return NET_OK;
    }
    if (bound_src && ip_is_loop(bound_src))
        return NET_ENETUNREACH;         /* 127/8 never leaves */
    /* A bound source keeps to its own interface. */
    if (bound_if && src_if && bound_if != src_if)
        return NET_ENETUNREACH;
    int only = bound_if ? bound_if : src_if;
    if (only == NET_LOOPBACK)
        return NET_ENETUNREACH;
    struct net_route r;
    if (dst == IP_BCAST) {
        if (only)
            p->ifindex = only;
        else if (!route_find(s, dst, 0, &r))
            p->ifindex = r.ifindex;
        else
            return NET_ENETUNREACH;
        p->nexthop = dst;
        p->bcast = 1;
    } else {
        if (route_find(s, dst, only, &r))
            return NET_ENETUNREACH;
        p->ifindex = r.ifindex;
        p->nexthop = r.gateway ? r.gateway : dst;
    }
    const struct netif *n = net_ifc(s, p->ifindex);
    if (!n || !n->up)
        return NET_ENETUNREACH;
    p->bcast |= net_is_dbcast(n, dst);
    p->src = bound_src;
    if (!p->src) {
        /* The address whose subnet holds the next hop, the longest such
         * prefix; else the interface's first. */
        int best = -1;
        for (int i = 0; i < NET_MAX_ADDR; i++) {
            if (!n->addr[i].used)
                continue;
            int match = !((n->addr[i].addr ^ p->nexthop) & ip_mask(n->addr[i].prefix));
            int score = match ? n->addr[i].prefix : 0;
            if (score > best) {
                best = score;
                p->src = n->addr[i].addr;
            }
        }
        if (!p->src && dst != IP_BCAST)
            return NET_EADDRNOTAVAIL;
    }
    return NET_OK;
}

static void header(uint8_t *h, uint32_t total, uint16_t id, uint16_t frag, uint8_t ttl, uint8_t proto,
                   uint32_t src, uint32_t dst)
{
    h[0] = 0x45;
    h[1] = 0;
    put16(h + 2, (uint16_t)total);
    put16(h + 4, id);
    put16(h + 6, frag);
    h[8] = ttl;
    h[9] = proto;
    put16(h + 10, 0);
    put32(h + 12, src);
    put32(h + 16, dst);
    put16(h + 10, ck_of(h, IP_HLEN));
}

/* Cut only when it leaves: a datagram that waits for an address costs the
 * same whatever the MTU, and meets the MTU of the day it goes. All fragments
 * are made before any goes: a datagram leaves whole or not. */
struct pbuf *ip4_cut(struct net_stack *s, int ifindex, struct pbuf *b)
{
    const struct netif *n = net_ifc(s, ifindex);
    if (!n || b->len <= n->mtu)
        return b;
    const uint8_t *h = b->data, *data = h + IP_HLEN;
    uint32_t len = b->len - IP_HLEN, each = (n->mtu - IP_HLEN) & ~7u;
    struct pbuf *first = NULL, **at = &first;
    for (uint32_t off = 0; off < len; off += each) {
        uint32_t part = len - off < each ? len - off : each;
        struct pbuf *f = net_txbuf(s, IP_HLEN + part, 1);
        if (!f) {
            pb_free_chain(first);
            return NULL;
        }
        /* DF, if it was asked for, goes: the interface's MTU shrank under a
         * datagram that was already made. */
        header(f->data, IP_HLEN + part, get16(h + 4), (uint16_t)(off / 8 | (off + part < len ? IP_MF : 0)),
               h[8], h[9], get32(h + 12), get32(h + 16));
        memcpy(f->data + IP_HLEN, data + off, part);
#ifdef C2O_NET_TCP
        f->data[1] = h[1];
        put16(f->data + 10, ck_update16(get16(f->data + 10), 0x4500, (uint16_t)(0x4500 | h[1])));
#endif
        *at = f;
        at = &f->frag;
    }
    return first;
}

/* Takes b. */
static int transmit(struct net_stack *s, const struct ip4_path *p, struct pbuf *b, uint64_t now)
{
    static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    if (!p->bcast)
        return arp_output(s, p->ifindex, p->nexthop, b, p->stranger, now);
    struct pbuf *f = ip4_cut(s, p->ifindex, b);
    if (f != b)
        pb_free(b);
    eth_send_chain(s, p->ifindex, all, ETH_IPV4, f);
    return f ? NET_OK : NET_ENOMEM;
}

int ip4_send(struct net_stack *s, struct pbuf *b, const struct ip4_path *p, uint32_t dst,
             uint8_t proto, uint8_t ttl, uint64_t now)
{
    struct netif *n = net_ifc(s, p->ifindex);
    uint32_t len = b->len;
    if (!n || !n->up || len > 65535 - IP_HLEN) {
        pb_free(b);
        return !n || !n->up ? NET_ENETDOWN : NET_EMSGSIZE;
    }
    uint8_t *h = pb_push(b, IP_HLEN);
    if (!h) {
        pb_free(b);
        return NET_EINVAL;
    }
    header(h, b->len, next_id(s, p->src, dst, proto), 0, ttl, proto, p->src, dst);
#ifdef C2O_NET_TCP
    if (p->ecn || p->df) {
        h[1] = p->ecn;
        put16(h + 6, p->df ? IP_DF : 0);
        put16(h + 10, 0);
        put16(h + 10, ck_of(h, IP_HLEN));
    }
#endif
    if (!n->loopback)
        return transmit(s, p, b, now);
    if (s->loop_n >= NET_LOOP_MAX) {
        s->st.loop_dropped++;
        pb_free(b);
        return NET_OK;
    }
    b->next = NULL;
    if (s->loop_tail)
        s->loop_tail->next = b;
    else
        s->loop_head = b;
    s->loop_tail = b;
    s->loop_n++;
    return NET_OK;
}

/* Walks the options: 0 fine, 1 malformed, 2 a source route. */
static int options(const uint8_t *o, uint32_t n)
{
    for (uint32_t i = 0; i < n; ) {
        uint8_t type = o[i];
        if (type == 0)
            break;
        if (type == 1) {
            i++;
            continue;
        }
        if (i + 1 >= n || o[i + 1] < 2 || o[i + 1] > n - i)
            return 1;
        if (type == 131 || type == 137)     /* loose and strict source routing */
            return 2;
        i += o[i + 1];
    }
    return 0;
}

/* Is the source believable, coming in on n? Counts and says no if not. */
static int source_ok(struct net_stack *s, const struct netif *n, const struct ip4_info *in)
{
    uint32_t a = in->src;
    if (n->loopback)
        return 1;               /* only we put things there */
    if (ip_is_loop(a) || ip_is_loop(in->dst) || in->dst >> 24 == 0 || ip_is_multicast(a) || a >> 28 == 0xf
        || (a >> 24 == 0 && !(a == 0 && in->dst == IP_BCAST)) || net_is_dbcast(n, a)) {
        s->st.ip_martian++;
        return 0;
    }
    if (a && net_is_local(s, a)) {
        s->st.ip_spoofed++;
        return 0;
    }
    /* The way back (only once the interface has an address): the best route
     * to the source, over all interfaces, must be matched by one through this
     * interface with as long a prefix. A default route elsewhere does not
     * make a neighbour of another link believable here. */
    if (a && !in->unconfigured) {
        struct net_route best, here;
        if (route_find(s, a, 0, &best)
            || (!(n->flags & NET_IF_RPF_LOOSE)
                && (route_find(s, a, in->ifindex, &here) || here.prefix < best.prefix))) {
            s->st.ip_spoofed++;
            return 0;
        }
    }
    return 1;
}

void ip4_input(struct net_stack *s, int ifindex, struct pbuf *b, int l2bcast, uint64_t now)
{
    struct netif *n = net_ifc(s, ifindex);
    const uint8_t *h = b->data;
    s->st.ip_rx++;
    uint32_t hlen = b->len >= IP_HLEN ? (uint32_t)(h[0] & 15) * 4 : 0;
    uint32_t total = b->len >= IP_HLEN ? get16(h + 2) : 0;
    if (!n || b->len < IP_HLEN || h[0] >> 4 != 4 || hlen < IP_HLEN || total < hlen || total > b->len) {
        s->st.ip_bad_header++;
        goto drop;
    }
    if (ck_of(h, hlen)) {
        s->st.ip_bad_checksum++;
        goto drop;
    }
    pb_trim(b, total);          /* Ethernet pads short frames */
    switch (options(h + IP_HLEN, hlen - IP_HLEN)) {
    case 1: s->st.ip_bad_option++; goto drop;
    case 2: s->st.ip_source_route++; goto drop;
    }
    struct ip4_info in = { .src = get32(h + 12), .dst = get32(h + 16), .hlen = hlen, .proto = h[9],
                           .ttl = h[8], .ifindex = (uint8_t)ifindex, .l2bcast = (uint8_t)l2bcast };
#ifdef C2O_NET_TCP
    in.ecn = h[1] & 3;
#endif
    in.unconfigured = 1;
    for (int i = 0; i < NET_MAX_ADDR; i++)
        if (n->addr[i].used)
            in.unconfigured = 0;
    if (!source_ok(s, n, &in))
        goto drop;
    in.bcast = in.dst == IP_BCAST || ip_is_multicast(in.dst) || net_is_dbcast(n, in.dst);
    int ours;
    if (n->loopback)
        ours = ip_is_loop(in.dst) || net_is_local(s, in.dst);
    else if (in.dst == IP_BCAST || in.dst == IP_ALL_HOSTS || net_is_dbcast(n, in.dst))
        ours = 1;
    else if (in.unconfigured)
        ours = in.proto == IP_UDP && ip_is_host(in.dst);
    else
        ours = net_if_has(n, in.dst) && !l2bcast;     /* RFC 1122 3.3.6 */
    if (!ours) {
        s->st.ip_not_ours++;
        goto drop;
    }
    if (get16(h + 6) & (IP_MF | IP_OFFMASK)) {
        b = reass_input(s, b, &in, now);
        if (!b)
            return;
        in.hlen = (uint32_t)(b->data[0] & 15) * 4;
#ifdef C2O_NET_TCP
        in.ecn = b->data[1] & 3;
#endif
    }
    switch (in.proto) {
    case IP_UDP:
        udp_input(s, b, &in, now);
        return;
#ifdef C2O_NET_TCP
    case IP_TCP:
        tcp_input(s, b, &in, now);
        return;
#endif
    case IP_ICMP:
        icmp_input(s, b, &in, now);
        break;
    default:
        s->st.ip_unknown_proto++;
        icmp_send_error(s, b, &in, 3, 2, now);
    }
drop:
    pb_free(b);
}
