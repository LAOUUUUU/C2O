/* TCP input (N2a, decision 036): segments and their options, the state
 * machine of RFC 9293 3.10.7 with the checks of RFC 5961 and RFC 7323, data
 * behind gaps, handshakes and the ends of connections. Everything in a
 * segment is a stranger's word until its numbers fit. Our own code. */
#include "tcp_int.h"

/* ---- parsing ---- */

/* 0: a length makes no sense, the segment goes. */
static int options(struct tcp_in *g, const uint8_t *o, uint32_t n)
{
    for (uint32_t i = 0; i < n; ) {
        uint8_t kind = o[i];
        if (kind == 0)
            break;
        if (kind == 1) {
            i++;
            continue;
        }
        if (i + 1 >= n || o[i + 1] < 2 || o[i + 1] > n - i)
            return 0;
        uint8_t len = o[i + 1];
        const uint8_t *p = o + i + 2;
        int syn = g->flags & TH_SYN;
        if (kind == 2 && len == 4 && syn) {
            g->mss = get16(p);
        } else if (kind == 3 && len == 3 && syn) {
            g->opts |= C_WS;
            g->wscale = p[0] > 14 ? 14 : p[0];      /* RFC 7323 2.3 */
        } else if (kind == 4 && len == 2 && syn) {
            g->opts |= C_SACK;
        } else if (kind == 5 && len >= 10 && (len - 2) % 8 == 0) {
            g->nsack = (uint8_t)((len - 2) / 8);    /* at most 4 fit */
            for (uint32_t k = 0; k < g->nsack; k++) {
                g->sack[k].a = get32(p + 8 * k);
                g->sack[k].b = get32(p + 8 * k + 4);
            }
        } else if (kind == 8 && len == 10) {
            g->opts |= C_TS;
            g->tsval = get32(p);
            g->tsecr = get32(p + 4);
        }
        i += len;
    }
    return 1;
}

static int parse(struct net_stack *s, const struct pbuf *b, const struct ip4_info *in, struct tcp_in *g)
{
    const uint8_t *h = b->data + in->hlen;
    uint32_t len = b->len - in->hlen, hl = len >= TCP_HLEN ? (uint32_t)(h[12] >> 4) * 4 : 0;
    memset(g, 0, sizeof(*g));
    if (hl < TCP_HLEN || hl > len || !get16(h) || !get16(h + 2)) {
        s->tcp.st.rx_bad++;
        return 0;
    }
    if (ck_finish(ck_add(ck_pseudo4(in->src, in->dst, IP_TCP, (uint16_t)len), h, len))) {
        s->tcp.st.rx_bad_checksum++;
        return 0;
    }
    g->src = in->src;
    g->dst = in->dst;
    g->sport = get16(h);
    g->dport = get16(h + 2);
    g->seq = get32(h + 4);
    g->ack = get32(h + 8);
    g->flags = h[13];
    g->wnd = get16(h + 14);
    g->data = h + hl;
    g->len = len - hl;
    g->ifindex = in->ifindex;
    g->ce = in->ecn == 3;
    if (!options(g, h + TCP_HLEN, hl - TCP_HLEN)
        || ((g->flags & TH_SYN) && (g->flags & (TH_FIN | TH_RST)))) {      /* no honest one is both */
        s->tcp.st.rx_bad++;
        return 0;
    }
    if (g->flags & TH_SYN)
        g->len = 0;             /* data on a SYN comes again: only the SYN is acknowledged */
    return 1;
}

/* ---- pieces behind a gap ---- */

static void drop_ooo(struct net_stack *s, struct net_tcp *c)
{
    if (c->ooo)
        tcp_give(s, c, RX, c->ooo, sizeof(*c->ooo));
    c->ooo = NULL;
}

/* Where [a, b) goes: the first piece that ends at or after a. */
static uint32_t ooo_at(const struct tooo *q, uint32_t a)
{
    uint32_t i = 0;
    while (i < q->n && before(q->r[i].b, a))
        i++;
    return i;
}

/* 0: the list is full and [a, b) touches nothing in it. */
static int ooo_add(struct tooo *q, uint32_t a, uint32_t b)
{
    uint32_t i = ooo_at(q, a), k = i;
    while (k < q->n && !after(q->r[k].a, b)) {      /* all that it touches become one */
        if (before(q->r[k].a, a))
            a = q->r[k].a;
        if (after(q->r[k].b, b))
            b = q->r[k].b;
        k++;
    }
    uint32_t gone = k - i;
    if (!gone && q->n >= NET_TCP_RANGES)
        return 0;
    memmove(&q->r[i + 1], &q->r[k], (q->n - k) * sizeof(q->r[0]));
    q->r[i].a = a;
    q->r[i].b = b;
    q->n = q->n - gone + 1;
    return 1;
}

static void take_ooo(struct net_stack *s, struct net_tcp *c, uint32_t seq, const uint8_t *d, uint32_t len)
{
    c->flags |= F_ACK_NOW;      /* RFC 5681 4.2 */
    if (!len)
        return;
    if (!c->ooo) {
        c->ooo = tcp_take(s, c, RX, sizeof(*c->ooo));
        if (!c->ooo) {
            s->tcp.st.ooo_dropped++;
            return;
        }
    }
    struct tooo *q = c->ooo;
    uint32_t i = ooo_at(q, seq);
    int touches = i < q->n && !after(q->r[i].a, seq + len);
    if (touches && !before(seq, q->r[i].a) && !after(seq + len, q->r[i].b)) {
        c->flags |= F_DSACK;    /* we have all of it */
        c->dsack_a = seq;
        c->dsack_b = seq + len;
    } else {
        /* What counts is the part that found a place: it may touch less than
         * the whole would have. */
        if (touches || q->n < NET_TCP_RANGES)
            len = tb_write(s, c, RX, c->rx_len + (seq - c->rcv_nxt), d, len);
        else
            len = 0;
        if (!len || !ooo_add(q, seq, seq + len)) {
            s->tcp.st.ooo_dropped++;
            len = 0;
        }
    }
    if (len) {
        q->recent[2] = q->recent[1];
        q->recent[1] = q->recent[0];
        q->recent[0] = seq;
    }
    if (!q->n)
        drop_ooo(s, c);
}

/* RCV.NXT moved: pieces it reached join. */
static void join_ooo(struct net_stack *s, struct net_tcp *c)
{
    struct tooo *q = c->ooo;
    if (!q)
        return;
    c->flags |= F_ACK_NOW;      /* a gap was filled, or is still open */
    uint32_t i = 0;
    for (; i < q->n && !after(q->r[i].a, c->rcv_nxt); i++)
        if (after(q->r[i].b, c->rcv_nxt)) {
            c->rx_len += q->r[i].b - c->rcv_nxt;
            c->rcv_nxt = q->r[i].b;
        }
    memmove(&q->r[0], &q->r[i], (q->n - i) * sizeof(q->r[0]));
    q->n -= i;
    if (!q->n)
        drop_ooo(s, c);
}

/* The text of a segment (seventh step), and whether the FIN behind it is
 * next in line. */
static int take_text(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, uint64_t now)
{
    uint32_t seq = g->seq, len = g->len;
    const uint8_t *d = g->data;
    int fin = (g->flags & TH_FIN) != 0;
    if (before(seq, c->rcv_nxt)) {
        uint32_t old = min32(c->rcv_nxt - seq, len);
        if (old) {
            c->flags |= F_DSACK | F_ACK_NOW;
            c->dsack_a = seq;
            c->dsack_b = seq + old;
        }
        seq += old;
        d += old;
        len -= old;
    }
    uint32_t room = after(c->rcv_adv, seq) ? c->rcv_adv - seq : 0;
    if (len > room) {           /* beyond any window we offered */
        len = room;
        fin = 0;
        c->flags |= F_ACK_NOW;
    }
    if (seq != c->rcv_nxt) {
        if (c->flags & F_RD_SHUT)
            c->flags |= F_ACK_NOW;
        else
            take_ooo(s, c, seq, d, len);
        return 0;               /* a FIN behind a gap comes again */
    }
    if (len) {
        uint32_t got = len;
        if (!(c->flags & F_RD_SHUT)) {
            got = tb_write(s, c, RX, c->rx_len, d, len);
            if (got < len && c->ooo) {
                /* What comes next goes before what comes later: the pieces
                 * behind the gap are given up (RFC 2018 8). */
                s->tcp.st.renege++;
                drop_ooo(s, c);
                tb_cut(s, c, RX, c->rx_len + got);
                got += tb_write(s, c, RX, c->rx_len + got, d + got, len - got);
            }
            c->rx_len += got;
        }
        if (got < len) {
            s->tcp.st.rx_no_memory++;
            fin = 0;
            c->flags |= F_ACK_NOW;
        }
        c->rcv_nxt += got;
        join_ooo(s, c);
        if (++c->ack_segs >= 2 || c->rcv_nxt - c->ack_sent >= 2u * c->mss) {
            c->flags |= F_ACK_NOW;
        } else if (!(c->flags & F_ACK_SOON)) {
            c->flags |= F_ACK_SOON;
            c->t_ack = now + NET_TCP_DELACK_MS;
            tcp_due(s, c->t_ack);
        }
        if (got)
            tcp_wake(c);
    }
    return fin;
}

/* ---- full blocks ---- */

/* An answer that a stranger could make us give again and again. */
static void challenge(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (tcp_challenge_ok(s, &c->ep, now))
        tcp_send_ack(s, c, now);
}

static void set_window(struct net_tcp *c, const struct tcp_in *g, uint8_t shift)
{
    c->wnd = g->wnd << shift;
    c->max_wnd = max32(c->max_wnd, c->wnd);
    c->wl1 = g->seq;
    c->wl2 = g->ack;
}

/* Our SYN is acknowledged. */
static void established(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    c->state = c->flags & F_FIN ? NET_TCP_FIN_WAIT_1 : NET_TCP_ESTABLISHED;
    c->una = c->fack = c->recover = c->rtt_seq = c->cwr_seq = c->iss + 1;
    c->backoff = c->retries = 0;
    c->tkind = T_NONE;
    c->t_at = c->rto_at = NET_NEVER;
    c->flags |= F_RTT_NEW;
    c->last_tx = c->stall = (uint32_t)now;
    tcp_set_mss(s, c);
    uint32_t iw = max32(min32(NET_TCP_IW * c->mss, 14600), 2u * c->mss);
    if (c->flags & F_SYN_RETX) {        /* RFC 5681 3.1, RFC 6298 5.7 */
        iw = c->mss;
        if (!(c->flags & F_RTT))
            c->rto = NET_TCP_RTO_SYN_MS;
    }
    cc_init(&c->x.cc, c->mss, iw, c->nxt);
    if (c->flags & F_KEEP) {
        c->t_misc = now + (uint64_t)c->keepidle_s * 1000;
        tcp_due(s, c->t_misc);
    }
    tcp_wake(c);
}

/* RFC 9293 3.10.7.3. */
static void syn_sent_in(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, uint64_t now)
{
    int ack = g->flags & TH_ACK;
    if (ack && g->ack != c->iss + 1) {
        tcp_reply_rst(s, g, now);
        return;
    }
    if (g->flags & TH_RST) {
        s->tcp.st.rx_rst += !!ack;
        if (ack)
            tcp_done(s, c, NET_ECONNREFUSED);
        return;
    }
    if (!(g->flags & TH_SYN))
        return;
    c->opts = g->opts;
    if (!(c->opts & C_WS))
        c->rcv_shift = 0;
    c->snd_shift = c->opts & C_WS ? g->wscale : 0;
    c->peer_mss = (uint16_t)max32(g->mss ? g->mss : 536, NET_TCP_MSS_MIN);
    c->ts_recent = g->tsval;
    c->ts_at = (uint32_t)(now / 1000);
    c->rcv_adv += g->seq + 1;   /* it was counted from 0 */
    c->rcv_nxt = c->ack_sent = g->seq + 1;
    set_window(c, g, 0);        /* a SYN's window is never scaled */
    c->last_rx = (uint32_t)now;
    if (!ack) {                 /* both of us began: simultaneous open */
        c->state = NET_TCP_SYN_RCVD;
        c->backoff = 0;
        c->tkind = T_NONE;
        c->rto_at = NET_NEVER;
        tcp_send_syn(s, c, now);
        tcp_arm(c, s, now, 1);
        return;
    }
    if ((g->flags & (TH_ECE | TH_CWR)) == TH_ECE && (c->flags & F_WANT_ECN) && !(c->flags & F_SYN_RETX))
        c->opts |= C_ECN;
    if (!(c->flags & F_SYN_RETX))
        tcp_rtt(c, tcp_usec(s, now) - c->syn_us, now);
    s->tcp.st.connects++;
    established(s, c, now);
    c->flags |= F_ACK_NOW;
    tcp_output(s, c, now);
}

static void rst_in(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, uint64_t now)
{
    /* RFC 5961 3.2: only the exact number is believed. */
    if (g->seq != c->rcv_nxt) {
        if (after(g->seq, c->rcv_nxt) && before(g->seq, c->rcv_adv))
            challenge(s, c, now);
        else
            s->tcp.st.out_of_window++;
        return;
    }
    s->tcp.st.rx_rst++;
    int over = c->state == NET_TCP_CLOSING || c->state == NET_TCP_LAST_ACK || c->state == NET_TCP_TIME_WAIT;
    if (!over)
        s->tcp.st.resets++;
    tcp_done(s, c, over ? 0 : c->state == NET_TCP_SYN_RCVD ? NET_ECONNREFUSED : NET_ECONNRESET);
}

/* First step: may its numbers be? Else answers and says no. */
static int in_window(struct net_stack *s, struct net_tcp *c, struct tcp_in *g, uint64_t now)
{
    uint32_t fin = !!(g->flags & TH_FIN), end = g->seq + g->len + fin;
    if (g->len + fin == 0) {
        /* One past the edge as well: a peer that probes our closed window
         * counts that byte already, and its ACKs must be heard (RFC 9293
         * A.2). */
        if (!before(g->seq, c->rcv_nxt) && !after(g->seq, c->rcv_adv + 1)) {
            if (after(g->seq, c->rcv_adv))
                g->seq = c->rcv_adv;
            return 1;
        }
    } else if (g->seq == c->rcv_nxt || (before(g->seq, c->rcv_adv) && after(end, c->rcv_nxt))) {
        return 1;
    }
    s->tcp.st.out_of_window++;
    if (g->len + fin == 0) {
        challenge(s, c, now);   /* two ends that disagree must not answer each other for ever */
        return 0;
    }
    if (g->len && !after(end, c->rcv_nxt)) {        /* all of it is old */
        c->flags |= F_DSACK;
        c->dsack_a = g->seq;
        c->dsack_b = g->seq + g->len;
    }
    if (c->state == NET_TCP_TIME_WAIT && fin && end == c->rcv_nxt)
        c->t_misc = now + 2 * NET_TCP_MSL_MS;
    tcp_send_ack(s, c, now);
    return 0;
}

/* The peer's FIN is next in line (eighth step). */
static void take_fin(struct net_stack *s, struct net_tcp *c)
{
    if (c->ooo) {               /* text behind its own end: a liar's */
        drop_ooo(s, c);
        tb_cut(s, c, RX, c->rx_len);
    }
    c->rcv_nxt++;
    if (before(c->rcv_adv, c->rcv_nxt))
        c->rcv_adv = c->rcv_nxt;
    c->flags = (c->flags | F_EOF | F_ACK_NOW) & ~(uint32_t)F_WOUND;
    c->state = c->state == NET_TCP_ESTABLISHED ? NET_TCP_CLOSE_WAIT
               : c->state == NET_TCP_FIN_WAIT_1 ? NET_TCP_CLOSING : NET_TCP_TIME_WAIT;
}

static void conn_in(struct net_stack *s, struct net_tcp *c, struct tcp_in *g, uint64_t now)
{
    if (c->state == NET_TCP_SYN_SENT) {
        syn_sent_in(s, c, g, now);
        return;
    }
    if (c->state == NET_TCP_SYN_RCVD && (g->flags & (TH_SYN | TH_ACK)) == (TH_SYN | TH_ACK)
        && g->seq + 1 == c->rcv_nxt) {
        g->flags &= (uint8_t)~TH_SYN;   /* the other SYN again, with the ACK we wait for (figure 8) */
        g->seq++;
    }
    if (g->flags & TH_RST) {
        rst_in(s, c, g, now);
        return;
    }
    if (g->flags & TH_SYN) {            /* RFC 5961 4.2, whatever its number */
        challenge(s, c, now);
        return;
    }
    uint32_t secs = (uint32_t)(now / 1000);
    if (c->opts & C_TS) {
        if (!(g->opts & C_TS)) {        /* RFC 7323 3.2 */
            s->tcp.st.no_timestamp++;
            return;
        }
        if (before(g->tsval, c->ts_recent) && secs - c->ts_at <= 24u * 86400) {     /* 5.3 R1, 5.5 */
            s->tcp.st.paws++;
            if (g->len || (g->flags & TH_FIN))
                tcp_send_ack(s, c, now);
            else
                challenge(s, c, now);
            return;
        }
    }
    if (!in_window(s, c, g, now) || !(g->flags & TH_ACK))
        return;
    if (c->state == NET_TCP_SYN_RCVD) {
        if (g->ack != c->iss + 1) {
            tcp_reply_rst(s, g, now);
            return;
        }
        s->tcp.st.connects++;
        established(s, c, now);
    }
    if (after(g->ack, c->nxt) || before(g->ack, c->una - c->max_wnd)) {     /* RFC 5961 5.2 */
        s->tcp.st.bad_ack++;
        challenge(s, c, now);
        return;
    }
    /* From here on its numbers fit in both directions. The timestamp is
     * taken only now, so that a guess cannot push PAWS ahead. */
    if ((c->opts & C_TS) && !after(g->seq, c->ack_sent)) {      /* R3 */
        c->ts_recent = g->tsval;
        c->ts_at = secs;
    }
    c->last_rx = (uint32_t)now;
    c->probes = 0;
    if (c->opts & C_ECN) {
        if (g->flags & TH_CWR)
            c->flags &= ~(uint32_t)F_ECE;
        if (g->ce && g->len)
            c->flags |= F_ECE | F_ACK_NOW;
    }
    if (!before(g->ack, c->una)) {
        uint32_t was = c->wnd;
        if (before(c->wl1, g->seq) || (c->wl1 == g->seq && !after(c->wl2, g->ack)))
            set_window(c, g, c->snd_shift);
        /* RFC 5681 2: the definition of a duplicate. */
        int dup = !g->len && !(g->flags & TH_FIN) && g->ack == c->una && c->seg_n && c->wnd == was;
        tcp_ack(s, c, g, dup, now);
        tcp_out_event(s, c);
    }
    if ((c->flags & F_FIN_SENT) && c->una == c->nxt) {
        if (c->state == NET_TCP_LAST_ACK) {
            tcp_done(s, c, 0);
            return;
        }
        if (c->state == NET_TCP_FIN_WAIT_1)
            c->state = NET_TCP_FIN_WAIT_2;
        else if (c->state == NET_TCP_CLOSING)
            c->state = NET_TCP_TIME_WAIT;
    }
    if (c->state == NET_TCP_ESTABLISHED || c->state == NET_TCP_FIN_WAIT_1 || c->state == NET_TCP_FIN_WAIT_2) {
        if ((c->flags & F_ORPHAN) && g->len && after(g->seq + g->len, c->rcv_nxt)) {
            /* Nobody will ever read it, and the peer should know (SHLD-3). */
            tcp_send_rst(s, c, now);
            tcp_done(s, c, 0);
            return;
        }
        if ((g->len || (g->flags & TH_FIN)) && take_text(s, c, g, now)) {
            take_fin(s, c);
            tcp_wake(c);
        }
    } else if (g->len) {
        c->flags |= F_ACK_NOW;          /* text after its FIN: ignored */
    }
    tcp_output(s, c, now);
    if (c->state == NET_TCP_TIME_WAIT || (c->state == NET_TCP_FIN_WAIT_2 && (c->flags & F_ORPHAN)))
        tcp_wind_down(s, c, now);
}

/* ---- handshakes: small blocks and cookies (RFC 4987 3.5 to 3.7) ---- */

/* When a listener has no room for another half-open connection, the answer
 * to a SYN is made without keeping anything: our sequence number says when
 * (5 bits, units of 64 s), which segment size (3 bits), and proves both with
 * 24 bits of a keyed hash. Window scale, SACK and ECN travel in the low bits
 * of our timestamp, if the peer uses them; without, there are none. */
static const uint16_t cookie_mss[8] = { NET_TCP_MSS_MIN, 536, 1024, 1220, 1360, 1440, 1460, 8960 };
#define COOKIE_MS 64000u

static uint32_t cookie(struct net_stack *s, const struct tcp_ep *e, uint32_t irs, uint32_t when, uint32_t mss)
{
    uint8_t m[21];
    put32(m, e->laddr);
    put32(m + 4, e->raddr);
    put16(m + 8, e->lport);
    put16(m + 10, e->rport);
    put32(m + 12, irs);
    put32(m + 16, when);
    m[20] = (uint8_t)mss;
    return (when & 31) << 27 | mss << 24 | (uint32_t)(net_siphash(s->tcp.key, m, sizeof(m)) & 0xffffff);
}

static int cookie_ok(struct net_stack *s, const struct tcp_ep *e, const struct tcp_in *g, uint64_t now)
{
    uint32_t v = g->ack - 1, t = (uint32_t)(now / COOKIE_MS), when = t - ((t - (v >> 27)) & 31);
    return t - when <= 1 && cookie(s, e, g->seq - 1, when, v >> 24 & 7) == v;
}

static struct tcp_ep endpoint(const struct tcp_in *g, const struct net_tcp *l, uint8_t kind)
{
    return (struct tcp_ep){ .laddr = g->dst, .raddr = g->src, .lport = g->dport, .rport = g->sport, .kind = kind,
                            .owner = l->ep.owner,
                            .ifindex = l->ep.ifindex, .ttl = l->ep.ttl };
}

static void syn_in(struct net_stack *s, struct net_tcp *l, const struct tcp_in *g, uint32_t above, uint64_t now)
{
    if (l->x.l.n >= l->x.l.backlog) {
        s->tcp.st.accept_full++;        /* silence: the peer asks again later */
        s->tcp.st.syn_dropped++;
        return;
    }
    struct tcp_mini on_stack, *m = l->x.l.syns < 2 * l->x.l.backlog ? tcp_mini_new(s, EP_SYN, l->ep.owner) : NULL;
    int keep = m != NULL;
    if (!keep) {
        m = &on_stack;
        memset(m, 0, sizeof(*m));
    }
    m->ep = endpoint(g, l, EP_SYN);
    m->rcv_nxt = g->seq + 1;
    m->ts_recent = g->tsval;
    m->ts_off = tcp_ts_off(s, &m->ep);
    m->mss = (uint16_t)max32(g->mss ? g->mss : 536, NET_TCP_MSS_MIN);
    m->flags = g->opts | ((g->flags & (TH_ECE | TH_CWR)) == (TH_ECE | TH_CWR) ? C_ECN : 0);
    if (g->opts & C_WS) {
        m->snd_shift = g->wscale;
        m->rcv_shift = tcp_shift(l->rcvbuf);
    }
    size_t left = TCP_CHUNK + (s->tcp.shared_max - s->tcp.shared);
    m->wnd = min32(min32(l->rcvbuf, 65535), left < 65535 ? (uint32_t)left : 65535);
    uint32_t ts = (uint32_t)now + m->ts_off;
    if (keep) {
        m->iss = tcp_isn(s, &m->ep, now);
        if (above && !after(m->iss, above))
            m->iss = above + 1; /* above all numbers the connection before it used (RFC 9293 3.6.1) */
        m->snd_nxt = m->iss + 1;
        m->listener = l;
        m->deadline = now + NET_TCP_RTO_INIT_MS;
        tcp_mini_add(s, m);
    } else {
        uint32_t i = 7;
        while (i && cookie_mss[i] > m->mss)
            i--;
        m->iss = cookie(s, &m->ep, g->seq, (uint32_t)(now / COOKIE_MS), i);
        if (m->flags & C_TS) {
            uint32_t t = (ts & ~63u) | (m->flags & C_WS ? m->snd_shift : 15u) | (m->flags & C_SACK ? 16u : 0)
                         | (m->flags & C_ECN ? 32u : 0);
            ts = after(t, ts) ? t - 64 : t;     /* never ahead of the clock: later ones must not go back */
        } else {
            m->flags = 0;
            m->rcv_shift = 0;
        }
        l->x.l.cookies_until = now + 2 * COOKIE_MS;
        s->tcp.st.cookies_sent++;
    }
    tcp_mini_synack(s, m, ts, now);
}

/* A handshake is complete: a full block for it, waiting to be accepted. */
static struct net_tcp *promote(struct net_stack *s, struct net_tcp *l, const struct tcp_mini *m,
                               const struct tcp_in *g, uint32_t rtt_us, uint64_t now)
{
    struct net_tcp *c;
    if (l->x.l.n >= l->x.l.backlog || tcp_new(s, l->ep.owner, OPEN_OUTSIDE, &c, now)) {
        s->tcp.st.accept_full++;
        return NULL;
    }
    c->ep = m->ep;
    c->ep.kind = EP_FULL;
    c->flags = (l->flags & (F_NODELAY | F_KEEP)) | F_ACCEPTED
               | (m->tries || (m->flags & C_AGAIN) ? F_SYN_RETX : 0);
    c->sndbuf = l->sndbuf;
    c->rcvbuf = l->rcvbuf;
    c->user_ms = l->user_ms;
    c->keepidle_s = l->keepidle_s;
    c->keepintvl_s = l->keepintvl_s;
    c->keepcnt = l->keepcnt;
    c->opts = m->flags & (uint8_t)~C_AGAIN;
    c->snd_shift = m->snd_shift;
    c->rcv_shift = m->rcv_shift;
    c->peer_mss = m->mss;
    c->iss = m->iss;
    c->nxt = m->iss + 1;
    c->rcv_nxt = c->ack_sent = m->rcv_nxt;
    c->rcv_adv = m->rcv_nxt + m->wnd;
    c->ts_recent = m->ts_recent;
    c->ts_at = (uint32_t)(now / 1000);
    c->ts_off = m->ts_off;
    c->last_rx = (uint32_t)now;
    if (rtt_us)
        tcp_rtt(c, rtt_us, now);
    set_window(c, g, c->snd_shift);
    established(s, c, now);
    c->listener = l;
    if (l->x.l.tail)
        l->x.l.tail->aq_next = c;
    else
        l->x.l.head = c;
    l->x.l.tail = c;
    l->x.l.n++;
    s->tcp.st.accepts++;
    tcp_wake(l);
    return c;
}

/* 1: the ACK completes a handshake we kept nothing of, or perhaps will when
 * the text before its own arrives: a RST would end an honest connection
 * whose first segment was lost. */
static int cookie_in(struct net_stack *s, struct net_tcp *l, struct tcp_in *g, uint64_t now)
{
    if (now >= l->x.l.cookies_until)
        return 0;
    struct tcp_mini m;
    memset(&m, 0, sizeof(m));
    m.ep = endpoint(g, l, EP_SYN);
    if (!cookie_ok(s, &m.ep, g, now))
        return g->len != 0;
    uint32_t v = g->ack - 1, i = v >> 24 & 7;
    m.iss = v;
    m.rcv_nxt = g->seq;
    m.mss = cookie_mss[i];
    m.wnd = TCP_CHUNK;          /* at least that was offered, and is ours to give */
    m.ts_off = tcp_ts_off(s, &m.ep);
    if (g->opts & C_TS) {
        uint32_t b = g->tsecr & 63;
        m.flags = C_TS | (b & 16 ? C_SACK : 0) | (b & 32 ? C_ECN : 0);
        if ((b & 15) < 15) {
            m.flags |= C_WS;
            m.snd_shift = b & 15;
            m.rcv_shift = tcp_shift(l->rcvbuf);
        }
        m.ts_recent = g->tsval;
    }
    struct net_tcp *c = promote(s, l, &m, g, 0, now);
    if (c) {
        s->tcp.st.cookies_ok++;
        tcp_hash(s, &c->ep);
        conn_in(s, c, g, now);
    }
    return 1;                   /* no room: silence, it will say more */
}

static void half_open_in(struct net_stack *s, struct tcp_mini *m, struct tcp_in *g, uint64_t now)
{
    if (g->flags & TH_RST) {
        if (g->seq == m->rcv_nxt) {
            s->tcp.st.rx_rst++;
            tcp_mini_free(s, m);        /* back to LISTEN */
        } else if (after(g->seq, m->rcv_nxt) && before(g->seq, m->rcv_nxt + m->wnd)
                   && tcp_challenge_ok(s, &m->ep, now)) {
            tcp_mini_ack(s, m, now);
        }
        return;
    }
    if (g->flags & TH_SYN) {
        if (!tcp_challenge_ok(s, &m->ep, now))
            return;
        if (g->seq + 1 == m->rcv_nxt && !(g->flags & TH_ACK)) {
            /* Ours was lost. The peer gets the time to answer this one, and
             * its answer measures nothing. */
            m->flags |= C_AGAIN;
            if (m->deadline < now + NET_TCP_RTO_INIT_MS)
                m->deadline = now + NET_TCP_RTO_INIT_MS;
            tcp_mini_synack(s, m, (uint32_t)now + m->ts_off, now);
        } else {
            tcp_mini_ack(s, m, now);
        }
        return;
    }
    if (!(g->flags & TH_ACK))
        return;
    if ((m->flags & C_TS) && (!(g->opts & C_TS) || before(g->tsval, m->ts_recent))) {
        s->tcp.st.paws++;
        return;
    }
    if (before(g->seq, m->rcv_nxt) || !before(g->seq, m->rcv_nxt + m->wnd)) {
        s->tcp.st.out_of_window++;
        if (tcp_challenge_ok(s, &m->ep, now))
            tcp_mini_ack(s, m, now);
        return;
    }
    if (g->ack != m->iss + 1) {
        /* A cookie answered its first SYN and there was room again for the
         * second: it may complete either. */
        struct net_tcp *l = m->listener;
        if (now < l->x.l.cookies_until && cookie_ok(s, &m->ep, g, now)) {
            tcp_mini_free(s, m);
            cookie_in(s, l, g, now);
            return;
        }
        s->tcp.st.bad_ack++;
        tcp_reply_rst(s, g, now);
        return;
    }
    uint64_t born = m->deadline - NET_TCP_RTO_INIT_MS;
    uint32_t rtt = m->tries || (m->flags & C_AGAIN) ? 0 : max32((uint32_t)(now - born) * 1000, 1);
    struct net_tcp *c = promote(s, m->listener, m, g, rtt, now);
    if (!c)
        return;                 /* it stays half open; our SYN-ACK goes out again */
    tcp_mini_free(s, m);
    tcp_hash(s, &c->ep);
    conn_in(s, c, g, now);
}

/* ---- the end: FIN-WAIT-2 without a program, and TIME-WAIT ---- */

static void ending_in(struct net_stack *s, struct tcp_mini *m, const struct tcp_in *g, uint64_t now)
{
    uint32_t fin = !!(g->flags & TH_FIN), end = g->seq + g->len + fin;
    if (g->flags & TH_RST) {
        if (g->seq == m->rcv_nxt)
            tcp_mini_free(s, m);
        return;
    }
    if ((m->flags & C_TS) && !(g->flags & TH_SYN) && !(g->opts & C_TS))
        return;
    if (!(g->flags & TH_ACK) || (g->flags & TH_SYN) || after(g->ack, m->snd_nxt)
        || ((m->flags & C_TS) && before(g->tsval, m->ts_recent))) {
        if (tcp_challenge_ok(s, &m->ep, now))
            tcp_mini_ack(s, m, now);
        return;
    }
    if (g->len && after(g->seq + g->len, m->rcv_nxt) && before(g->seq, m->rcv_nxt + m->wnd)) {
        if (m->ep.kind != EP_FIN2)
            return;             /* text after its FIN */
        struct tcp_in r = *g;   /* nobody will read it (SHLD-3) */
        r.ack = m->snd_nxt;
        tcp_reply_rst(s, &r, now);
        tcp_mini_free(s, m);
        return;
    }
    if (m->ep.kind == EP_FIN2 && fin && end - 1 == m->rcv_nxt) {        /* the text before it is old */
        m->rcv_nxt++;
        m->ep.kind = EP_TW;
        if (m->flags & C_TS)
            m->ts_recent = g->tsval;
    } else if (!fin || end != m->rcv_nxt) {
        if ((g->len || before(g->seq, m->rcv_nxt)) && tcp_challenge_ok(s, &m->ep, now))
            tcp_mini_ack(s, m, now);
        return;
    }
    tcp_mini_restart(s, m, now);        /* its FIN, perhaps again */
    tcp_mini_ack(s, m, now);
}

/* May this SYN follow a connection in TIME-WAIT (RFC 6191 2)? last is one
 * past its FIN. */
static int may_follow(const struct tcp_in *g, int had_ts, uint32_t ts_recent, uint32_t last)
{
    if (!(g->opts & C_TS))
        return !before(g->seq, last);
    return !had_ts || after(g->tsval, ts_recent) || (g->tsval == ts_recent && !before(g->seq, last));
}

void tcp_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now)
{
    struct tcp_in g;
    s->tcp.st.rx++;
    if (in->bcast || in->l2bcast || !ip_is_host(in->src) || !parse(s, b, in, &g)) {     /* MUST-57 */
        pb_free(b);
        return;
    }
    struct tcp_ep *e = tcp_find(s, g.dst, g.dport, g.src, g.sport);
    if (e && e->ifindex && e->ifindex != g.ifindex && g.ifindex != NET_LOOPBACK)
        goto out;
    struct net_tcp *l = NULL, *c = e && e->kind == EP_FULL ? (struct net_tcp *)e : NULL;
    uint32_t above = 0;
    if (!e || (g.flags & (TH_SYN | TH_ACK | TH_RST)) == TH_SYN)
        l = tcp_listener(s, g.dst, g.dport, g.ifindex);
    if (e && l && (e->kind == EP_TW || (c && c->state == NET_TCP_TIME_WAIT))) {
        struct tcp_mini *m = (struct tcp_mini *)e;
        if (c ? may_follow(&g, c->opts & C_TS, c->ts_recent, c->rcv_nxt)
              : may_follow(&g, m->flags & C_TS, m->ts_recent, m->rcv_nxt)) {
            s->tcp.st.tw_reused++;
            above = c ? c->nxt : m->snd_nxt;
            above += !above;            /* 0 says none */
            if (c)
                tcp_done(s, c, 0);
            else
                tcp_mini_free(s, m);
            e = NULL;
        }
    }
    if (e && e->kind == EP_FULL) {
        conn_in(s, c, &g, now);
    } else if (e && e->kind == EP_SYN) {
        half_open_in(s, (struct tcp_mini *)e, &g, now);
    } else if (e) {
        ending_in(s, (struct tcp_mini *)e, &g, now);
    } else if (l && (g.flags & (TH_SYN | TH_ACK | TH_RST)) == TH_SYN) {
        syn_in(s, l, &g, above, now);
    } else if (!(g.flags & TH_RST) && !(l && (g.flags & (TH_SYN | TH_ACK)) == TH_ACK && cookie_in(s, l, &g, now))) {
        s->tcp.st.no_port += !l;
        if (!l || (g.flags & TH_ACK))   /* a listener ignores what is neither SYN nor ACK */
            tcp_reply_rst(s, &g, now);
    }
out:
    pb_free(b);
}
