/* What the independent review of N2a found, each as a test that failed on
 * the code it was found in. Our own code. */
#include "tcp_rig.h"

static struct trig T;
#define S (T.r.s)
#define NOW (T.r.now)

/* One segment, larger than a frame: it comes in fragments. ecn: of each. */
static void in_fragments(uint32_t seq, uint32_t n, unsigned flags, const uint8_t *ecn)
{
    static uint8_t s[66000], d[65000], f[1700];
    static unsigned id = 100;
    uint8_t o[40];
    size_t k = t_opts(&T, ACK, o), len = b_tcp(s, PEER, OUR, T.pport, T.port, seq, T.rcv, flags, T.wnd, o, k, d, n);
    id++;
    for (size_t at = 0, i = 0; at < len; at += 1480, i++) {
        size_t part = len - at < 1480 ? len - at : 1480;
        size_t fl = b_frame_ip(f, PEER, OUR, 6, s + at, part, id, (unsigned)(at / 8) | (at + part < len ? 0x2000 : 0));
        if (ecn) {
            f[15] = ecn[i];
            b_ip_fix(f + 14);
        }
        rig_in(&T.r, f, fl);
        tcp_check(S);
    }
}

/* 1. The list of pieces was full, a segment touched one of them but only its
 * front, which touched none, could be stored: piece 62 of 61. */
static void full_list(void)
{
    enum { SITES = 25 };
    static uint8_t d[8];
    t_init(&T);
    T.ws = 7;
    t_accept(&T);
    uint32_t base = T.snd;
    for (uint32_t i = 0; i <= SITES; i++)       /* in every other chunk, far apart */
        t_send(&T, ACK, base + 2 * i * TCP_CHUNK + 100, T.rcv, d, 1);
    for (uint32_t i = 0; T.c->ooo->n < NET_TCP_RANGES; i++)
        t_send(&T, ACK, base + 2 * SITES * TCP_CHUNK + 200 + 2 * i, T.rcv, d, 1);
    size_t max = S->tcp.shared_max;
    S->tcp.shared_max = S->tcp.shared;          /* others have the rest */
    uint32_t newest = T.c->ooo->recent[0];
    for (uint32_t i = 0; i < SITES; i++) {
        T.r.ntx = T.seen = 0;
        in_fragments(base + 2 * i * TCP_CHUNK + 102, 8200, ACK, NULL);
        CHECK(T.c->ooo && T.c->ooo->n == NET_TCP_RANGES);
        CHECK(T.c->ooo->recent[0] == newest);   /* what is not kept is not told either */
    }
    CHECK(t_stats(&T).ooo_dropped >= SITES);
    S->tcp.shared_max = max;
    /* What merges still goes in. */
    t_send(&T, ACK, base + 101, T.rcv, d, 1);
    CHECK(T.c->ooo->n == NET_TCP_RANGES && T.c->ooo->r[0].b == base + 102);
    t_done(&T);
}

/* 2. No way to the peer and nothing on its way: nobody asked how long it had
 * been already. */
static void no_way(void)
{
    struct net_tcp_usage u;
    for (int how = 0; how < 8; how++) {
        t_init(&T);
        t_accept(&T);
        if (how & 1)
            CHECK(net_addr_del(S, T.r.ifi, OUR) == NET_OK);
        else
            CHECK(net_if_set_up(S, T.r.ifi, 0, NOW) == NET_OK);
        t_wait(&T, 3600000);                    /* idle for an hour: that is no waiting */
        if (how & 2)
            CHECK(t_write(&T, 100) == 100);
        if (how & 4) {                          /* open, with text to send */
            CHECK(t_write(&T, 100) == 100);
            t_wait(&T, NET_TCP_USER_MS - 1);
            CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
            t_wait(&T, 1);
            CHECK(t_state(&T) == NET_TCP_CLOSED);
            int e = net_tcp_error(S, T.c);
            CHECK(e == (how & 1 ? NET_EADDRNOTAVAIL : NET_ENETUNREACH) || e == NET_EADDRNOTAVAIL);
        } else {
            net_tcp_close(S, T.c, NOW);
            T.c = NULL;
            t_wait(&T, NET_TCP_ORPHAN_MS - 1);
            net_tcp_usage_get(S, &u);
            CHECK(u.conns == 2);
            t_wait(&T, 1);
            net_tcp_usage_get(S, &u);
            CHECK(u.conns == 1);
        }
        t_done(&T);
    }
}

/* Its patience may be shorter than the first look. */
static void little_patience(void)
{
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_USER_TIMEOUT, 500, NOW);
    CHECK(net_if_set_up(S, T.r.ifi, 0, NOW) == NET_OK);
    t_write(&T, 10);
    t_wait(&T, 499);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_wait(&T, 1);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
}

/* 3. Whoever sleeps is told. */
static void wakeups(void)
{
    t_init(&T);
    T.wnd = 0;
    t_accept(&T);
    t_write(&T, 1900000);
    CHECK(!(net_tcp_events(S, T.c) & NET_TCP_OUT));
    T.notes = 0;
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);     /* a writer waits: it can't write any more */
    CHECK(T.notes == 1 && (net_tcp_events(S, T.c) & NET_TCP_OUT));
    t_done(&T);

    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK | FIN, T.snd++, T.rcv, NULL, 0);
    CHECK(!(net_tcp_events(S, T.c) & NET_TCP_HUP));
    T.notes = 0;
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    CHECK(T.notes == 1 && (net_tcp_events(S, T.c) & NET_TCP_HUP));
    t_done(&T);

    t_init(&T);
    t_listen(&T, 4);
    net_tcp_notify(S, T.l, t_note, &T);
    struct net_tcp *q;
    CHECK(net_tcp_accept(S, T.l, &q) == NET_EAGAIN);
    net_tcp_abort(S, T.l, NOW);                         /* somebody waits in accept */
    CHECK(T.notes == 1 && net_tcp_events(S, T.l) == (NET_TCP_IN | NET_TCP_OUT | NET_TCP_HUP));
    CHECK(net_tcp_accept(S, T.l, &q) == NET_EINVAL);
    CHECK(net_tcp_listen(S, T.l, 4) == NET_OK && net_tcp_events(S, T.l) == 0);
    t_done(&T);

    t_init(&T);
    T.wnd = 0;
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_SNDBUF, 5000, NOW);
    CHECK(t_write(&T, 9000) == 5000 && t_write(&T, 1) == NET_EAGAIN);
    T.notes = 0;
    net_tcp_set(S, T.c, NET_TCP_SNDBUF, 100000, NOW);
    CHECK(T.notes == 1 && (net_tcp_events(S, T.c) & NET_TCP_OUT) && t_write(&T, 1) == 1);
    t_done(&T);

    /* The peer sleeps, too: more room to receive is told to it. */
    static uint8_t d[1448];
    t_init(&T);
    t_listen(&T, 4);
    net_tcp_set(S, T.l, NET_TCP_RCVBUF, NET_TCP_BUF_MIN, NOW);
    t_accept(&T);
    for (int i = 0; i < 3; i++, T.snd = T.c->rcv_nxt)
        t_send(&T, ACK, T.snd, T.rcv, d, 1448);
    CHECK(t_info(&T).rcv_wnd == 0);
    T.seen = T.r.ntx;
    net_tcp_set(S, T.c, NET_TCP_RCVBUF, 50000, NOW);
    CHECK(t_left(&T) == 1 && t_next_seg(&T).wnd > 40000);
    /* Nobody asks for room any more once the peer has finished. */
    t_send(&T, ACK | FIN, T.snd, T.rcv, NULL, 0);
    T.seen = T.r.ntx;
    static uint8_t in[8000];
    CHECK(net_tcp_recv(S, T.c, in, sizeof(in), 0, NOW) == 4064);
    net_tcp_set(S, T.c, NET_TCP_RCVBUF, 90000, NOW);
    NONE(&T);
    t_done(&T);
}

/* 4. OUT means that send takes something. */
static void out_is_true(void)
{
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_NODELAY, 1, NOW);
    T.c->x.cc.cwnd = 1000000;
    long r = 0;
    int k = 0;
    while (k < 5000 && (r = net_tcp_send(S, T.c, "x", 1, 0, NOW)) == 1) {
        k++;
        T.r.ntx = T.seen = 0;
    }
    CHECK(r == NET_EAGAIN && k < NET_TCP_SEGS && !(net_tcp_events(S, T.c) & NET_TCP_OUT));    /* no record left */
    T.notes = 0;
    t_ack(&T, T.rcv += 10);
    CHECK(T.notes == 1 && (net_tcp_events(S, T.c) & NET_TCP_OUT) && net_tcp_send(S, T.c, "x", 1, 0, NOW) == 1);
    t_done(&T);

    /* The heap says no while the budget says yes. */
    t_init(&T);
    T.wnd = 0;
    t_accept(&T);
    CHECK(t_write(&T, TCP_CHUNK) == (long)TCP_CHUNK);
    T.r.e.fail_after = 0;
    T.r.e.fail_for = 0;
    CHECK(t_write(&T, 1) == NET_EAGAIN && !(net_tcp_events(S, T.c) & NET_TCP_OUT));
    T.r.e.fail_after = -1;
    CHECK((net_tcp_events(S, T.c) & NET_TCP_OUT) && t_write(&T, 1) == 1);
    t_done(&T);
}

/* A wait on a handle that never connected must not sleep for ever: every call
 * on it fails at once, and the events say so. */
static void never_connected(void)
{
    t_init(&T);
    T.c = t_open(S, NOW);
    char b[4];
    CHECK(net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_ENOTCONN && net_tcp_recv(S, T.c, b, 4, 0, NOW) == NET_ENOTCONN);
    CHECK(net_tcp_events(S, T.c) == (NET_TCP_IN | NET_TCP_OUT | NET_TCP_HUP));
    CHECK(net_tcp_bind(S, T.c, NULL, 4000) == NET_OK);
    CHECK(net_tcp_events(S, T.c) == (NET_TCP_IN | NET_TCP_OUT | NET_TCP_HUP));
    t_syn(&T);
    CHECK(net_tcp_events(S, T.c) == 0);
    T.notes = 0;
    CHECK(net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW) == NET_OK && T.notes == 1);
    CHECK(net_tcp_events(S, T.c) == NET_TCP_OUT && net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_EPIPE);
    t_done(&T);
}

/* 5. The step of the window was a whole segment, on jumbo frames and the
 * loopback more than the chunk that is a connection's own. */
static void small_steps(void)
{
    static uint8_t buf[500000];
    struct rig *r = &T.r;
    rig_init(r);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    struct net_tcp *l = t_open(S, NOW), *c = t_open(S, NOW), *a = NULL;
    CHECK(net_tcp_bind(S, l, NULL, 80) == NET_OK && net_tcp_listen(S, l, 16) == NET_OK);
    CHECK(net_tcp_connect(S, c, &lo, 80, NOW) == NET_EINPROGRESS && net_tcp_accept(S, l, &a) == NET_OK);
    /* It had room once, then others took all that is shared. */
    for (int i = 0; i < 4; i++) {
        net_tcp_send(S, c, buf, 100000, 0, NOW);
        net_tcp_recv(S, a, buf, sizeof(buf), 0, NOW);
        net_tick(S, ++NOW);
    }
    size_t max = S->tcp.shared_max;
    uint64_t got = 0, at = 0;
    S->tcp.shared_max = S->tcp.shared;
    for (int ms = 0; ms < 20000; ms++) {
        net_tcp_send(S, c, buf, 20000, 0, NOW);
        long n = net_tcp_recv(S, a, buf, sizeof(buf), 0, NOW);
        got += n > 0 ? (uint64_t)n : 0;
        net_tick(S, ++NOW);
        if (S->tcp.shared < S->tcp.shared_max)
            S->tcp.shared_max = S->tcp.shared;
        tcp_check(S);
        if (ms == 10000)
            at = got;
    }
    CHECK(got - at > 1000000);          /* 100 KB a second, from its own chunk alone */
    S->tcp.shared_max = max;
    net_tcp_close(S, a, NOW);
    net_tcp_close(S, c, NOW);
    net_tcp_close(S, l, NOW);
    rig_done(r);
}

/* 6. A handle is for one connection, also when somebody else read its error. */
static void used_up(void)
{
    struct net_addr to = net_addr4(PEER);
    t_init(&T);
    t_syn(&T);
    t_send(&T, RST | ACK, 0, T.rcv, NULL, 0);
    CHECK(net_tcp_error(S, T.c) == NET_ECONNREFUSED);
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_EINVAL && t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
    t_init(&T);
    t_connect(&T);
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_EISCONN);
    t_done(&T);
}

/* 8. A closed connection has 5 minutes, and after them as long as it gets on
 * with 60 KiB a minute. */
static void orphans_end(void)
{
    struct net_tcp_usage u;
    for (int fast = 0; fast < 2; fast++) {
        t_init(&T);
        t_accept(&T);
        T.wnd = fast ? 1200 : 1;
        t_ack(&T, T.rcv);
        long w = t_write(&T, 400000);
        CHECK(w == 400000);
        struct net_tcp *c = T.c;
        net_tcp_close(S, T.c, NOW);
        T.c = NULL;
        uint64_t start = NOW;
        for (;;) {
            T.r.ntx = T.seen = 0;
            t_wait(&T, 1000);
            net_tcp_usage_get(S, &u);
            if (u.conns < 2 || NOW - start > 3600000)
                break;
            T.rcv = c->nxt;
            t_ack(&T, T.rcv);
        }
        uint64_t took = NOW - start;
        if (fast)               /* 1.2 KB a second: over 5 minutes, but it gets there */
            CHECK(took > 320000 && took < 500000 && t_stats(&T).timeouts == 0);
        else
            CHECK(took >= 300000 && took <= 301000 && t_stats(&T).timeouts == 1);
        t_done(&T);
    }
}

/* 9. Ten seconds without an answer looked like a black hole, for good. */
static void outage(void)
{
    t_init(&T);
    t_accept(&T);
    t_write(&T, 1000);
    t_wait(&T, 10000);
    t_drain(&T);
    CHECK(t_info(&T).mss < 1448);
    for (int i = 0; i < 70; i++) {
        t_write(&T, 20000);
        t_wait(&T, 10);
        t_drain(&T);
        t_wait(&T, 10000);
    }
    t_write(&T, 20000);
    CHECK(t_info(&T).mss == 1448 && T.c->pmtu == 65535 && !(T.c->flags & F_NODF));
    t_done(&T);
}

/* FIN-WAIT-2 in a small block: the FIN counts also when the text before it
 * comes again with it. */
static void fin_on_old_text(void)
{
    t_init(&T);
    t_accept(&T);
    char b[8];
    t_send(&T, ACK, T.snd, T.rcv, "abcd", 4);
    net_tcp_recv(S, T.c, b, 8, 0, NOW);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_ack(&T, T.rcv + 1);
    t_send(&T, ACK, T.snd + 4, T.rcv + 1, NULL, 0);
    CHECK(S->tcp.tw_head && S->tcp.tw_head->ep.kind == EP_FIN2);
    T.seen = T.r.ntx;
    t_send(&T, ACK | FIN, T.snd, T.rcv + 1, "abcd", 4);
    WANT(t_next_seg(&T), ACK, T.rcv + 1, T.snd + 5);
    CHECK(S->tcp.tw_head->ep.kind == EP_TW);
    t_done(&T);
}

/* RFC 3168 5.3, through TCP: a mark on any fragment is a mark. */
static void marked_fragment(void)
{
    static const struct { uint8_t e[3]; int ece, taken; } v[] = {
        { { 2, 2, 2 }, 0, 1 }, { { 2, 3, 2 }, 1, 1 }, { { 2, 2, 3 }, 1, 1 }, { { 3, 2, 2 }, 1, 1 },
        { { 2, 3, 0 }, 0, 0 }, { { 0, 3, 2 }, 0, 0 }, { { 0, 0, 0 }, 0, 1 }, { { 2, 0, 2 }, 0, 1 },
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        t_init(&T);
        T.ecn = ECE | CWR;
        t_accept(&T);
        in_fragments(T.snd, 3500, ACK, v[i].e);
        CHECK(t_info(&T).unread == (v[i].taken ? 3500 : 0));
        if (v[i].taken)
            CHECK(!!(t_next_seg(&T).flags & ECE) == v[i].ece);
        t_done(&T);
    }
}

/* ---- 7: owners ---- */

static struct net_tcp *mine(uint32_t who, int want)
{
    struct net_tcp *c;
    int e = net_tcp_open(S, who, &c, NOW);
    CHECK(e == want && (c != NULL) == (e == NET_OK));
    tcp_check(S);
    return c;
}
static struct net_tcp *mine_unchecked(uint32_t who)
{
    struct net_tcp *c;
    net_tcp_open(S, who, &c, NOW);
    return c;
}
static struct net_tcp_owner of(uint32_t who)
{
    struct net_tcp_owner o;
    net_tcp_owner_get(S, who, &o);
    return o;
}
/* A connection from the peer to T.l, accepted, and perhaps closed as far as
 * TIME-WAIT. */
static struct net_tcp *served(unsigned port, int end)
{
    T.pport = port;
    T.r.ntx = T.seen = 0;
    t_send(&T, SYN, 1000, 0, NULL, 0);
    struct seg g = t_next_seg(&T);
    t_send(&T, ACK, 1001, g.seq + 1, NULL, 0);
    struct net_tcp *c = NULL;
    net_tcp_accept(S, T.l, &c);
    if (!c || !end)
        return c;
    net_tcp_close(S, c, NOW);
    t_send(&T, FIN | ACK, 1001, g.seq + 2, NULL, 0);
    return NULL;
}

static void owners(void)
{
    static const struct net_config cfg = { .tcp_owner_conns = 5, .tcp_owner_small = 8 };
    rig_cfg = &cfg;
    t_init(&T);
    struct net_tcp_owner o = of(7);
    CHECK(o.conns == 0 && o.bytes == 0 && o.charged == 0 && o.conn_max == 5 && o.small_max == 8
          && o.byte_max == NET_TCP_DEFAULT / 2);
    /* Five and no sixth; somebody else is not concerned. */
    struct net_tcp *k[5], *other;
    for (int i = 0; i < 5; i++)
        k[i] = mine(7, NET_OK);
    mine(7, NET_EDQUOT);
    CHECK(of(7).conns == 5 && of(7).bytes == 5 * sizeof(struct net_tcp) && of(7).charged == 5 * S->tcp.unit);
    other = mine(8, NET_OK);
    CHECK(of(8).conns == 1);
    net_tcp_close(S, k[4], NOW);
    k[4] = mine(7, NET_OK);
    for (int i = 0; i < 5; i++)
        net_tcp_close(S, k[i], NOW);
    CHECK(of(7).conns == 0 && of(7).bytes == 0);
    net_tcp_close(S, other, NOW);

    /* A listener's connections are its owner's, handshakes and TIME-WAITs too. */
    T.l = mine(7, NET_OK);
    CHECK(net_tcp_bind(S, T.l, NULL, 80) == NET_OK && net_tcp_listen(S, T.l, 128) == NET_OK);
    k[0] = served(100, 0);
    CHECK(k[0] && of(7).conns == 2);
    t_send(&T, ACK, 1001, k[0]->nxt, "abc", 3);
    CHECK(of(7).bytes == 2 * sizeof(struct net_tcp) + TCP_CHUNK);
    T.pport = 101;
    t_send(&T, SYN, 1000, 0, NULL, 0);
    CHECK(of(7).handshakes == 1);
    served(102, 1);
    CHECK(of(7).time_waits == 1 && of(7).conns == 2 && of(7).closed == 0);
    /* Handshakes get half of the 8 small places, then cookies. */
    for (unsigned i = 0; i < 6; i++) {
        T.pport = 200 + i;
        t_send(&T, SYN, 1000, 0, NULL, 0);
    }
    CHECK(of(7).handshakes == 4 && t_stats(&T).cookies_sent == 3);
    /* The place of the oldest TIME-WAIT goes to the newest, all its own. */
    other = mine(8, NET_OK);
    struct net_tcp *keep = T.l;
    T.port = 81;
    T.l = other;
    CHECK(net_tcp_bind(S, T.l, NULL, 81) == NET_OK && net_tcp_listen(S, T.l, 8) == NET_OK);
    served(300, 1);                             /* older than those that follow */
    T.port = 80;
    T.l = keep;
    for (unsigned i = 0; i < 6; i++)
        served(310 + i, 1);
    CHECK(of(7).time_waits == 4 && of(8).time_waits == 1 && t_stats(&T).tw_evicted == 3);
    CHECK(!tcp_find(S, OUR, 80, PEER, 102) && !tcp_find(S, OUR, 80, PEER, 311) && tcp_find(S, OUR, 80, PEER, 312));

    /* At the limit of blocks its own oldest closed one makes room. */
    k[1] = served(400, 0);
    k[2] = served(401, 0);
    k[3] = served(402, 0);
    CHECK(k[3] && of(7).conns == 5);
    CHECK(!served(403, 0));                     /* none is closed: it stays outside */
    uint32_t una = k[1]->una;
    net_tcp_close(S, k[1], NOW);
    t_wait(&T, 5);
    net_tcp_close(S, k[2], NOW);
    CHECK(of(7).closed == 2);
    T.r.ntx = T.seen = 0;
    k[4] = mine(7, NET_OK);
    struct seg g = t_next_seg(&T);
    CHECK((g.flags & RST) && g.dport == 400 && g.seq == una + 1);   /* and the peer is told */
    CHECK(of(7).conns == 5 && of(7).closed == 1 && t_stats(&T).orphans_evicted == 1 && of(8).conns == 1);
    net_tcp_close(S, other, NOW);
    net_tcp_close(S, k[0], NOW);
    net_tcp_close(S, k[3], NOW);
    net_tcp_close(S, k[4], NOW);
    t_done(&T);

    /* Bytes: with 3 blocks' worth its buffers stop, not anybody else's. */
    static const struct net_config few = { .tcp_owner_bytes = 40000 };
    rig_cfg = &few;
    t_init(&T);
    T.wnd = 0;
    T.l = mine(7, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 4);
    T.c = served(100, 0);
    CHECK(T.c && t_write(&T, 400000) > 0);
    o = of(7);
    CHECK(o.charged <= 40000 && o.charged > 40000 - 4200 && o.byte_max == 40000);
    mine(7, NET_EDQUOT);
    CHECK(t_info(&T).rcv_wnd <= 65535 && tcp_rx_space(S, T.c) >= TCP_CHUNK);    /* the minimums stay its own */
    other = mine(8, NET_OK);
    CHECK(tcp_own_left(S, other->ep.owner) == 40000 - S->tcp.unit);
    net_tcp_close(S, other, NOW);
    t_done(&T);

    /* At the limit of bytes a TIME-WAIT makes room as well. */
    size_t unit, small;
    static const struct net_config one = { .tcp_owner_bytes = 2 * 8800 + 300 };
    rig_cfg = &one;
    t_init(&T);
    unit = S->tcp.unit;
    small = S->tcp.small;
    CHECK(2 * S->tcp.unit < one.tcp_owner_bytes && 2 * S->tcp.unit + 4 * S->tcp.small > one.tcp_owner_bytes);
    T.l = mine(7, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 4);
    for (unsigned i = 0; i < 6; i++)
        served(100 + i, 1);
    CHECK(of(7).time_waits > 0);
    other = mine(7, NET_OK);
    mine(7, NET_EDQUOT);
    CHECK(of(7).conns == 2 && of(7).charged <= one.tcp_owner_bytes);
    net_tcp_close(S, other, NOW);
    t_done(&T);

    /* The limit itself is allowed, a byte more is not; for blocks and for
     * handshakes. Limits that make no sense are made to. */
    for (int over = 0; over < 2; over++) {
        struct net_config edge = { .tcp_owner_bytes = 2 * unit - (size_t)over };
        rig_cfg = &edge;
        t_init(&T);
        struct net_tcp *x = mine(7, NET_OK), *y = mine(7, over ? NET_EDQUOT : NET_OK);
        net_tcp_close(S, x, NOW);
        net_tcp_close(S, y, NOW);
        t_done(&T);
        edge.tcp_owner_bytes = unit + small - (size_t)over;
        t_init(&T);
        T.l = mine(7, NET_OK);
        net_tcp_bind(S, T.l, NULL, 80);
        net_tcp_listen(S, T.l, 4);
        t_send(&T, SYN, 1000, 0, NULL, 0);
        CHECK(of(7).handshakes == !over && t_stats(&T).cookies_sent == (uint64_t)over);
        t_done(&T);
    }
    static const struct net_config odd = { .tcp_owner_conns = 100000, .tcp_owner_small = 1, .tcp_owner_bytes = 1 };
    rig_cfg = &odd;
    t_init(&T);
    o = of(3);
    CHECK(o.conn_max == S->tcp.conn_max && o.small_max == 2 && o.byte_max == S->tcp.unit);
    t_done(&T);

    /* 64 owners with blocks, no more; one that has nothing left is forgotten. */
    rig_cfg = NULL;
    t_init(&T);
    static struct net_tcp *all[NET_TCP_OWNERS];
    for (uint32_t i = 0; i < NET_TCP_OWNERS; i++)
        all[i] = mine(1000 + i, NET_OK);
    mine(5, NET_ENOSPC);
    net_tcp_close(S, mine(1003, NET_OK), NOW);
    net_tcp_close(S, all[9], NOW);
    all[9] = mine(5, NET_OK);
    CHECK(of(5).conns == 1 && of(1009).conns == 0 && of(1003).conns == 1);
    for (uint32_t i = 0; i < NET_TCP_OWNERS; i++)
        net_tcp_close(S, all[i], NOW);
    t_done(&T);
}

/* A closed connection of that owner's listener, with or without text that
 * did not arrive yet. */
static struct net_tcp *closed_one(struct net_tcp *l, unsigned port, unsigned pport, int text)
{
    struct net_tcp *was = T.l;
    unsigned p = T.port;
    T.l = l;
    T.port = port;
    struct net_tcp *c = served(pport, 0);
    CHECK(c != NULL);
    static const char some[60000];
    if (c && text)
        CHECK(net_tcp_send(S, c, some, (size_t)text, 0, NOW) == text);
    if (c)
        net_tcp_close(S, c, NOW);
    t_wait(&T, 1);
    T.l = was;
    T.port = p;
    return c;
}
static int there(unsigned port, unsigned pport) { return tcp_find(S, OUR, (uint16_t)port, PEER, (uint16_t)pport) != NULL; }

/* A stranger who connects to one owner ends nothing of another's, and of that
 * owner's first what has delivered everything. */
static void strangers(void)
{
    static const struct net_config cfg = { .tcp_limit = NET_TCP_MIN, .tcp_owner_conns = 100, .tcp_owner_bytes = NET_TCP_MIN };
    rig_cfg = &cfg;
    t_init(&T);
    CHECK(S->tcp.conn_max == 7);
    struct net_tcp *a = mine(1, NET_OK), *b = mine(2, NET_OK), *rest[4];
    net_tcp_bind(S, a, NULL, 80);
    net_tcp_listen(S, a, 8);
    net_tcp_bind(S, b, NULL, 81);
    net_tcp_listen(S, b, 8);
    closed_one(b, 81, 900, 15);
    for (int i = 0; i < 4; i++)
        rest[i] = mine(3, NET_OK);
    T.l = a;
    CHECK(!served(500, 0));             /* every block is taken: it stays half open */
    CHECK(there(81, 900) && there(80, 500) && of(1).handshakes == 1 && t_stats(&T).orphans_evicted == 0);
    net_tcp_close(S, rest[0], NOW);
    CHECK(served(501, 0) != NULL);
    /* Its own: 601 has text to deliver and is older, 602 has not. */
    net_tcp_close(S, rest[1], NOW);
    net_tcp_close(S, rest[2], NOW);
    closed_one(a, 80, 601, 15);
    closed_one(a, 80, 602, 0);
    struct net_tcp *c = served(603, 0);
    CHECK(c && there(80, 601) && !there(80, 602) && there(81, 900));
    c = served(604, 0);
    CHECK(c && !there(80, 601) && there(81, 900));
    CHECK(!served(605, 0) && there(81, 900));
    /* A program of this machine may end the oldest closed one of all. */
    c = mine(1, NET_OK);
    CHECK(c && !there(81, 900));
    T.l = NULL;
    rig_done(&T.r);
    rig_cfg = NULL;
}

/* 6 of the second review: nothing ends in vain, and TIME-WAITs go before what
 * still has text to deliver. */
static void not_in_vain(void)
{
    struct net_config cfg = { .tcp_owner_bytes = 1 };
    rig_cfg = &cfg;
    t_init(&T);
    size_t unit = S->tcp.unit, small = S->tcp.small;
    t_done(&T);
    for (int k = 0; k < 2; k++) {
        /* A listener, an open one with much queued, a closed one with text
         * and three TIME-WAITs: k 0: a place for one more only if the closed
         * one goes, too; 1: even that would not do. */
        cfg.tcp_owner_bytes = 3 * unit + 3 * small + 20000;
        t_init(&T);
        T.l = mine(1, NET_OK);
        net_tcp_bind(S, T.l, NULL, 80);
        net_tcp_listen(S, T.l, 8);
        for (unsigned i = 0; i < 3; i++)
            served(100 + i, 1);
        closed_one(T.l, 80, 200, 15);
        T.wnd = 0;
        T.c = served(201, 0);
        CHECK(of(1).time_waits == 3 && of(1).closed == 1 && T.c);
        CHECK(t_write(&T, 400000) > 0);         /* up to the limit */
        size_t left = cfg.tcp_owner_bytes - of(1).charged;
        CHECK(left < 4200);
        if (k) {
            S->tcp.own_bytes = of(1).charged - 3 * small - 1;   /* as if it had been set lower */
        }
        struct net_tcp *c = mine_unchecked(1);
        S->tcp.own_bytes = cfg.tcp_owner_bytes;
        if (k)
            CHECK(!c && of(1).time_waits == 3 && of(1).closed == 1);
        else
            CHECK(c && of(1).time_waits == 0 && of(1).closed == 0);
        net_tcp_close(S, c, NOW);
        t_done(&T);
    }
    /* TIME-WAITs are enough: the text goes on. */
    cfg.tcp_owner_bytes = 3 * unit + 2 * small;
    t_init(&T);
    T.l = mine(1, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 8);
    for (unsigned i = 0; i < 3; i++)
        served(100 + i, 1);
    closed_one(T.l, 80, 200, 15);
    CHECK(of(1).time_waits == 3 && of(1).closed == 1);
    struct net_tcp *c = mine(1, NET_OK);
    CHECK(there(80, 200) && of(1).time_waits == 2 && !there(80, 100));
    net_tcp_close(S, c, NOW);
    /* The heap says no: nothing was ended for it. */
    c = mine(1, NET_OK);
    T.r.e.fail_after = 0;
    T.r.e.fail_for = 0;
    mine(1, NET_ENOMEM);
    T.r.e.fail_after = -1;
    CHECK(there(80, 200) && of(1).closed == 1);
    net_tcp_close(S, c, NOW);
    t_done(&T);
    rig_cfg = NULL;
}

/* What the check in advance counts, to the byte. */
static void exactly(void)
{
    struct net_config cfg = { .tcp_owner_conns = 6 };
    rig_cfg = &cfg;
    for (int k = 0; k < 2; k++) {
        t_init(&T);
        T.l = mine(1, NET_OK);
        net_tcp_bind(S, T.l, NULL, 80);
        net_tcp_listen(S, T.l, 8);
        size_t before = of(1).charged;
        closed_one(T.l, 80, 200, 40000);
        closed_one(T.l, 80, 201, 50000);
        CHECK(of(1).charged > before + 2 * S->tcp.unit + 40000);
        /* All that the two have is needed; one byte less would not do. */
        size_t was = S->tcp.own_bytes;
        S->tcp.own_bytes = before + S->tcp.unit - (size_t)k;
        struct net_tcp *c = mine_unchecked(1);
        S->tcp.own_bytes = was;
        CHECK((c == NULL) == k && of(1).closed == (k ? 2u : 0u));
        net_tcp_close(S, c, NOW);
        /* At the limit of connections text does not save the closed one. */
        if (k) {
            for (int i = 0; i < 3; i++)
                mine(1, NET_OK);
            CHECK(of(1).conns == 6);
            mine(1, NET_OK);
            CHECK(!there(80, 200) && there(80, 201) && of(1).conns == 6);
        }
        rig_done(&T.r);
    }
    /* What has delivered all goes first also when it is the older one. */
    t_init(&T);
    T.l = mine(1, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 8);
    closed_one(T.l, 80, 200, 0);
    closed_one(T.l, 80, 201, 15);
    for (int i = 0; i < 4; i++)
        mine(1, NET_OK);
    CHECK(!there(80, 200) && there(80, 201));
    rig_done(&T.r);

    /* No block for a stranger, as another owner's closed one is not for him:
     * then the listener's TIME-WAITs stay, too. */
    cfg = (struct net_config){ .tcp_limit = NET_TCP_MIN, .tcp_owner_conns = 100, .tcp_owner_bytes = NET_TCP_MIN };
    t_init(&T);
    struct net_tcp *a = mine(1, NET_OK), *b = mine(2, NET_OK);
    net_tcp_bind(S, a, NULL, 80);
    net_tcp_listen(S, a, 8);
    net_tcp_bind(S, b, NULL, 81);
    net_tcp_listen(S, b, 8);
    T.l = a;
    for (unsigned i = 0; i < 3; i++)
        served(100 + i, 1);
    closed_one(b, 81, 900, 15);
    while (S->tcp.conns < S->tcp.conn_max)
        t_open(S, NOW);          /* no owner, as the lower limit below is everybody's */
    S->tcp.own_bytes = of(1).charged + S->tcp.unit - S->tcp.small;
    CHECK(!served(500, 0) && of(1).time_waits == 3 && there(81, 900));
    rig_done(&T.r);

    /* The kernel's own listener has all handshakes there can be. */
    rig_cfg = NULL;
    t_init(&T);
    struct net_tcp *l = t_open(S, NOW);
    net_tcp_bind(S, l, NULL, 80);
    net_tcp_listen(S, l, 128);
    for (uint32_t i = 0; i < S->tcp.syn_max + 5; i++) {
        T.pport = 3000 + i;
        T.port = 80;
        T.r.ntx = T.seen = 0;
        t_send(&T, SYN, 1000, 0, NULL, 0);
    }
    CHECK(S->tcp.syns == S->tcp.syn_max && t_stats(&T).cookies_sent == 5);
    rig_done(&T.r);
}

/* 8. All blocks are taken: the oldest closed one goes, whoever's. */
static void blocks_run_out(void)
{
    static const struct net_config cfg = { .tcp_limit = NET_TCP_MIN, .tcp_owner_conns = 100 };
    rig_cfg = &cfg;
    t_init(&T);
    uint32_t max = S->tcp.conn_max;
    static struct net_tcp *k[64];
    T.l = mine(1, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 60);
    uint32_t n = 1;
    for (; n < max; n++)
        CHECK((k[n] = served(100 + n, 0)) != NULL);
    mine(2, NET_ENOSPC);
    CHECK(!served(400, 0));
    net_tcp_close(S, k[3], NOW);
    t_wait(&T, 1);
    net_tcp_close(S, k[2], NOW);
    k[0] = mine(2, NET_OK);
    CHECK(!tcp_find(S, OUR, 80, PEER, 103) && tcp_find(S, OUR, 80, PEER, 102));
    k[2] = served(401, 0);                      /* for one that comes from outside, too */
    CHECK(k[2] && !tcp_find(S, OUR, 80, PEER, 102));
    mine(2, NET_ENOSPC);
    for (uint32_t i = 0; i < max; i++)
        if (i != 3 && k[i])
            net_tcp_close(S, k[i], NOW);
    t_done(&T);
    rig_cfg = NULL;
}

/* The tables of small blocks have an end of their own. */
static void small_tables(void)
{
    static const struct net_config cfg = { .tcp_limit = 512 * 1024, .tcp_owner_small = 100000 };
    rig_cfg = &cfg;
    t_init(&T);
    uint32_t max = S->tcp.tw_max;
    T.l = mine(1, NET_OK);
    net_tcp_bind(S, T.l, NULL, 80);
    net_tcp_listen(S, T.l, 60);
    for (uint32_t i = 0; i < max; i++)
        served(1000 + i, 1);
    CHECK(of(1).time_waits == max);
    struct net_tcp *first = T.l;
    T.port = 81;
    T.l = mine(2, NET_OK);
    net_tcp_bind(S, T.l, NULL, 81);
    net_tcp_listen(S, T.l, 128);
    served(500, 1);                             /* it has none of its own: the oldest of all goes */
    CHECK(of(1).time_waits == max - 1 && of(2).time_waits == 1 && !tcp_find(S, OUR, 80, PEER, 1000));
    served(501, 1);                             /* now it has */
    CHECK(of(1).time_waits == max - 1 && of(2).time_waits == 1 && tcp_find(S, OUR, 81, PEER, 501));
    /* Handshakes: 3/8 of the table for one owner, however much it may have,
     * and three together have it all. */
    struct net_tcp *third = mine(3, NET_OK);
    net_tcp_bind(S, third, NULL, 82);
    net_tcp_listen(S, third, 128);
    net_tcp_listen(S, first, 128);
    uint32_t syns = S->tcp.syn_max;
    for (uint32_t i = 0; i < 3 * syns; i++) {
        T.pport = 3000 + i;
        T.port = 80 + i / syns;
        T.r.ntx = T.seen = 0;
        t_send(&T, SYN, 1000, 0, NULL, 0);
    }
    CHECK(of(1).handshakes == syns * 3 / 8 && of(2).handshakes == syns * 3 / 8);
    CHECK(S->tcp.syns == syns && t_stats(&T).cookies_sent == 2 * syns);
    net_tcp_close(S, third, NOW);
    net_tcp_close(S, first, NOW);
    t_done(&T);
    rig_cfg = NULL;
}

/* Its FIN then begins TIME-WAIT, which has a time of its own. */
static void own_time(void)
{
    t_init(&T);
    t_accept(&T);
    S->tcp.tw_max = 0;
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_ack(&T, ++T.rcv);
    t_wait(&T, 50000);
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);
    struct net_tcp_usage u;
    t_wait(&T, 2 * NET_TCP_MSL_MS - 1);
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 2);
    t_wait(&T, 1);
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1);
    t_done(&T);
}

/* FIN-WAIT-2 in a full block, for want of a small one: what the peer sends
 * does not make it last longer. */
static void not_longer(void)
{
    t_init(&T);
    t_accept(&T);
    S->tcp.tw_max = 0;
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_ack(&T, ++T.rcv);
    struct net_tcp_usage u;
    for (int i = 0; i < 59; i++) {
        t_wait(&T, 1000);
        t_ack(&T, T.rcv);
    }
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 2);
    t_wait(&T, 1000);
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1);
    t_done(&T);
}

int main(void)
{
    full_list();
    no_way();
    little_patience();
    wakeups();
    out_is_true();
    never_connected();
    small_steps();
    used_up();
    orphans_end();
    outage();
    fin_on_old_text();
    marked_fragment();
    owners();
    blocks_run_out();
    small_tables();
    not_longer();
    own_time();
    strangers();
    not_in_vain();
    exactly();
    CHECK_DONE("test_tcp_review");
}
