/* A fuzzer for TCP (N2a): segments made from what the connections really
 * expect and then bent, at a listener, half-open, established and closing
 * connections, mixed with what programs do, ICMP errors, time and failing
 * memory. After every step the inside is checked, and the promises: one
 * segment causes a bounded number of frames, a RST without the exact number
 * ends nothing, memory stays within the budget.
 *   fuzz_tcp [segments] [seed]      200000 segments by default
 * Our own code. */
#include "tcp_rig.h"

static struct rig R;
static uint64_t rng;
static uint32_t rnd(uint32_t n) { return (uint32_t)(t_next(&rng) % n); }

#define CONNS 14
static struct net_tcp *conn[CONNS], *lis[2];
static uint64_t sent_segments, accepted, connected, ended;
static int most;

/* The frame arrives, if there is memory for it. */
static void in(const void *f, size_t n)
{
    struct pbuf *b = pb_alloc(net_pool(R.s), 0, (uint32_t)n, 0);
    if (!b)
        return;
    memcpy(b->data, f, n);
    net_input(R.s, R.ifi, b, R.now);
}

/* A number near one that matters. */
static uint32_t near(uint32_t v, uint32_t edge)
{
    switch (rnd(12)) {
    case 0: return v + 1;
    case 1: return v - 1;
    case 2: return v + rnd(3000);
    case 3: return v - rnd(3000);
    case 4: return edge;
    case 5: return edge + 1;
    case 6: return edge - rnd(100);
    case 7: return v + 0x7fffffffu + rnd(3);
    case 8: return (uint32_t)t_next(&rng);
    default: return v;
    }
}

struct target {
    uint32_t src;
    uint16_t sport, dport;
    uint32_t seq, edge, una, nxt, tsval, tsecr;
    int ts, state;
    struct net_tcp *c;
};

static struct target of_ep(struct tcp_ep *e);
static struct target pick(void)
{
    struct target g = { .src = PEER + rnd(2), .sport = (uint16_t)(1 + rnd(12)), .dport = rnd(4) ? 80 : 81,
                        .seq = rnd(5) * 1000, .ts = (int)rnd(2) };
    struct tcp_ep *e = NULL;
    uint32_t n = rnd(60);
    if (n < 45)                 /* one of those there are */
        for (int tries = 0; tries < 40 && !e; tries++)
            e = R.s->tcp.hash[rnd(TCP_HASH)];
    if (!e)
        for (int i = 0; n < 45 && i < TCP_HASH && !e; i++)
            e = R.s->tcp.hash[i];
    return e ? of_ep(e) : g;
}

static struct target of_ep(struct tcp_ep *e)
{
    struct target g = { 0 };
    g.src = e->raddr;
    g.sport = e->rport;
    g.dport = e->lport;
    if (e->kind == EP_FULL) {
        struct net_tcp *c = (struct net_tcp *)e;
        g.c = c;
        g.state = c->state;
        g.seq = c->rcv_nxt;
        g.edge = c->rcv_adv;
        g.una = c->una;
        g.nxt = c->nxt;
        g.ts = !!(c->opts & C_TS);
        g.tsval = c->ts_recent;
        g.tsecr = (uint32_t)R.now + c->ts_off;
    } else {
        struct tcp_mini *m = (struct tcp_mini *)e;
        g.seq = m->rcv_nxt;
        g.edge = m->rcv_nxt + m->wnd;
        g.una = m->iss;
        g.nxt = m->snd_nxt;
        g.ts = !!(m->flags & C_TS);
        g.tsval = m->ts_recent;
        g.tsecr = (uint32_t)R.now + m->ts_off;
    }
    return g;
}

static size_t bent_options(uint8_t *o, const struct target *t, unsigned flags)
{
    size_t n = 0;
    if (flags & SYN) {
        if (rnd(4)) {
            o[n++] = 2;
            o[n++] = 4;
            w16(o + n, rnd(3) ? 1460 : rnd(65536));
            n += 2;
        }
        if (rnd(2)) {
            memcpy(o + n, "\1\3\3", 3);
            o[n + 3] = (uint8_t)rnd(20);
            n += 4;
        }
        if (rnd(2)) {
            memcpy(o + n, "\1\1\4\2", 4);
            n += 4;
        }
    }
    if (rnd(30) ? t->ts || ((flags & SYN) && rnd(2)) : rnd(2)) {
        memcpy(o + n, "\1\1\x08\x0a", 4);
        w32(o + n + 4, rnd(10) ? t->tsval + rnd(3) : near(t->tsval, 0));
        w32(o + n + 8, rnd(10) ? t->tsecr - rnd(300) : near(t->tsecr, 0));
        n += 12;
    }
    if (rnd(4) == 0 && n <= 28) {
        uint32_t k = 1 + rnd((uint32_t)(40 - n - 4) / 8);
        memcpy(o + n, "\1\1\5", 3);
        o[n + 3] = (uint8_t)(2 + 8 * k);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t a = t->una + rnd(20) * 1448, b = a + (1 + rnd(4)) * 1448;
            if (rnd(4) == 0)
                a = near(t->una, t->nxt);
            if (rnd(4) == 0)
                b = near(t->nxt, t->una);
            w32(o + n + 4 + 8 * i, a);
            w32(o + n + 8 + 8 * i, b);
        }
        n += 4 + 8 * k;
    }
    if (rnd(40) == 0)
        for (n = 4 * rnd(11); n && rnd(3); )
            o[rnd((uint32_t)n)] = (uint8_t)rnd(256);
    return n;
}

/* A TCP message as one datagram of up to 64 KiB, or in fragments. */
static uint8_t frame[66000];
static void deliver(uint32_t src, const uint8_t *s, size_t len, int whole, int ce)
{
    unsigned id = rnd(65536);
    size_t each = whole ? 65535 - 20 : 8 * (1 + rnd(185));
    if (len / each > 100)
        each = 1480;
    for (size_t at = 0; at < len || !at; at += each) {
        size_t part = len - at < each ? len - at : each;
        b_eth(frame, MAC_OUR, MAC_PEER, 0x0800);
        size_t n = 14 + b_ip(frame + 14, src, OUR, 6, s + at, part, id, (unsigned)(at / 8) | (at + part < len ? 0x2000 : 0));
        if (ce) {
            frame[15] |= 3;
            b_ip_fix(frame + 14);
        }
        while (n < 60)
            frame[n++] = 0;
        if (rnd(400))
            in(frame, n);
        if (!len)
            break;
    }
}

/* Single bytes with gaps between them, near the start of the window or all
 * over it: what fills the list of pieces and spreads the buffer. */
static void comb(void)
{
    struct target t = pick();
    if (!t.c || t.state != NET_TCP_ESTABLISHED || (int32_t)(t.edge - t.seq) < 200)
        return;
    uint32_t room = t.edge - t.seq, step = rnd(2) ? 2 + rnd(6) : 2 + rnd(room / 40 + 1), at = t.seq + 1 + rnd(room / 2);
    struct target g = t;
    for (uint32_t i = 2 + rnd(75); i && (int32_t)(t.edge - at) > 0; i--, at += step) {
        uint8_t s[80], o[40], d = 1;
        size_t k = g.ts ? 12 : 0;
        memcpy(o, "\1\1\x08\x0a", 4);
        w32(o + 4, g.tsval);
        w32(o + 8, g.tsecr);
        deliver(g.src, s, b_tcp(s, g.src, OUR, g.sport, g.dport, at, g.nxt, ACK, 65535, o, k, &d, 1), 1, 0);
        sent_segments++;
    }
}

/* The other side of a handshake is honest now and then: it answers the
 * SYN-ACKs that the stack just sent, kept or made of nothing (cookies). */
static void answer(void)
{
    int n = R.ntx < TX_KEEP ? R.ntx : TX_KEEP;
    for (int i = 0; i < n; i++) {
        const uint8_t *ip = R.tx[i].f + 14, *h = ip + 20;
        if (r16(R.tx[i].f + 12) != 0x0800 || ip[9] != 6 || (h[13] & 0x3f) != (SYN | ACK))
            continue;
        uint32_t src = r32(ip + 16), seq = r32(h + 4), ack = r32(h + 8);
        unsigned sport = r16(h + 2), dport = r16(h);
        uint8_t s[80], o[40];
        size_t k = 0;
        for (unsigned at = 20, hl = (unsigned)(h[12] >> 4) * 4; at + 9 < hl; at += h[at] < 2 ? 1 : h[at + 1])
            if (h[at] == 8 && !k) {
                memcpy(o, "\1\1\x08\x0a", 4);
                w32(o + 4, r32(h + at + 6));
                w32(o + 8, r32(h + at + 2));
                k = 12;
            }
        deliver(src, s, b_tcp(s, src, OUR, sport, dport, ack, seq + 1, ACK, 60000, o, k, NULL, 0), 1, 0);
        sent_segments++;
        break;
    }
}

/* An honest end: the peer acknowledges all there is and sends its FIN. */
static void finish(struct target t)
{
    if (!t.sport || (t.c && (t.state < NET_TCP_ESTABLISHED || t.c->ooo)))
        return;
    uint8_t s[80], o[40];
    memcpy(o, "\1\1\x08\x0a", 4);
    w32(o + 4, t.tsval);
    w32(o + 8, t.tsecr);
    deliver(t.src, s, b_tcp(s, t.src, OUR, t.sport, t.dport, t.seq, t.nxt, ACK | FIN, 60000, o, t.ts ? 12 : 0, NULL, 0), 1, 0);
    sent_segments++;
}

static int alive(const struct net_tcp *c)
{
    for (struct net_tcp *q = R.s->tcp.all; q; q = q->all_next)
        if (q == c)
            return 1;
    return 0;
}

/* A connection with pieces behind a gap, if there is one: 1. */
static int with_pieces(struct target *t)
{
    struct net_tcp *c = R.s->tcp.all;
    for (uint32_t skip = rnd(8); c; c = c->all_next)
        if (c->ooo && c->state == NET_TCP_ESTABLISHED && !skip--)
            break;
    if (!c)
        return 0;
    *t = (struct target){ .src = c->ep.raddr, .sport = c->ep.rport, .dport = c->ep.lport, .c = c, .state = c->state,
                          .seq = c->rcv_nxt, .edge = c->rcv_adv, .una = c->una, .nxt = c->nxt, .ts = !!(c->opts & C_TS),
                          .tsval = c->ts_recent, .tsecr = (uint32_t)R.now + c->ts_off };
    return 1;
}

static void segment(void)
{
    static const uint8_t usual[] = { ACK, ACK, ACK, ACK, ACK | PSH, ACK | PSH, ACK | FIN, SYN, SYN, SYN | ACK, RST,
                                     RST | ACK, ACK | ECE, ACK | CWR, SYN | ECE | CWR, 0, FIN };
    static uint8_t s[65600], d[65500], o[40];
    struct target t = pick();
    unsigned flags = rnd(20) ? usual[rnd(sizeof(usual))] : rnd(256);
    if (t.state == NET_TCP_SYN_SENT && rnd(2))
        flags = SYN | ACK;
    uint32_t seq = near(t.seq, t.edge), ack = rnd(3) ? t.nxt : near(rnd(2) ? t.una : t.nxt, t.una + rnd(5) * 1448);
    int large = rnd(12) == 0;           /* a jumbo or fragmented one, up to the 64 KiB of IP */
    size_t n = large ? rnd(4) ? rnd(16000) : rnd(65536) : rnd(2) ? 0 : rnd(4) ? rnd(1449) : rnd(4), k = bent_options(o, &t, flags);
    if (large && rnd(4) && with_pieces(&t)) {
        k = bent_options(o, &t, ACK);           /* ... that begins between two pieces */
        uint32_t i = rnd(t.c->ooo->n);
        seq = t.c->ooo->r[i].b + 1 + rnd(50);
        flags = ACK;
        ack = t.nxt;
    } else if (rnd(3) == 0)
        ack = t.una + rnd(t.nxt - t.una + 1);
    size_t len = b_tcp(s, t.src, OUR, t.sport, t.dport, seq, ack, flags, rnd(4) ? 65535 >> rnd(16) : 0, o, k, d,
                       n + k + 20 > 65515 ? 65515 - k - 20 : n);
    int bent = rnd(25) == 0;
    if (bent) {                 /* any bit, and the checksum made right again */
        for (uint32_t i = 1 + rnd(4); i; i--)
            s[rnd((uint32_t)(rnd(2) ? len : 20))] ^= (uint8_t)(1 << rnd(8));
        w16(s + 16, 0);
        w16(s + 16, t_cksum(s, len, (t.src >> 16) + (t.src & 0xffff) + (OUR >> 16) + (OUR & 0xffff) + 6 + (uint32_t)len));
    }
    size_t cut = rnd(50) ? len : rnd((uint32_t)len + 1);
    R.ntx = 0;
    deliver(t.src, s, cut, rnd(4) != 0, rnd(20) == 0);
    sent_segments++;
    most = R.ntx > most ? R.ntx : most;
    CHECK(R.ntx <= NET_TCP_BURST + 4);
    if (t.c && !bent && cut == len && (flags & RST) && seq != t.seq && t.state >= NET_TCP_SYN_RCVD) {
        CHECK(alive(t.c) && t.c->state == t.state);
    }
}

static void icmp(void)
{
    uint8_t q[60], m[80], f[160];
    struct target t = pick();
    b_tcp(q + 20, OUR, t.src, t.dport, t.sport, rnd(2) ? t.una : near(t.una, t.nxt), 0, ACK, 0, NULL, 0, NULL, 0);
    b_ip(q, OUR, t.src, 6, memcpy(m, q + 20, 20), 20, 1, 0);
    w16(q + 2, rnd(2) ? 1500 : rnd(65536));
    b_ip_fix(q);
    size_t n = b_icmp(m, rnd(5) ? 3 : 11 + rnd(2), rnd(3) ? 4 : rnd(16), rnd(4) ? rnd(1600) : rnd(65536), q, 20 + (rnd(5) ? 20 : rnd(21)));
    in(f, b_frame_ip(f, rnd(2) ? t.src : PEER, OUR, 1, m, n, 1, 0));
}

/* All is read before the close, so that it ends with FINs, and the peer does
 * its part at once. */
static void part_well(struct net_tcp *c)
{
    static uint8_t buf[70000];
    struct tcp_ep e = c->ep, *left;
    while (net_tcp_recv(R.s, c, buf, sizeof(buf), 0, R.now) > 0)
        ;
    net_tcp_close(R.s, c, R.now);
    for (int k = 0; k < 8 && (left = tcp_find(R.s, e.laddr, e.lport, e.raddr, e.rport)) && left->kind != EP_TW; k++)
        finish(of_ep(left));
}

/* An honest visitor from the first word to the last. */
static void visit(void)
{
    uint8_t s[80];
    unsigned port = 100 + rnd(400);
    R.ntx = 0;
    deliver(PEER, s, b_tcp(s, PEER, OUR, port, 80 + rnd(2), rnd(1u << 30), 0, SYN, 60000, NULL, 0, NULL, 0), 1, 0);
    answer();
    sent_segments++;
    struct net_tcp *c;
    for (int i = 0; i < 2; i++)
        if (net_tcp_accept(R.s, lis[i], &c) == NET_OK) {
            accepted++;
            part_well(c);
        }
}

static void program(void)
{
    static uint8_t buf[70000];
    struct net_stack *s = R.s;
    uint32_t i = rnd(CONNS);
    struct net_tcp *c = conn[i];
    if (!c) {
        if (rnd(3)) {
            if (net_tcp_accept(s, lis[rnd(2)], &conn[i]) == NET_OK)
                accepted++;
            return;
        }
        if (net_tcp_open(s, rnd(4) ? 1 + rnd(3) : NET_TCP_NO_OWNER, &c, R.now))
            return;
        struct net_addr to = net_addr4(PEER + rnd(2));
        if (rnd(3) == 0)
            net_tcp_set(s, c, NET_TCP_ECN, 1, R.now);
        if (net_tcp_connect(s, c, &to, (uint16_t)(1 + rnd(12)), R.now) != NET_EINPROGRESS) {
            net_tcp_close(s, c, R.now);
            return;
        }
        connected++;
        conn[i] = c;
        return;
    }
    switch (rnd(24)) {
    default: net_tcp_send(s, c, buf, rnd(3) ? rnd(3000) : rnd(sizeof(buf)), (int)rnd(8) == 0, R.now); break;
    case 5: case 6: case 7: case 8: case 9: case 10: net_tcp_recv(s, c, buf, rnd(sizeof(buf)), rnd(10) == 0, R.now); break;
    case 11: net_tcp_shutdown(s, c, 1 + (int)rnd(3), R.now); break;
    case 12: case 13: {
        int nice = rnd(2) && c->state >= NET_TCP_ESTABLISHED;
        conn[i] = NULL;
        ended++;
        if (nice)
            part_well(c);
        else
            net_tcp_close(s, c, R.now);
        break;
    }
    case 14: net_tcp_abort(s, c, R.now); break;
    case 15: net_tcp_set(s, c, 1 + (int)rnd(12), rnd(2) ? rnd(3) : rnd(100000), R.now); break;
    case 16: net_tcp_events(s, c); break;
    case 17: {
        /* Something happens between get and put. */
        struct net_span v[3], w[3];
        long a = net_tcp_send_get(s, c, rnd(20000), v, 1 + (int)rnd(3), (int)rnd(2)), b = net_tcp_recv_get(s, c, rnd(20000), w, 1 + (int)rnd(3));
        for (int k = 0; k < 3; k++) {
            segment();
            tcp_check(s);
        }
        if (a > 0) {
            memset(v[0].p, 1, v[0].n);
            net_tcp_send_put(s, c, rnd((uint32_t)a + 1), 0, R.now);
        }
        if (b > 0) {
            buf[0] ^= w[0].p[w[0].n - 1];
            net_tcp_recv_put(s, c, rnd((uint32_t)b + 1), R.now);
        }
        break;
    }
    }
}

static void run(uint64_t want, uint64_t seed, size_t limit, uint32_t conns, uint32_t small, int talk)
{
    struct net_config cfg = { .tcp_limit = limit, .tcp_owner_conns = conns, .tcp_owner_small = small };
    rng = seed;
    rig_cfg = &cfg;
    sent_segments = accepted = connected = ended = 0;
    most = 0;
    memset(conn, 0, sizeof(conn));
    rig_init(&R);
    R.e.rng = seed + 99;
    for (int i = 0; i < 2; i++) {
        CHECK(net_tcp_open(R.s, 1 + (uint32_t)i, &lis[i], R.now) == NET_OK);
        net_tcp_bind(R.s, lis[i], NULL, (uint16_t)(80 + i));
        net_tcp_listen(R.s, lis[i], i ? 2 : 16);
        net_tcp_set(R.s, lis[i], NET_TCP_RCVBUF, i ? 9000 : NET_TCP_BUF_MAX, R.now);
    }
    rig_peer(&R, PEER, MAC_PEER);
    rig_peer(&R, PEER + 1, MAC_PEER);
    size_t shared_max = R.s->tcp.shared_max;
    uint32_t squeezed = 0;
    while (sent_segments < want && check_failures < 10) {
        /* For a while others hold nearly all that is shared. */
        if (squeezed && !--squeezed)
            R.s->tcp.shared_max = shared_max;
        if (!squeezed && rnd(150) == 0) {
            size_t to = R.s->tcp.shared + rnd(9000);
            R.s->tcp.shared_max = to < shared_max ? to : shared_max;
            squeezed = 5 + rnd(60);
            if (rnd(2))
                comb();
        }
        uint32_t what = rnd(100);
        if (what < 70) {
            segment();
            if (rnd(3) == 0)
                answer();
        } else if (what < 71)
            finish(pick());
        else if (what < 72)
            visit();
        else if (what < 92)
            program();
        else if (what < 94)
            icmp();
        else if (what < 95)
            comb();
        else if (what < 99)
            R.now += rnd(20) ? rnd(60) : rnd(20) ? rnd(3000) : rnd(100000);
        else if (rnd(4) == 0) {
            R.e.fail_after = (int)rnd(5);
            R.e.fail_for = 1 + (int)rnd(6);
        }
        R.s->arp[0].expire = R.s->arp[1].expire = R.now + 1000000;
        net_tick(R.s, R.now);
        tcp_check(R.s);
    }
    R.s->tcp.shared_max = shared_max;
    struct net_tcp_stats st;
    net_tcp_stats_get(R.s, &st);
    printf("%llu segments, seed %llu, %zu KiB: %llu accepted, %llu connects, %llu closed; at most %d frames for one\n",
           (unsigned long long)sent_segments, (unsigned long long)seed, limit / 1024, (unsigned long long)accepted,
           (unsigned long long)connected, (unsigned long long)ended, most);
#define X(n) printf(#n " %llu, ", (unsigned long long)st.n);
    if (talk) {
        NET_TCP_STATS(X)
        printf("\n");
    }
#undef X
    /* The fuzzer must have been where it matters. */
    if (want >= 30000)
        CHECK(accepted > 100 && st.connects > 100 && st.rto > 20 && st.tlp && st.paws > 100
              && st.probes && st.challenge > 100 && st.resets && st.pmtu_lower && st.ecn_reduced && st.cookies_sent
              && st.tx_no_memory && st.tw_reused
              && (limit >= NET_TCP_DEFAULT ? st.fast_recovery : st.cookies_ok && st.tw_evicted && st.orphans_evicted));
    R.e.fail_after = -1;
    for (int i = 0; i < CONNS; i++)
        net_tcp_close(R.s, conn[i], R.now);
    for (int i = 0; i < 2; i++)
        net_tcp_close(R.s, lis[i], R.now);
    for (int i = 0; i < 2000; i++) {
        R.now += 500;
        net_tick(R.s, R.now);
    }
    tcp_check(R.s);
    CHECK(!R.s->tcp.conns && !R.s->tcp.syns && !R.s->tcp.tws && !R.s->tcp.used);
    rig_done(&R);
}

int main(int argc, char **argv)
{
    uint64_t want = argc > 1 ? strtoull(argv[1], NULL, 10) : 200000, seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    run(want / 2, seed, NET_TCP_DEFAULT, 0, 0, argc > 1);
    /* Where memory is short all the time, and every owner at its limits. */
    run(want - want / 2, seed, NET_TCP_MIN + 64 * 1024, 5, 2, argc > 1);
    CHECK_DONE("fuzz_tcp");
}
