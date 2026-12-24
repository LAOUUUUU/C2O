/* ICMP for IPv4 (RFC 792, RFC 1122 3.2.2): echo, and errors in both
 * directions. Errors are never sent about ICMP errors, broadcasts,
 * multicasts, link broadcasts, later fragments or sources that are not one
 * host; errors and echo replies are rate limited. Redirects and source
 * quench (RFC 6633) are ignored. Our own code. */
#include "internal.h"
#ifdef C2O_NET_TCP
#include "tcp_int.h"
#endif

/* Two limits: one per destination slot and one over all, and each error takes
 * 1 to 3 tokens of both at random. The slot is a keyed hash of the address:
 * nothing is ever evicted, so sending errors to others does not show in what
 * an address is told. Two addresses in one slot share its limit. */
static int error_allowed(struct net_stack *s, uint32_t dst, uint64_t now)
{
    uint8_t who[4], r;
    put32(who, dst);
    struct bucket *slot = &s->err_dest[net_siphash(s->id_key, who, sizeof(who)) % NET_ERR_DESTS];
    s->env.random(s->env.ctx, &r, 1);
    return net_bucket_take(slot, now, NET_ERR_DEST_RATE, NET_ERR_DEST_BURST, 1u + r % 3u)
           && net_bucket_take(&s->err_bucket, now, NET_ERR_RATE, NET_ERR_BURST, 1u + r / 3u % 3u);
}

void icmp_send_error(struct net_stack *s, const struct pbuf *b, const struct ip4_info *in,
                     uint8_t type, uint8_t code, uint64_t now)
{
    if (in->l2bcast || in->bcast || in->unconfigured || !ip_is_host(in->src)
        || (get16(b->data + 6) & IP_OFFMASK))
        return;
    /* About ICMP, only if it is an echo (RFC 1122 3.2.2 forbids errors about errors). */
    if (in->proto == IP_ICMP && !(b->len > in->hlen && (b->data[in->hlen] == 8 || b->data[in->hlen] == 0)))
        return;
    struct ip4_path p;
    if (ip4_path(s, in->src, 0, in->dst, &p))
        return;
    p.stranger = 1;
    if (!error_allowed(s, in->src, now)) {
        s->st.icmp_rate_limited++;
        return;
    }
    uint32_t quote = b->len < ICMP_QUOTE ? b->len : ICMP_QUOTE;
    struct pbuf *m = net_txbuf(s, ICMP_HLEN + quote, 0);
    if (!m)
        return;
    m->data[0] = type;
    m->data[1] = code;
    memcpy(m->data + ICMP_HLEN, b->data, quote);
    put16(m->data + 2, ck_of(m->data, m->len));
    if (!ip4_send(s, m, &p, in->src, IP_ICMP, 64, now))
        s->st.icmp_errors_sent++;
}

static void echo_request(struct net_stack *s, const uint8_t *m, uint32_t len,
                         const struct ip4_info *in, uint64_t now)
{
    struct ip4_path p;
    if (in->bcast || in->l2bcast || !ip_is_host(in->src) || ip4_path(s, in->src, 0, in->dst, &p)) {
        s->st.icmp_ignored++;
        return;
    }
    if (!net_bucket_take(&s->echo_bucket, now, NET_ECHO_RATE, NET_ECHO_BURST, 1)) {
        s->st.icmp_rate_limited++;
        return;
    }
    p.stranger = 1;
    struct pbuf *r = net_txbuf(s, len, 0);
    if (!r)
        return;
    memcpy(r->data, m, len);
    r->data[0] = 0;
    put16(r->data + 2, 0);
    put16(r->data + 2, ck_of(r->data, len));
    if (!ip4_send(s, r, &p, in->src, IP_ICMP, 64, now))
        s->st.icmp_echo_replied++;
}

static void echo_reply(struct net_stack *s, const uint8_t *m, uint32_t len, const struct ip4_info *in)
{
    uint16_t ident = get16(m + 4);
    if (!ident)
        return;                 /* never ours: 0 is a socket without one yet */
    for (struct net_sock *k = s->socks; k; k = k->next) {
        if (k->type != NET_SOCK_ECHO || k->lport != ident || (k->connected && k->raddr != in->src)
            || (k->ifindex && k->ifindex != in->ifindex) || (k->laddr && k->laddr != in->dst))
            continue;
        struct pbuf *d = pb_alloc(&s->pool, 0, len - ICMP_HLEN, 0);
        if (!d) {
            s->st.no_memory++;
            return;
        }
        memcpy(d->data, m + ICMP_HLEN, len - ICMP_HLEN);
        d->from = in->src;
        d->from_port = get16(m + 6);
        d->ifindex = in->ifindex;
        d->ttl = in->ttl;
        sock_deliver(s, k, d);
        return;
    }
}

void icmp_input(struct net_stack *s, const struct pbuf *b, const struct ip4_info *in, uint64_t now)
{
    const uint8_t *m = b->data + in->hlen;
    uint32_t len = b->len - in->hlen;
    s->st.icmp_rx++;
    if (len < ICMP_HLEN || ck_of(m, len)) {
        s->st.icmp_bad++;
        return;
    }
    uint8_t type = m[0], code = m[1];
    if (type == 8 && code == 0) {
        echo_request(s, m, len, in, now);
    } else if (type == 0 && code == 0) {
        echo_reply(s, m, len, in);
    } else if ((type == 3 || type == 11 || type == 12) && !in->bcast && !in->l2bcast) {
        struct net_sock_err e = { .icmp_type = type, .icmp_code = code };
        if (type == 12 || (type == 3 && code == 2))
            e.err = NET_EPROTO;
        else if (type == 3 && code == 0)
            e.err = NET_ENETUNREACH;
        else if (type == 3 && code == 3)
            e.err = NET_ECONNREFUSED;
        else if (type == 3 && code == 4) {
            e.err = NET_EMSGSIZE;
            e.mtu = get16(m + 6);       /* RFC 1191 4 */
        } else
            e.err = NET_EHOSTUNREACH;
        s->st.icmp_errors_rx++;
#ifdef C2O_NET_TCP
        tcp_icmp(s, m + ICMP_HLEN, len - ICMP_HLEN, &e, in->dst, in->ifindex, now);
#endif
        sock_fail(s, m + ICMP_HLEN, len - ICMP_HLEN, &e, in->dst, in->ifindex);
    } else {
        s->st.icmp_ignored++;
    }
}
