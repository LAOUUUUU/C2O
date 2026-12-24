/* TCP output (N2a, decision 036): segments and their options, what to send
 * when (RFC 9293 3.8.6.2.1: Nagle, silly windows, the congestion window),
 * window offers, probes. Data is copied out of the send buffer into a frame
 * each time it is sent. Our own code. */
#include "tcp_int.h"

struct out {
    uint32_t src, dst, seq, ack;
    uint16_t sport, dport, wnd;
    uint8_t flags, ttl, ifindex, ecn, df, stranger;
    uint32_t optlen;
    uint8_t opt[40];
};

/* NET_OK, or an error; NET_ENOMEM: nothing left. */
static int emit(struct net_stack *s, const struct out *o, const struct tbuf *data, uint32_t at, uint32_t len,
                uint64_t now)
{
    struct ip4_path p;
    int e = ip4_path(s, o->dst, o->ifindex, o->src, &p);
    if (e)
        return e;
    uint32_t hl = TCP_HLEN + o->optlen;
    struct pbuf *b = net_txbuf(s, hl + len, len != 0);
    if (!b) {
        s->tcp.st.tx_no_memory++;
        return NET_ENOMEM;
    }
    uint8_t *h = b->data;
    put16(h, o->sport);
    put16(h + 2, o->dport);
    put32(h + 4, o->seq);
    put32(h + 8, o->flags & TH_ACK ? o->ack : 0);
    h[12] = (uint8_t)(hl / 4 << 4);
    h[13] = o->flags;
    put16(h + 14, o->wnd);
    put16(h + 16, 0);
    put16(h + 18, 0);
    memcpy(h + TCP_HLEN, o->opt, o->optlen);
    if (len)
        tb_copy(data, at, h + hl, len);
    put16(h + 16, ck_finish(ck_add(ck_pseudo4(o->src, o->dst, IP_TCP, (uint16_t)b->len), h, b->len)));
    p.ecn = o->ecn;
    p.df = o->df;
    p.stranger = o->stranger;
    s->tcp.st.tx++;
    return ip4_send(s, b, &p, o->dst, IP_TCP, o->ttl, now);
}

/* ---- options ---- */

static void opt_ts(struct out *o, uint32_t val, uint32_t ecr)
{
    uint8_t *p = o->opt + o->optlen;
    p[0] = p[1] = 1;
    p[2] = 8;
    p[3] = 10;
    put32(p + 4, val);
    put32(p + 8, ecr);
    o->optlen += 12;
}

/* have: C_* to put in. */
static void opt_syn(struct out *o, uint16_t mss, uint8_t have, uint8_t shift, uint32_t val, uint32_t ecr)
{
    uint8_t *p = o->opt;
    p[0] = 2;
    p[1] = 4;
    put16(p + 2, mss);
    o->optlen = 4;
    if (have & C_SACK) {
        p = o->opt + o->optlen;
        p[0] = p[1] = 1;
        p[2] = 4;
        p[3] = 2;
        o->optlen += 4;
    }
    if (have & C_WS) {
        p = o->opt + o->optlen;
        p[0] = 1;
        p[1] = 3;
        p[2] = 3;
        p[3] = shift;
        o->optlen += 4;
    }
    if (have & C_TS)
        opt_ts(o, val, ecr);
}

static uint32_t put_block(struct out *o, uint8_t *list, uint32_t n, uint32_t a, uint32_t b)
{
    put32(list + 8 * n, a);
    put32(list + 8 * n + 4, b);
    o->optlen += 8;
    return n + 1;
}

/* RFC 2018 4 and RFC 2883 4: a duplicate first, then the piece that changed
 * last, then those before it, then others as far as there is room. */
static void opt_sack(struct out *o, struct net_tcp *c)
{
    const struct tooo *q = c->ooo;
    if (!(c->opts & C_SACK) || (!(c->flags & F_DSACK) && !q))
        return;
    uint8_t *p = o->opt + o->optlen;
    uint32_t max = (40 - o->optlen - 4) / 8, n = 0;
    p[0] = p[1] = 1;
    p[2] = 5;
    o->optlen += 4;
    if (c->flags & F_DSACK)
        n = put_block(o, p + 4, n, c->dsack_a, c->dsack_b);
    uint64_t told = 0;
    for (uint32_t k = 0; q && k < 3 + q->n && n < max; k++) {
        uint32_t i = k - 3;
        if (k < 3)
            for (i = 0; i < q->n && (before(q->recent[k], q->r[i].a) || !before(q->recent[k], q->r[i].b)); i++)
                ;
        if (i >= q->n || told >> i & 1)
            continue;
        told |= 1ull << i;
        n = put_block(o, p + 4, n, q->r[i].a, q->r[i].b);
    }
    p[3] = (uint8_t)(2 + 8 * n);
}

/* ---- a connection's own segments ---- */

static struct out head(const struct net_tcp *c, uint32_t seq, uint8_t flags)
{
    return (struct out){ .src = c->ep.laddr, .dst = c->ep.raddr, .sport = c->ep.lport, .dport = c->ep.rport,
                         .seq = seq, .ack = c->rcv_nxt, .flags = flags, .ttl = c->ep.ttl, .ifindex = c->ep.ifindex };
}

uint8_t tcp_shift(uint32_t rcvbuf)
{
    uint8_t n = 0;
    while (n < 14 && rcvbuf >> n > 65535)
        n++;
    return n;
}

/* The right edge moves in steps worth sending into (RFC 9293 3.8.6.2.2). A
 * step is never more than half a chunk: a connection may have nothing but its
 * own one, and segments can be longer than that. */
uint32_t tcp_window(struct net_stack *s, struct net_tcp *c)
{
    uint32_t edge = c->rcv_nxt + tcp_rx_space(s, c);
    if (!after(edge, c->rcv_adv) || edge - c->rcv_adv < min32(min32(c->rcvbuf, TCP_CHUNK) / 2, c->mss))
        return c->rcv_adv;
    return edge;
}

static uint16_t offer(struct net_stack *s, struct net_tcp *c, int syn)
{
    uint8_t shift = syn ? 0 : c->rcv_shift;
    uint32_t w = tcp_window(s, c) - c->rcv_nxt, f = w >> shift;
    /* Rounded up if there is room, so that the edge does not move back
     * (RFC 7323 2.4). */
    if (f << shift < w && (f + 1) << shift <= tcp_rx_space(s, c))
        f++;
    f = min32(f, 65535);
    if (after(c->rcv_nxt + (f << shift), c->rcv_adv))
        c->rcv_adv = c->rcv_nxt + (f << shift);
    return (uint16_t)f;
}

/* Sends with an acknowledgement in it. SACK blocks go in segments without
 * data only: with something to report, one of those follows. */
static int emit_c(struct net_stack *s, struct net_tcp *c, struct out *o, uint32_t at, uint32_t len, uint64_t now)
{
    if (c->opts & C_TS)
        opt_ts(o, (uint32_t)now + c->ts_off, c->ts_recent);
    if (!len && !(o->flags & (TH_RST | TH_FIN)))
        opt_sack(o, c);
    if (c->flags & F_ECE)
        o->flags |= TH_ECE;
    o->wnd = offer(s, c, 0);
    int e = emit(s, o, &c->tx, at, len, now);
    if (e == NET_ENOMEM)
        return e;
    c->ack_sent = c->rcv_nxt;
    if (len && (c->ooo || (c->flags & F_DSACK)))
        return e;
    c->flags &= ~(uint32_t)(F_ACK_NOW | F_ACK_SOON);
    c->ack_segs = 0;
    c->t_ack = NET_NEVER;
    if (!len)
        c->flags &= ~(uint32_t)F_DSACK;
    return e;
}

/* The next number of ours that the peer finds acceptable, also when a probe
 * went past its window or the window shrank (RFC 9293 A.2). */
static uint32_t my_seq(const struct net_tcp *c)
{
    uint32_t edge = c->una + c->wnd;
    return after(c->nxt, edge) ? edge : c->nxt;
}

void tcp_send_ack(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    struct out o = head(c, my_seq(c), TH_ACK);
    if (emit_c(s, c, &o, 0, 0, now) == NET_ENOMEM) {    /* soon again */
        c->flags = (c->flags & ~(uint32_t)F_ACK_NOW) | F_ACK_SOON;
        c->t_ack = now + 10;
        tcp_due(s, c->t_ack);
    }
}

void tcp_send_keepalive(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    struct out o = head(c, c->nxt - 1, TH_ACK);
    s->tcp.st.keepalives++;
    emit_c(s, c, &o, 0, 0, now);
}

void tcp_send_rst(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    struct out o = head(c, my_seq(c), TH_RST | TH_ACK);
    if (c->opts & C_TS)
        opt_ts(&o, (uint32_t)now + c->ts_off, c->ts_recent);
    s->tcp.st.tx_rst++;
    emit(s, &o, NULL, 0, 0, now);
}

uint16_t tcp_offer_mss(struct net_stack *s, const struct tcp_ep *e)
{
    struct ip4_path p;
    const struct netif *n = ip4_path(s, e->raddr, e->ifindex, e->laddr, &p) ? NULL : net_ifc(s, p.ifindex);
    uint32_t m = n ? n->mtu - 40 : 536;         /* RFC 9293 3.7.1: without options */
    return (uint16_t)min32(m, NET_TCP_MSS_MAX);
}

void tcp_send_syn(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    int first = c->state == NET_TCP_SYN_SENT;
    struct out o = head(c, c->iss, first ? TH_SYN : TH_SYN | TH_ACK);
    opt_syn(&o, tcp_offer_mss(s, &c->ep), first ? C_TS | C_SACK | C_WS : c->opts, c->rcv_shift,
            (uint32_t)now + c->ts_off, first ? 0 : c->ts_recent);
    if (first && (c->flags & F_WANT_ECN) && !(c->flags & F_SYN_RETX))
        o.flags |= TH_ECE | TH_CWR;     /* a second SYN goes without, for the sake of broken boxes (RFC 3168 6.1.1.1) */
    else if (!first && (c->opts & C_ECN))
        o.flags |= TH_ECE;
    o.wnd = offer(s, c, 1);
    int e = emit(s, &o, NULL, 0, 0, now);
    if (e && e != NET_ENOMEM)
        c->soft_error = (int8_t)e;
}

/* The segment size for the path of this moment. */
int tcp_set_mss(struct net_stack *s, struct net_tcp *c)
{
    struct ip4_path p;
    int e = ip4_path(s, c->ep.raddr, c->ep.ifindex, c->ep.laddr, &p);
    if (e) {
        c->soft_error = (int8_t)e;
        return 0;
    }
    uint32_t m = min32(net_ifc(s, p.ifindex)->mtu, c->pmtu) - 40;
    m = min32(min32(m, c->peer_mss), NET_TCP_MSS_MAX);
    c->mss = (uint16_t)(m - (c->opts & C_TS ? 12 : 0));         /* at least 68 - 40 - 12 */
    return p.ifindex;
}

static uint8_t may_df(const struct net_tcp *c, uint32_t len)
{
    return !(c->flags & F_NODF) && len + 40 + (c->opts & C_TS ? 12u : 0) <= c->pmtu;
}

/* A new segment of len bytes at SND.NXT. */
static int send_at_nxt(struct net_stack *s, struct net_tcp *c, uint32_t len, int fin, uint8_t segflags, uint64_t now)
{
    if (!tcp_seg_room(s, c))
        return NET_ENOMEM;
    uint32_t at = c->nxt - c->una;
    struct out o = head(c, c->nxt, TH_ACK);
    if (fin)
        o.flags |= TH_FIN;
    if (len && at + len == c->tx_len)
        o.flags |= TH_PSH;      /* MUST-61 */
    if ((c->opts & C_ECN) && len && !(segflags & SEG_PROBE)) {
        o.ecn = 2;              /* ECT(0) */
        if (c->flags & F_CWR)
            o.flags |= TH_CWR;
    }
    o.df = may_df(c, len);
    int e = emit_c(s, c, &o, at, len, now);
    if (e) {
        if (e != NET_ENOMEM)
            c->soft_error = (int8_t)e;
        return e;
    }
    if (o.flags & TH_CWR)
        c->flags &= ~(uint32_t)F_CWR;
    if (!c->seg_n)
        c->stall = (uint32_t)now;
    uint32_t us = tcp_usec(s, now), tsval = (uint32_t)now + c->ts_off;
    c->nxt += len;
    if (len)
        tcp_seg_add(c, c->nxt, segflags, us, tsval);
    if (fin) {
        c->flags |= F_FIN_SENT;
        tcp_seg_add(c, ++c->nxt, (uint8_t)(segflags | SEG_FIN), us, tsval);
    }
    if (c->ca == CA_RECOVERY)
        c->x.cc.prr_out += len;
    c->last_tx = (uint32_t)now;
    c->maxsent = (uint16_t)max32(c->maxsent, min32(len + 40 + (c->opts & C_TS ? 12u : 0), 65535));
    if (c->rto_at == NET_NEVER)
        c->rto_at = now + tcp_rto_ms(c);        /* RFC 6298 5.1 */
    return NET_OK;
}

/* 1: sent one; 0: nothing may go now; or an error. force: neither the
 * congestion window nor Nagle hold it back, the peer's window still does. */
static int send_next(struct net_stack *s, struct net_tcp *c, int force, uint64_t now)
{
    uint32_t avail = c->tx_len - min32(c->nxt - c->una, c->tx_len), edge = c->una + c->wnd;
    uint32_t usable = after(edge, c->nxt) ? edge - c->nxt : 0;
    int fin = (c->flags & F_FIN) != 0;
    if ((c->flags & F_FIN_SENT) || (!avail && !fin) || !usable)
        return 0;
    if ((c->flags & F_HOLD) && !force) {
        if (!c->seg_n)
            return 0;
        c->flags &= ~(uint32_t)F_HOLD;
    }
    uint32_t len = min32(min32(avail, c->mss), usable);
    if (len < c->mss && !force) {
        if (len == avail) {
            if (!fin && ((c->flags & F_MORE) || (c->seg_n && !(c->flags & F_NODELAY))))
                return 0;       /* Nagle, or the program has more */
        } else if (len < min32(c->max_wnd, TCP_CHUNK) / 2 || (c->seg_n && !(c->flags & F_NODELAY))) {
            return 0;           /* a silly window; 2 KiB are not silly, whatever it was once */
        }
    }
    fin = fin && len == avail && usable > len;
    uint32_t out = tcp_inflight(c);
    if (!force && out && out + len > c->x.cc.cwnd) {
        c->flags |= F_CWND_FULL;
        return 0;
    }
    int e = send_at_nxt(s, c, len, fin, 0, now);
    return e ? e : 1;
}

int tcp_send_new(struct net_stack *s, struct net_tcp *c, uint64_t now) { return send_next(s, c, 1, now) > 0; }

/* Record i was sent again. */
static void sent_again(struct net_stack *s, struct net_tcp *c, uint32_t i, uint64_t now)
{
    struct tseg *r = tcp_seg(c, i);
    if (r->flags & SEG_LOST)
        c->lost -= r->end - tcp_seg_start(c, i);
    r->flags = (uint8_t)((r->flags & ~SEG_LOST) | SEG_RETX);
    r->ts = tcp_usec(s, now);
    r->tsval = (uint16_t)((uint32_t)now + c->ts_off);
}

/* Record i again, as it was; the last text takes the FIN along. */
int tcp_resend(struct net_stack *s, struct net_tcp *c, uint32_t i, uint64_t now)
{
    uint32_t start = tcp_seg_start(c, i);
    int bare = (tcp_seg(c, i)->flags & SEG_FIN) != 0;
    uint32_t len = bare ? 0 : tcp_seg(c, i)->end - start;
    int fin = bare || (i + 1u < c->seg_n && (tcp_seg(c, i + 1)->flags & SEG_FIN));
    struct out o = head(c, start, TH_ACK);
    if (fin)
        o.flags |= TH_FIN;
    if (len && start - c->una + len == c->tx_len)
        o.flags |= TH_PSH;
    o.df = may_df(c, len);
    int e = emit_c(s, c, &o, start - c->una, len, now);
    if (e) {
        if (e != NET_ENOMEM)
            c->soft_error = (int8_t)e;
        return e;               /* still lost: the timer comes back to it */
    }
    sent_again(s, c, i, now);
    if (fin && !bare)
        sent_again(s, c, i + 1, now);
    if (c->ca == CA_RECOVERY)
        c->x.cc.prr_out += len;
    c->last_tx = (uint32_t)now;
    s->tcp.st.retransmits++;
    if (c->rto_at == NET_NEVER)
        c->rto_at = now + tcp_rto_ms(c);
    return NET_OK;
}

void tcp_output(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (c->state >= NET_TCP_ESTABLISHED && c->state != NET_TCP_TIME_WAIT && c->state != NET_TCP_FIN_WAIT_2
        && (c->tx_len || c->seg_n || ((c->flags & F_FIN) && !(c->flags & F_FIN_SENT)))) {
        if (c->pmtu != 65535 && (uint32_t)(now / 1000) - c->pmtu_at > 600) {
            /* RFC 1191 6.3: perhaps the path grew, or there never was a black
             * hole but an outage. If there is one it costs two timeouts. */
            c->pmtu = 65535;
            c->flags &= ~(uint32_t)F_NODF;
        }
        int way = tcp_set_mss(s, c);
        if (!c->seg_n && (uint32_t)now - c->last_tx > c->rto)   /* RFC 5681 4.1 */
            c->x.cc.cwnd = min32(c->x.cc.cwnd, max32(min32(NET_TCP_IW * c->mss, 14600), 2u * c->mss));
        c->x.cc.cwnd = max32(c->x.cc.cwnd, c->mss);     /* the segments may have grown */
        uint32_t sent = 0, i = 0;
        while (way) {
            /* The loopback's queue is short, and we know it: no need to find
             * out by losing. */
            if (sent >= NET_TCP_BURST || (way == NET_LOOPBACK && s->loop_n >= NET_LOOP_MAX / 2)) {
                c->tkind = T_AGAIN;
                c->t_at = now + 1;
                tcp_due(s, c->t_at);
                break;
            }
            while (c->lost && i < c->seg_n && !(tcp_seg(c, i)->flags & SEG_LOST))
                i++;
            if (c->lost && i < c->seg_n && before(tcp_seg_start(c, i), c->una + c->wnd)) {
                uint32_t out = tcp_inflight(c);
                if (out && out + (tcp_seg(c, i)->end - tcp_seg_start(c, i)) > c->x.cc.cwnd) {
                    c->flags |= F_CWND_FULL;
                    break;
                }
                if (tcp_resend(s, c, i, now))
                    break;
            } else if (send_next(s, c, 0, now) <= 0) {
                break;
            }
            sent++;
        }
        tcp_arm(c, s, now, sent != 0);
    }
    if (c->flags & F_ACK_NOW)
        tcp_send_ack(s, c, now);
}

/* The persist timer: the peer's window is closed (one byte past it asks for
 * news, RFC 9293 3.8.6.1), or silly for too long (3.8.6.2.1 (4)), or there
 * was no memory. */
void tcp_probe(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (tcp_set_mss(s, c) && !c->seg_n) {
        uint32_t fin = (c->flags & F_FIN) && !(c->flags & F_FIN_SENT);
        if (c->wnd) {
            send_next(s, c, 1, now);
        } else if (c->tx_len || fin) {
            s->tcp.st.probes++;
            send_at_nxt(s, c, c->tx_len ? 1 : 0, !c->tx_len, SEG_PROBE, now);
        }
    }
    if (c->seg_n) {
        c->backoff += !c->wnd && c->backoff < 16;
        c->rto_at = now + tcp_rto_ms(c);
    }
    if (c->wnd)
        tcp_output(s, c, now);
    tcp_arm(c, s, now, 1);
}

/* ---- segments without a full block ---- */

void tcp_reply_rst(struct net_stack *s, const struct tcp_in *g, uint64_t now)
{
    if (g->flags & TH_RST)
        return;
    struct out o = { .src = g->dst, .dst = g->src, .sport = g->dport, .dport = g->sport, .flags = TH_RST,
                     .ttl = 64, .stranger = 1 };
    if (g->flags & TH_ACK) {
        o.seq = g->ack;
    } else {
        o.flags |= TH_ACK;
        o.ack = g->seq + g->len + (uint32_t)!!(g->flags & TH_SYN) + (uint32_t)!!(g->flags & TH_FIN);
    }
    if (g->opts & C_TS)
        opt_ts(&o, 0, g->tsval);        /* RFC 7323 5.2 */
    s->tcp.st.tx_rst++;
    emit(s, &o, NULL, 0, 0, now);
}

static struct out mini(const struct tcp_mini *m, uint32_t seq, uint8_t flags)
{
    return (struct out){ .src = m->ep.laddr, .dst = m->ep.raddr, .sport = m->ep.lport, .dport = m->ep.rport,
                         .seq = seq, .ack = m->rcv_nxt, .flags = flags, .ttl = m->ep.ttl, .ifindex = m->ep.ifindex,
                         .stranger = m->ep.kind == EP_SYN };
}

void tcp_mini_ack(struct net_stack *s, struct tcp_mini *m, uint64_t now)
{
    struct out o = mini(m, m->snd_nxt, TH_ACK);
    o.wnd = (uint16_t)min32(max32(m->wnd >> m->rcv_shift, 1), 65535);
    if (m->flags & C_TS)
        opt_ts(&o, (uint32_t)now + m->ts_off, m->ts_recent);
    emit(s, &o, NULL, 0, 0, now);
}

void tcp_mini_synack(struct net_stack *s, struct tcp_mini *m, uint32_t tsval, uint64_t now)
{
    struct out o = mini(m, m->iss, TH_SYN | TH_ACK);
    o.wnd = (uint16_t)min32(m->wnd, 65535);
    if (m->flags & C_ECN)
        o.flags |= TH_ECE;
    opt_syn(&o, tcp_offer_mss(s, &m->ep), m->flags, m->rcv_shift, tsval, m->ts_recent);
    emit(s, &o, NULL, 0, 0, now);
}
