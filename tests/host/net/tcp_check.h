/* What must hold inside TCP after every step, whatever came in (N2a). It
 * counts everything again from the structures themselves. Our own code. */
#ifndef C2O_TCP_CHECK_H
#define C2O_TCP_CHECK_H
#include "net_test.h"
#include "../../../kernel/net/core/tcp_int.h"

static size_t tc_cost(struct net_stack *s, size_t n) { return s->env.size ? s->env.size(s->env.ctx, n) : n; }

static size_t tc_buf(struct net_stack *s, const struct tbuf *b)
{
    size_t n = 0, chunks = 0;
    if (!b->cap)
        chunks = b->u.one != NULL;
    for (uint32_t i = 0; i < b->cap; i++)
        chunks += b->u.dir[i] != NULL;
    CHECK(chunks == b->chunks);
    CHECK(b->off < TCP_CHUNK);
    CHECK(!(b->cap & (b->cap - 1)) && b->cap <= 256);
    if (b->cap)
        n += tc_cost(s, b->cap * sizeof(void *));
    return n + chunks * tc_cost(s, TCP_CHUNK);
}
/* Every byte of [at, at + n) has a place. */
static int tc_there(const struct tbuf *b, uint32_t at, uint32_t n)
{
    while (n) {
        uint8_t *p;
        uint32_t k = tb_span(b, at, &p);
        if (!k)
            return 0;
        k = min32(k, n);
        at += k;
        n -= k;
    }
    return 1;
}

/* In the table. That none is there twice shows in the count of all. */
static int tc_hashed(struct net_stack *s, const struct tcp_ep *e)
{
    return tcp_find(s, e->laddr, e->lport, e->raddr, e->rport) == e;
}

static void tc_conn(struct net_stack *s, struct net_tcp *c)
{
    size_t rx = tc_buf(s, &c->rx), tx = tc_buf(s, &c->tx);
    if (c->ooo)
        rx += tc_cost(s, sizeof(struct tooo));
    if (c->segs)
        tx += tc_cost(s, c->seg_cap * sizeof(struct tseg));
    CHECK(rx == c->used[RX] && tx == c->used[TX]);
    uint64_t next = s->tcp.next;
    CHECK(!(c->flags & F_ORPHAN) || c->t_misc != NET_NEVER);
    CHECK(next <= c->t_ack && next <= c->t_misc && next <= c->t_at);
    CHECK((c->tkind == T_NONE) == (c->t_at == NET_NEVER));
    CHECK(!(c->flags & F_ACK_SOON) || c->t_ack != NET_NEVER);
    if (c->state == NET_TCP_LISTEN || c->state == NET_TCP_CLOSED) {
        CHECK(!c->seg_n && !c->ooo && !c->tx_len && !c->sacked && !c->lost && !c->sacked_n);
        CHECK(!tc_hashed(s, &c->ep));
        CHECK(c->tkind == T_NONE);
        return;
    }
    CHECK(tc_hashed(s, &c->ep) == 1);
    CHECK(tc_there(&c->rx, 0, c->rx_len) || (c->flags & F_RD_SHUT));
    CHECK(tc_there(&c->tx, 0, c->tx_len));
    CHECK(c->tx_len <= NET_TCP_BUF_MAX && c->rx_len <= NET_TCP_BUF_MAX);
    CHECK(!before(c->rcv_adv, c->rcv_nxt) && c->rcv_adv - c->rcv_nxt <= NET_TCP_BUF_MAX);
    CHECK(c->peer_mss >= NET_TCP_MSS_MIN && c->mss >= 16 && c->mss <= NET_TCP_MSS_MAX);
    if (c->state == NET_TCP_SYN_SENT || c->state == NET_TCP_SYN_RCVD) {
        CHECK(c->una == c->iss && c->nxt == c->iss + 1 && !c->seg_n && !c->tx_len);
        CHECK(c->tkind == T_RTO);
        return;
    }
    /* The records say what is on its way, without gap or overlap. */
    uint32_t at = c->una, sacked = 0, lost = 0, n = 0;
    CHECK(c->seg_n <= c->seg_cap && c->seg_cap <= NET_TCP_SEGS);
    for (uint32_t i = 0; i < c->seg_n; i++) {
        const struct tseg *r = tcp_seg(c, i);
        CHECK(after(r->end, at));
        CHECK((r->flags & (SEG_SACKED | SEG_LOST)) != (SEG_SACKED | SEG_LOST));
        CHECK(!(r->flags & SEG_FIN) || i == c->seg_n - 1u);
        if (r->flags & SEG_SACKED) {
            sacked += r->end - at;
            n++;
        }
        if (r->flags & SEG_LOST)
            lost += r->end - at;
        at = r->end;
    }
    CHECK(at == c->nxt);
    CHECK(sacked == c->sacked && lost == c->lost && n == c->sacked_n);
    uint32_t fin = c->flags & F_FIN_SENT && c->una != c->nxt;
    CHECK(c->nxt - c->una <= c->tx_len + fin);
    CHECK(!(c->flags & F_FIN_SENT) || c->nxt - c->una == c->tx_len + fin);
    CHECK(c->x.cc.cwnd >= 16 && c->x.cc.cwnd <= CC_INF / 2);
    CHECK(c->x.cc.ssthresh >= 32);
    CHECK(c->ca == CA_OPEN || before(c->una, c->recover));
    CHECK(c->rto >= NET_TCP_RTO_MIN_MS && c->rto <= NET_TCP_RTO_MAX_MS);
    /* Nothing waits without a clock running for it. */
    int more = c->seg_n || c->tx_len || ((c->flags & F_FIN) && !(c->flags & F_FIN_SENT));
    CHECK(!more || c->tkind != T_NONE);
    CHECK(!c->seg_n || (c->rto_at != NET_NEVER && (c->t_at <= c->rto_at || c->tkind == T_AGAIN)));
    CHECK(!(c->flags & F_ACK_NOW));
    if (c->state == NET_TCP_TIME_WAIT || (c->state == NET_TCP_FIN_WAIT_2 && (c->flags & F_ORPHAN)))
        CHECK(c->t_misc != NET_NEVER);
    /* Pieces behind a gap: in order, apart, within what we offered, held. */
    uint32_t edge = c->rcv_nxt;
    CHECK(!c->ooo || (c->ooo->n && c->ooo->n <= NET_TCP_RANGES));
    for (uint32_t i = 0; c->ooo && i < c->ooo->n; i++) {
        uint32_t a = c->ooo->r[i].a, b = c->ooo->r[i].b;
        CHECK(after(a, edge) && after(b, a) && !after(b, c->rcv_adv));
        CHECK(tc_there(&c->rx, c->rx_len + (a - c->rcv_nxt), b - a));
        edge = b;
    }
}

static void tcp_check(struct net_stack *s)
{
    struct tcp_stack *t = &s->tcp;
    size_t used = 0, shared = 0;
    uint32_t conns = 0, syns = 0, tws = 0, hashed = 0, eps = 0;
    for (struct net_tcp *c = t->all; c; c = c->all_next) {
        tc_conn(s, c);
        conns++;
        hashed += c->state != NET_TCP_LISTEN && c->state != NET_TCP_CLOSED;
        used += tc_cost(s, sizeof(*c)) + c->used[RX] + c->used[TX];
        for (int d = RX; d <= TX; d++)
            shared += c->used[d] > tcp_min(s, d) ? c->used[d] - tcp_min(s, d) : 0;
        if (c->state == NET_TCP_LISTEN) {
            uint32_t n = 0, half = 0;
            struct net_tcp *last = NULL;
            for (struct net_tcp *q = c->x.l.head; q; q = q->aq_next, n++) {
                CHECK(q->listener == c);
                last = q;
            }
            for (struct tcp_mini *m = t->syn_head; m; m = m->next)
                half += m->listener == c;
            CHECK(n == c->x.l.n && last == c->x.l.tail && n <= NET_TCP_BACKLOG_MAX && half == c->x.l.syns);
        }
    }
    /* Every owner's account. */
    static struct { uint32_t conns, closed, syns, tws; size_t bytes, shared; } sum[NET_TCP_OWNERS];
    memset(sum, 0, sizeof(sum));
    for (struct net_tcp *c = t->all; c; c = c->all_next) {
        sum[c->ep.owner].conns++;
        sum[c->ep.owner].closed += !!(c->flags & F_ORPHAN);
        sum[c->ep.owner].bytes += tc_cost(s, sizeof(*c)) + c->used[RX] + c->used[TX];
        for (int d = RX; d <= TX; d++)
            sum[c->ep.owner].shared += c->used[d] > tcp_min(s, d) ? c->used[d] - tcp_min(s, d) : 0;
    }
    for (struct tcp_mini *m = t->syn_head; m; m = m->next)
        sum[m->ep.owner].syns++;
    for (struct tcp_mini *m = t->tw_head; m; m = m->next)
        sum[m->ep.owner].tws++;
    for (int i = 0; i < NET_TCP_OWNERS; i++) {
        const struct tcp_owner *o = &t->owner[i];
        uint32_t small = sum[i].syns + sum[i].tws;
        CHECK(o->conns == sum[i].conns && o->closed == sum[i].closed && o->syns == sum[i].syns && o->tws == sum[i].tws);
        CHECK(o->bytes == sum[i].bytes + small * tc_cost(s, sizeof(struct tcp_mini)) && o->shared == sum[i].shared);
        if (o->id == NET_TCP_NO_OWNER || !(o->conns + small))
            continue;
        CHECK(o->conns <= t->own_conns && small <= t->own_small);
        /* What takes the place of a full block at its end may go past by itself. */
        CHECK(o->conns * t->unit + o->shared + small * t->small <= t->own_bytes + o->tws * t->small);
        for (int k = 0; k < i; k++)
            CHECK(t->owner[k].id != o->id || !(sum[k].conns + sum[k].syns + sum[k].tws));
    }
    uint32_t listeners = 0;
    for (struct net_tcp *c = t->listeners; c; c = c->aq_next, listeners++)
        CHECK(c->state == NET_TCP_LISTEN);
    for (struct net_tcp *c = t->all; c; c = c->all_next)
        listeners -= c->state == NET_TCP_LISTEN;
    CHECK(!listeners);
    uint64_t end = 0;
    for (struct tcp_mini *m = t->syn_head; m; m = m->next, syns++)
        CHECK(m->ep.kind == EP_SYN && t->next <= m->deadline && tc_hashed(s, &m->ep) == 1);
    for (struct tcp_mini *m = t->tw_head; m; m = m->next, tws++) {
        CHECK((m->ep.kind == EP_TW || m->ep.kind == EP_FIN2) && t->next <= m->deadline && m->deadline >= end
              && tc_hashed(s, &m->ep) == 1);
        end = m->deadline;
    }
    for (int i = 0; i < TCP_HASH; i++)
        for (struct tcp_ep *e = t->hash[i]; e; e = e->hnext)
            eps++;
    CHECK(eps == hashed + syns + tws);
    CHECK(conns == t->conns && syns == t->syns && tws == t->tws);
    CHECK(conns <= t->conn_max && syns <= t->syn_max && tws <= t->tw_max);
    used += (syns + tws) * tc_cost(s, sizeof(struct tcp_mini));
    CHECK(used == t->used && shared == t->shared && shared <= t->shared_max && used <= t->max);
    CHECK(s->pool.used >= used && s->pool.used <= s->pool.limit);
}
#endif
