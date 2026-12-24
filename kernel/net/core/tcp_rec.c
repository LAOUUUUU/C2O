/* TCP's segments on their way (N2a, decision 036): the scoreboard (RFC 2018),
 * RACK-TLP (RFC 8985), recovery without SACK (RFC 6582), round trips and the
 * retransmission timer (RFC 6298). Every walk is over at most NET_TCP_SEGS
 * records. Our own code. */
#include "tcp_int.h"

#define NONE32 0xffffffffu

/* ---- the ring of records ---- */

struct tseg *tcp_seg(const struct net_tcp *c, uint32_t i)
{
    return &c->segs[(c->seg_head + i) & (c->seg_cap - 1u)];
}

uint32_t tcp_seg_start(const struct net_tcp *c, uint32_t i) { return i ? tcp_seg(c, i - 1)->end : c->una; }

/* Room for a segment's record and one for a FIN on it; grows by doubling
 * while memory allows. */
int tcp_seg_room(struct net_stack *s, struct net_tcp *c)
{
    if (c->seg_n + 2 <= c->seg_cap)
        return 1;
    uint32_t cap = c->seg_cap ? c->seg_cap * 2u : TCP_SEG0;
    if (cap > NET_TCP_SEGS)
        return 0;
    struct tseg *n = tcp_take(s, c, TX, cap * sizeof(*n));
    if (!n)
        return 0;
    for (uint32_t i = 0; i < c->seg_n; i++)
        n[i] = *tcp_seg(c, i);
    if (c->segs)
        tcp_give(s, c, TX, c->segs, c->seg_cap * sizeof(*n));
    c->segs = n;
    c->seg_cap = (uint16_t)cap;
    c->seg_head = 0;
    return 1;
}

void tcp_seg_add(struct net_tcp *c, uint32_t end, uint8_t flags, uint32_t us, uint32_t tsval)
{
    c->seg_n++;
    *tcp_seg(c, c->seg_n - 1u) = (struct tseg){ .end = end, .ts = us, .tsval = (uint16_t)tsval, .flags = flags };
}

void tcp_seg_free(struct net_stack *s, struct net_tcp *c)
{
    if (c->segs)
        tcp_give(s, c, TX, c->segs, c->seg_cap * sizeof(*c->segs));
    c->segs = NULL;
    c->seg_cap = c->seg_head = 0;
}

/* Nothing queued, nothing on its way: an idle connection keeps neither
 * chunks nor records. While text is queued the records stay, or it could not
 * be sent when others have taken all there is. */
void tcp_tx_idle(struct net_stack *s, struct net_tcp *c)
{
    if (c->tx_len || c->seg_n || (c->flags & F_TX_HELD))
        return;
    tb_cut(s, c, TX, 0);
    tcp_seg_free(s, c);
}

/* RFC 9937 6.2: what was sent, less what arrived, less what is lost and not
 * sent again. Without SACK every duplicate ACK stands for a segment. */
uint32_t tcp_inflight(const struct net_tcp *c)
{
    uint32_t out = c->nxt - c->una - c->sacked - c->lost;
    if (!(c->opts & C_SACK))
        out -= min32((uint32_t)c->dupacks * c->mss, out);
    return out;
}

/* ---- round trips (RFC 6298) ---- */

uint32_t tcp_min_rtt(const struct net_tcp *c) { return min32(c->min_cur, c->min_prev); }

void tcp_rtt(struct net_tcp *c, uint32_t us, uint64_t now)
{
    us = min32(max32(us, 1), NET_TCP_RTO_MAX_MS * 1000u);
    /* RACK's shortest round trip, over the last 5 to 10 s. */
    if ((uint32_t)now - c->min_at > 5000) {
        c->min_prev = (uint32_t)now - c->min_at > 10000 ? NONE32 : c->min_cur;
        c->min_cur = NONE32;
        c->min_at = (uint32_t)now;
    }
    c->min_cur = min32(c->min_cur, us);
    c->flags |= F_RTT_NEW;
    c->backoff = 0;             /* a new measurement ends the backing off (5.7) */
    if (!(c->flags & F_RTT)) {
        c->flags |= F_RTT;
        c->srtt = us;           /* 2.2 */
        c->rttvar = us / 2;
    } else {
        /* One sample per round trip: that is what the weights were made for
         * (RFC 7323 4.2). */
        if (before(c->una, c->rtt_seq))
            return;
        uint32_t err = us > c->srtt ? us - c->srtt : c->srtt - us;
        c->rttvar = (uint32_t)((3ull * c->rttvar + err) / 4);     /* 2.3, in this order */
        c->srtt = (uint32_t)((7ull * c->srtt + us) / 8);
    }
    c->rtt_seq = c->nxt;
    uint64_t var = 4ull * c->rttvar;
    uint64_t ms = (c->srtt + (var > 1000 ? var : 1000) + 999) / 1000;    /* G = 1 ms */
    c->rto = ms < NET_TCP_RTO_MIN_MS ? NET_TCP_RTO_MIN_MS : ms > NET_TCP_RTO_MAX_MS ? NET_TCP_RTO_MAX_MS : (uint32_t)ms;
}

uint64_t tcp_rto_ms(const struct net_tcp *c)
{
    uint64_t t = (uint64_t)c->rto << c->backoff;        /* backoff is at most 16 */
    return t < NET_TCP_RTO_MAX_MS ? t : NET_TCP_RTO_MAX_MS;
}

/* ---- RACK (RFC 8985 6.2) ---- */

static int sent_after(uint32_t t1, uint32_t seq1, uint32_t t2, uint32_t seq2)
{
    return after(t1, t2) || (t1 == t2 && after(seq1, seq2));
}

/* r arrived: steps 2 and 3, and the round trip it took. */
static void delivered(struct net_tcp *c, const struct tseg *r, uint32_t us, const struct tcp_in *g,
                      struct tcp_ackinfo *a)
{
    if (after(r->end, c->fack))
        c->fack = r->end;
    else if (before(r->end, c->fack) && !(r->flags & SEG_RETX))
        c->flags |= F_REORDER;
    uint32_t rtt = us - r->ts;
    if (r->flags & SEG_RETX) {
        /* Perhaps the answer to an earlier transmission. */
        if ((c->opts & C_TS) && (int16_t)((uint16_t)g->tsecr - r->tsval) < 0)
            return;
        if (rtt < tcp_min_rtt(c))
            return;
    } else if (!a->has_rtt) {
        a->has_rtt = 1;
        a->rtt = rtt;
    }
    c->rack_rtt = rtt;
    if (!(c->flags & F_RACK) || sent_after(r->ts, r->end, c->rack_ts, c->rack_end)) {
        c->flags |= F_RACK;
        c->rack_ts = r->ts;
        c->rack_end = r->end;
    }
}

static uint32_t reo_window(const struct net_tcp *c)
{
    if (!(c->flags & F_REORDER) && (c->ca != CA_OPEN || c->sacked_n >= 3))
        return 0;
    uint32_t min = tcp_min_rtt(c);
    return min == NONE32 ? 0 : (uint32_t)min32((uint32_t)((uint64_t)c->reo_mult * min / 4), c->srtt);
}

static void mark_lost(struct net_tcp *c, uint32_t i, struct tcp_ackinfo *a)
{
    struct tseg *r = tcp_seg(c, i);
    uint32_t len = r->end - tcp_seg_start(c, i);
    if (r->flags & (SEG_LOST | SEG_SACKED))
        return;
    if (r->flags & SEG_RETX)
        a->lost_again = 1;
    r->flags |= SEG_LOST;
    c->lost += len;
    a->newly_lost += len;
}

/* Step 5. Sets or ends the reordering timer. */
static void rack_detect(struct net_tcp *c, struct tcp_ackinfo *a, uint32_t us, uint64_t now)
{
    if (c->tkind == T_REO)
        c->tkind = T_NONE;
    if (!(c->flags & F_RACK))
        return;
    uint32_t wait = c->rack_rtt + reo_window(c), timeout = 0;
    for (uint32_t i = 0; i < c->seg_n; i++) {
        const struct tseg *r = tcp_seg(c, i);
        if ((r->flags & (SEG_SACKED | SEG_LOST)) || !sent_after(c->rack_ts, c->rack_end, r->ts, r->end))
            continue;
        uint32_t gone = us - r->ts;
        if (gone >= wait)
            mark_lost(c, i, a);
        else
            timeout = max32(timeout, wait - gone);
    }
    if (timeout) {
        c->tkind = T_REO;
        c->t_at = now + (timeout + 999) / 1000;     /* tcp_arm, which always follows, sees to it */
    }
}

/* ---- recovery ---- */

static void enter_recovery(struct net_stack *s, struct net_tcp *c, const struct tcp_ackinfo *a, uint32_t flight,
                           uint32_t us)
{
    s->tcp.st.fast_recovery++;
    cc_reduce(&c->x.cc, c->mss, flight);
    cc_recovery(&c->x.cc, c->nxt - c->una - c->sacked + a->newly_sacked + a->acked);
    c->ca = CA_RECOVERY;
    c->recover = c->nxt;
    c->episode = us;
    c->flags |= F_CWR;
    c->flags &= ~(uint32_t)(F_TLP | F_TLP_RETX);
}

static void leave_recovery(struct net_tcp *c)
{
    if (c->ca == CA_RECOVERY)
        cc_recovered(&c->x.cc);
    c->ca = CA_OPEN;
    if (c->reo_persist && !--c->reo_persist)
        c->reo_mult = 1;
}

/* Lost for a reason that is not congestion (a probe of a closed window, a
 * datagram too big): sent again, the window stays. */
static void lose_quietly(struct net_tcp *c, uint32_t i)
{
    struct tcp_ackinfo none = { 0 };
    mark_lost(c, i, &none);
}

static void forget_sacks(struct net_tcp *c)
{
    for (uint32_t i = 0; i < c->seg_n; i++)
        tcp_seg(c, i)->flags &= (uint8_t)~SEG_SACKED;
    c->sacked = c->sacked_n = 0;
}

/* The blocks of a SACK option, checked and in order: a peer may say anything. */
static uint32_t sack_blocks(struct net_tcp *c, const struct tcp_in *g, struct tcp_ackinfo *a, uint32_t out[4][2])
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < g->nsack; i++) {
        uint32_t x = g->sack[i].a, y = g->sack[i].b;
        if (!before(x, y))
            continue;
        if (!i && ((!after(y, g->ack) && !before(x, c->una - c->max_wnd))
                   || (g->nsack > 1 && !before(x, g->sack[1].a) && !after(y, g->sack[1].b)))) {
            a->dsack = 1;       /* RFC 2883 4 */
            c->dsack_seen = y;
            continue;
        }
        if (before(x, c->una) || after(y, c->nxt))
            continue;
        uint32_t k = n++;
        for (; k && after(out[k - 1][0], x); k--) {
            out[k][0] = out[k - 1][0];
            out[k][1] = out[k - 1][1];
        }
        out[k][0] = x;
        out[k][1] = y;
    }
    return n;
}

static void take_sacks(struct net_tcp *c, const struct tcp_in *g, struct tcp_ackinfo *a, uint32_t us)
{
    uint32_t b[4][2], n = sack_blocks(c, g, a, b);
    for (uint32_t k = 0; k < n; k++) {
        /* The first record that ends after the block begins. */
        uint32_t lo = 0, hi = c->seg_n;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (after(tcp_seg(c, mid)->end, b[k][0]))
                hi = mid;
            else
                lo = mid + 1;
        }
        if (lo < c->seg_n && before(tcp_seg_start(c, lo), b[k][0]))
            lo++;               /* only partly in it */
        for (; lo < c->seg_n && !after(tcp_seg(c, lo)->end, b[k][1]); lo++) {
            struct tseg *r = tcp_seg(c, lo);
            uint32_t len = r->end - tcp_seg_start(c, lo);
            if (r->flags & SEG_SACKED)
                continue;
            if (r->flags & SEG_LOST)
                c->lost -= len;
            r->flags = (uint8_t)((r->flags & ~SEG_LOST) | SEG_SACKED);
            c->sacked += len;
            c->sacked_n++;
            a->newly_sacked += len;
            a->delivered += len;
            delivered(c, r, us, g, a);
        }
    }
}

/* SND.UNA moves to ack: records and data before it go. */
static void take_ack(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, struct tcp_ackinfo *a,
                     uint32_t us, uint64_t now)
{
    uint32_t start = c->una, hdr = 40u + (c->opts & C_TS ? 12u : 0);
    a->acked = g->ack - c->una;
    while (c->seg_n && !after(tcp_seg(c, 0)->end, g->ack)) {
        const struct tseg *r = tcp_seg(c, 0);
        uint32_t len = r->end - start;
        if (r->flags & SEG_SACKED) {
            c->sacked -= len;
            c->sacked_n--;
        } else {
            a->delivered += len;
            delivered(c, r, us, g, a);
        }
        if (r->flags & SEG_LOST)
            c->lost -= len;
        c->maxacked = (uint16_t)max32(c->maxacked, min32(len + hdr, 65535));
        start = r->end;
        c->seg_head = (uint16_t)((c->seg_head + 1u) & (c->seg_cap - 1u));
        c->seg_n--;
    }
    uint32_t part = g->ack - start;
    if (part && c->seg_n) {     /* into the middle of one */
        const struct tseg *r = tcp_seg(c, 0);
        if (r->flags & SEG_SACKED)
            c->sacked -= part;
        else
            a->delivered += part;
        if (r->flags & SEG_LOST)
            c->lost -= part;
    }
    if (after(g->ack, c->fack))
        c->fack = g->ack;
    c->una = g->ack;
    if (c->icmp_mtu && after(c->una, c->icmp_seq))
        c->icmp_mtu = 0;        /* it arrived: the message was false (RFC 5927 7.2) */
    uint32_t bytes = min32(a->acked, c->tx_len);        /* without our FIN */
    tb_drop(s, c, TX, bytes);
    c->tx_len -= bytes;
    if (!c->seg_n)
        c->flags &= ~(uint32_t)F_RACK;
    tcp_tx_idle(s, c);
    c->retries = 0;
    c->stall = (uint32_t)now;
    c->rto_at = c->seg_n ? now + tcp_rto_ms(c) : NET_NEVER;     /* RFC 6298 5.2, 5.3 */
}

/* RFC 8985 7.4.2. */
static void tlp_ack(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, const struct tcp_ackinfo *a,
                    int dupack, uint32_t flight)
{
    if (!(c->flags & F_TLP) || before(g->ack, c->tlp_end))
        return;
    if (!(c->flags & F_TLP_RETX) || (a->dsack && c->dsack_seen == c->tlp_end) || (dupack && !g->nsack)) {
        c->flags &= ~(uint32_t)(F_TLP | F_TLP_RETX);
    } else if (after(g->ack, c->tlp_end)) {
        /* The probe repaired a loss nobody else will tell us about. */
        c->flags &= ~(uint32_t)(F_TLP | F_TLP_RETX);
        c->flags |= F_CWR;
        cc_reduce(&c->x.cc, c->mss, flight);
        cc_recovered(&c->x.cc);
        s->tcp.st.fast_recovery++;
    }
}

/* Without SACK (RFC 6582): the third duplicate ACK loses the first segment,
 * and so does every ACK that moves on but not to the end. */
static void newreno(struct net_tcp *c, struct tcp_ackinfo *a, int dupack)
{
    if (a->acked) {
        uint32_t had = (uint32_t)c->dupacks * c->mss;
        a->delivered = a->acked > had ? a->acked - had : 0;
        uint32_t gone = a->acked / c->mss;
        c->dupacks = c->ca == CA_RECOVERY && c->dupacks > gone ? (uint8_t)(c->dupacks - gone) : 0;
        if (c->ca == CA_RECOVERY && before(c->una, c->recover) && c->seg_n)
            mark_lost(c, 0, a);
    } else if (dupack && c->seg_n) {
        if (c->dupacks < 255)
            c->dupacks++;
        a->delivered = c->ca != CA_RECOVERY || c->x.cc.prr_delivered < c->x.cc.prr_fs ? c->mss : 0;
        if (c->dupacks == 3 && c->ca == CA_OPEN && !before(c->una, c->recover))
            mark_lost(c, 0, a);
    }
}

void tcp_ack(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, int dupack, uint64_t now)
{
    struct tcp_ackinfo a = { 0 };
    uint32_t us = tcp_usec(s, now), flight = c->nxt - c->una;
    if (after(g->ack, c->una))
        take_ack(s, c, g, &a, us, now);
    if (c->opts & C_SACK)
        take_sacks(c, g, &a, us);
    if (a.acked && !a.has_rtt && (c->opts & C_TS)) {
        /* Only segments sent twice: the echo says which copy it was (RFC
         * 6298 3, RFC 7323 4.1). */
        uint32_t ms = (uint32_t)now - (g->tsecr - c->ts_off);
        if (ms <= NET_TCP_RTO_MAX_MS) {
            a.has_rtt = 1;
            a.rtt = max32(ms * 1000, 1);
        }
    }
    if (a.has_rtt) {
        tcp_rtt(c, a.rtt, now);
        cc_rtt(&c->x.cc, a.rtt, c->una, c->nxt);
        if (a.acked && c->seg_n)
            c->rto_at = now + tcp_rto_ms(c);    /* with the new value */
    }
    if (a.dsack) {
        s->tcp.st.dsack_rx++;
        if ((c->flags & F_DSACK_ROUND) && !before(c->una, c->dsack_round))
            c->flags &= ~(uint32_t)F_DSACK_ROUND;
        if (!(c->flags & F_DSACK_ROUND)) {
            c->flags |= F_DSACK_ROUND;
            c->dsack_round = c->nxt;
            if (c->reo_mult < 255)
                c->reo_mult++;
            /* What we took for lost had only been overtaken. RFC 8985 leaves
             * reordering_seen alone here; then three SACKs would go on
             * costing a retransmission each time. */
            if (!(c->flags & F_TLP))
                c->flags |= F_REORDER;
            c->reo_persist = 16;
        }
    }
    tlp_ack(s, c, g, &a, dupack, flight);
    if (c->ca != CA_OPEN && !before(c->una, c->recover))
        leave_recovery(c);
    if (c->opts & C_SACK)
        rack_detect(c, &a, us, now);
    else
        newreno(c, &a, dupack);
    /* A closed window that opened: what probed it was refused, not lost. */
    if (c->seg_n && c->wnd && !a.acked && (tcp_seg(c, 0)->flags & SEG_PROBE)
        && !(tcp_seg(c, 0)->flags & (SEG_SACKED | SEG_LOST))) {
        lose_quietly(c, 0);
        c->backoff = 0;
    }

    int limited = !!(c->flags & F_CWND_FULL), safe = a.acked && !a.newly_lost;
    c->flags &= ~(uint32_t)F_CWND_FULL;
    if (a.newly_lost && (c->ca == CA_OPEN
                         || (c->ca == CA_RECOVERY && a.lost_again && us - c->episode > c->srtt)))
        enter_recovery(s, c, &a, flight, us);   /* the second: a retransmission was lost too (RFC 5681 4.3) */
    if (c->ca == CA_RECOVERY) {
        cc_prr(&c->x.cc, c->mss, a.delivered, tcp_inflight(c), safe);
    } else if ((c->opts & C_ECN) && (g->flags & TH_ECE) && !(g->flags & TH_SYN)) {
        if (c->ca == CA_OPEN && !before(c->una, c->cwr_seq) && flight) {
            /* Once per window of data (RFC 3168 6.1.2). */
            int one = c->x.cc.cwnd <= c->mss;
            cc_ece(&c->x.cc, c->mss, flight);
            c->cwr_seq = c->nxt;
            c->flags |= F_CWR | (one ? F_HOLD : 0);     /* no window left to take away: wait */
            s->tcp.st.ecn_reduced++;
        }
    } else {
        cc_ack(&c->x.cc, c->mss, a.acked, c->srtt, (uint32_t)now, limited);
    }
    tcp_arm(c, s, now, a.acked != 0);
}

/* ---- timers ---- */

/* How long without an answer is too long, ms; 0: for ever. */
static uint32_t patience(const struct net_tcp *c)
{
    if (c->flags & F_ORPHAN)
        return c->user_ms ? min32(c->user_ms, NET_TCP_ORPHAN_MS) : NET_TCP_ORPHAN_MS;
    if ((c->state == NET_TCP_SYN_SENT || c->state == NET_TCP_SYN_RCVD) && c->user_ms == NET_TCP_USER_MS)
        return 180000;          /* RFC 9293 MUST-23 */
    return c->user_ms;
}

static uint32_t waited(const struct net_tcp *c, uint64_t now)
{
    /* A closed window may stay closed as long as the peer says so (MUST-37),
     * but not for a connection no program holds any more. */
    if (!c->wnd && !(c->flags & F_ORPHAN) && c->state > NET_TCP_SYN_RCVD)
        return min32((uint32_t)now - c->last_rx, (uint32_t)now - c->stall);
    return (uint32_t)now - c->stall;
}

/* The timer that would give up goes off no later than that. */
static void impatient(struct net_tcp *c, uint64_t now)
{
    uint32_t lim = patience(c), w = waited(c, now);
    if (lim && c->t_at > now + (lim > w ? lim - w : 0))
        c->t_at = now + (lim > w ? lim - w : 0);
}

/* 1: it waited too long, and c may be gone. */
static int gave_up(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    uint32_t lim = patience(c);
    if (!lim || waited(c, now) < lim)
        return 0;
    s->tcp.st.timeouts++;
    tcp_done(s, c, c->soft_error ? c->soft_error : NET_ETIMEDOUT);
    return 1;
}

/* Which timer runs: one at a time (RFC 8985 5.4). fresh: new data left or
 * was acknowledged, so a probe timeout starts over. */
void tcp_arm(struct net_tcp *c, struct net_stack *s, uint64_t now, int fresh)
{
    if (c->tkind == T_AGAIN)
        return;
    int handshake = c->state == NET_TCP_SYN_SENT || c->state == NET_TCP_SYN_RCVD;
    if (!c->seg_n && !handshake) {
        c->rto_at = NET_NEVER;
        int more = c->tx_len || ((c->flags & F_FIN) && !(c->flags & F_FIN_SENT));
        if (c->state < NET_TCP_ESTABLISHED || !more) {
            c->tkind = T_NONE;
        } else if (c->tkind != T_PERSIST) {
            /* Held back by the window, by memory, by having no way to the
             * peer or by the program (more): the waiting begins here. */
            c->tkind = T_PERSIST;
            c->stall = (uint32_t)now;
            c->t_at = now + ((c->flags & F_MORE) && c->wnd ? 200 : tcp_rto_ms(c));
            impatient(c, now);
        }
    } else {
        if (c->rto_at == NET_NEVER)
            c->rto_at = now + tcp_rto_ms(c);
        if (c->tkind != T_REO) {
            int probe = !handshake && c->ca == CA_OPEN && (c->opts & C_SACK) && !c->sacked && !(c->flags & F_TLP)
                        && (c->flags & F_RTT_NEW) && !(tcp_seg(c, 0)->flags & SEG_PROBE);
            if (!probe) {
                c->tkind = T_RTO;
                c->t_at = c->rto_at;
            } else if (fresh || c->tkind != T_PTO) {
                uint64_t pto = 1000;
                if (c->flags & F_RTT)
                    pto = (2ull * c->srtt + (c->seg_n == 1 ? NET_TCP_PEER_DELACK_US : 0) + 999) / 1000;
                c->tkind = T_PTO;
                c->t_at = now + (pto < 10 ? 10 : pto);  /* our clock ticks in ms, and we may be late too */
            }
        }
        if (c->t_at > c->rto_at)
            c->t_at = c->rto_at;
        if (c->tkind == T_RTO)
            impatient(c, now);
    }
    if (c->tkind != T_NONE)
        tcp_due(s, c->t_at);
    else
        c->t_at = NET_NEVER;
}

static void on_syn_timeout(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    c->backoff += c->backoff < 16;
    c->retries += c->retries < 255;
    c->flags |= F_SYN_RETX;
    s->tcp.st.rto++;
    s->tcp.st.retransmits++;
    c->rto_at = now + tcp_rto_ms(c);
    tcp_send_syn(s, c, now);
    tcp_arm(c, s, now, 0);
}

static void on_rto(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (gave_up(s, c, now))
        return;
    if (now < c->rto_at) {
        tcp_arm(c, s, now, 0);
        return;
    }
    if (!c->seg_n) {
        on_syn_timeout(s, c, now);
        return;
    }
    uint32_t us = tcp_usec(s, now), flight = c->nxt - c->una;
    struct tseg *head = tcp_seg(c, 0);
    int refused = !c->wnd || (head->flags & SEG_PROBE);
    c->backoff += c->backoff < 16;
    c->retries += c->retries < 255;
    if (refused) {
        s->tcp.st.probes++;     /* a closed window is no congestion */
    } else {
        s->tcp.st.rto++;
        cc_timeout(&c->x.cc, c->mss, flight, c->ca == CA_LOSS && c->rto_una == c->una);
        c->rto_una = c->una;
        c->ca = CA_LOSS;
        c->recover = c->nxt;
        c->dupacks = 0;
        c->flags |= F_CWR;
        c->flags &= ~(uint32_t)(F_TLP | F_TLP_RETX);
    }
    if (head->flags & SEG_SACKED) {
        /* It has it, yet does not acknowledge it: the peer threw away what
         * it had confirmed (RFC 2018 8). */
        s->tcp.st.reneged++;
        forget_sacks(c);
    }
    uint32_t wait = c->rack_rtt + reo_window(c);
    int all = !(c->opts & C_SACK);
    for (uint32_t i = 0; i < c->seg_n && !refused; i++)     /* RFC 8985 6.3 */
        if (!i || all || !(c->flags & F_RACK) || us - tcp_seg(c, i)->ts >= wait)
            lose_quietly(c, i);
    if (refused)
        lose_quietly(c, 0);
    if (!refused && c->retries >= 2 && !(c->flags & F_NODF)) {
        /* Perhaps big ones do not get through and nobody says why (RFC 4821
         * 7.7): 1024, then the least we believe in, then without DF. */
        uint32_t size = c->mss + 40u + (c->opts & C_TS ? 12u : 0);
        tcp_lower_pmtu(s, c, size > 1024 ? 1024 : size > NET_TCP_PMTU_MIN ? NET_TCP_PMTU_MIN : 0, now);
    }
    if (c->icmp_mtu && c->retries >= 1) {   /* RFC 5927 7.2: believed now that nothing moves */
        uint32_t mtu = c->icmp_mtu;
        c->icmp_mtu = 0;
        tcp_lower_pmtu(s, c, mtu, now);
    }
    c->tkind = T_NONE;
    c->rto_at = now + tcp_rto_ms(c);        /* 5.6 */
    tcp_resend(s, c, 0, now);               /* 5.4 */
    tcp_output(s, c, now);
    tcp_arm(c, s, now, 0);
}

/* RFC 8985 7.3. */
static void on_pto(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    c->tkind = T_RTO;
    if (!(c->flags & F_TLP) && (c->flags & F_RTT_NEW) && c->seg_n) {
        c->flags &= ~(uint32_t)(F_RTT_NEW | F_TLP_RETX);
        s->tcp.st.tlp++;
        if (!tcp_send_new(s, c, now)) {
            uint32_t i = c->seg_n - 1u;
            i -= i && (tcp_seg(c, i)->flags & SEG_FIN);     /* the last text, and the FIN with it */
            c->flags |= F_TLP_RETX;
            tcp_resend(s, c, i, now);
        }
        c->flags |= F_TLP;
        c->tlp_end = c->nxt;
        c->rto_at = now + tcp_rto_ms(c);
    }
    tcp_arm(c, s, now, 0);
}

static void on_reorder(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    struct tcp_ackinfo a = { 0 };
    uint32_t us = tcp_usec(s, now);
    rack_detect(c, &a, us, now);
    if (a.newly_lost) {
        if (c->ca == CA_OPEN)
            enter_recovery(s, c, &a, c->nxt - c->una, us);
        /* No ACK clocks this one out: a segment, and PRR goes on from there. */
        if (c->ca == CA_RECOVERY)
            c->x.cc.cwnd = min32(c->x.cc.cwnd, tcp_inflight(c) + c->mss);
    }
    tcp_output(s, c, now);
    tcp_arm(c, s, now, 0);
}

void tcp_timer(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    switch (c->tkind) {
    case T_RTO: on_rto(s, c, now); break;
    case T_PTO:
        if (now >= c->rto_at)
            on_rto(s, c, now);
        else
            on_pto(s, c, now);
        break;
    case T_REO:
        if (now >= c->rto_at)
            on_rto(s, c, now);
        else
            on_reorder(s, c, now);
        break;
    case T_PERSIST:
        if (gave_up(s, c, now))
            break;
        c->flags &= ~(uint32_t)F_HOLD;
        tcp_probe(s, c, now);
        if (c->tkind == T_PERSIST) {    /* nothing could go: again later, a little less often */
            c->backoff += c->backoff < (c->wnd ? 4 : 16);
            c->t_at = now + tcp_rto_ms(c);
            impatient(c, now);
        }
        break;
    case T_AGAIN:
        c->tkind = T_NONE;
        tcp_output(s, c, now);
        tcp_arm(c, s, now, 1);
        break;
    default:
        c->t_at = NET_NEVER;
    }
}

/* The path takes less than we thought. What is out and larger was dropped on
 * the way: it is lost without congestion (RFC 1191 6.4), and goes again
 * whole, without DF, since it cannot be cut differently any more (6.5). */
void tcp_lower_pmtu(struct net_stack *s, struct net_tcp *c, uint32_t mtu, uint64_t now)
{
    if (mtu < NET_TCP_PMTU_MIN) {
        c->flags |= F_NODF;     /* smaller is not believable; let the routers cut */
        mtu = NET_TCP_PMTU_MIN;
        c->pmtu_at = (uint32_t)(now / 1000);
    }
    if (mtu >= c->pmtu)
        return;
    uint32_t old = c->mss, hdr = 40u + (c->opts & C_TS ? 12u : 0);
    s->tcp.st.pmtu_lower++;
    c->pmtu = (uint16_t)mtu;
    c->pmtu_at = (uint32_t)(now / 1000);
    c->maxsent = c->maxacked = 68;
    tcp_set_mss(s, c);
    for (uint32_t i = 0; i < c->seg_n; i++)
        if (tcp_seg(c, i)->end - tcp_seg_start(c, i) + hdr > mtu)
            lose_quietly(c, i);
    if (c->mss < old)           /* RFC 5681 3.1 */
        c->x.cc.cwnd = max32((uint32_t)((uint64_t)c->x.cc.cwnd * c->mss / old), c->mss);
}
