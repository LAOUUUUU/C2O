/* TCP and a network that loses, repeats, turns round, delays and damages
 * (N2a): RACK-TLP and recovery step by step with a scripted peer, then whole
 * transfers between two stacks over netsim, every byte compared. Our own
 * code. */
#include "tcp_rig.h"
#include "tcp_pair.h"

static struct trig T;
#define S (T.r.s)
#define NOW (T.r.now)

/* A connection whose handshake took 40 ms, the round trip of these tests. */
static void t_slow(struct trig *t)
{
    t_syn(t);
    t_wait(t, 40);
    t_send(t, SYN | ACK, t->iss, t->rcv, NULL, 0);
    t->snd = t->iss + 1;
    WANT(t_next_seg(t), ACK, t->rcv, t->snd);
}

/* n full segments leave rtt ms after a measured exchange of rtt ms. */
static uint32_t flight(int n, unsigned rtt)
{
    t_write(&T, 100);
    t_wait(&T, rtt);
    t_drain(&T);
    CHECK(t_info(&T).srtt_us == rtt * 1000);
    CHECK(t_write(&T, (size_t)n * 1448) == (long)n * 1448);
    CHECK(t_left(&T) == n);
    while (t_left(&T))
        t_next_seg(&T);
    return T.rcv;
}
#define M(i) (z + 1448u * (uint32_t)(i))

static void rack(void)
{
    /* One SACK past a hole: not lost yet, perhaps it only came late. After a
     * quarter of the round trip it is (RFC 8985 6.2 step 4 and 5). */
    t_init(&T);
    t_slow(&T);
    uint32_t z = flight(8, 40);
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(2) });
    NONE(&T);
    t_wait(&T, 9);
    NONE(&T);
    t_wait(&T, 2);
    struct seg g = t_next_seg(&T);
    CHECK(g.seq == z && g.len == 1448 && !(g.flags & PSH));
    NONE(&T);
    CHECK(t_info(&T).recovering && t_stats(&T).rto == 0);
    t_done(&T);

    /* Three SACKed: at once. The one that arrives behind them ends it. */
    t_init(&T);
    t_slow(&T);
    z = flight(8, 40);
    uint32_t cwnd = t_info(&T).cwnd;
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(3) });
    NONE(&T);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(4) });
    g = t_next_seg(&T);
    CHECK(g.seq == z && t_info(&T).recovering);
    CHECK(t_info(&T).ssthresh == 8 * 1448 * 7 / 10 && t_info(&T).ssthresh < cwnd);
    for (int i = 5; i <= 8; i++)
        t_sack(&T, z, 1, (uint32_t[]){ M(1), M(i) });
    NONE(&T);
    t_wait(&T, 40);
    t_ack(&T, M(8));
    CHECK(!t_info(&T).recovering && t_info(&T).cwnd == t_info(&T).ssthresh && t_stats(&T).retransmits == 1);
    t_done(&T);

    /* The retransmission is lost as well: found by what was sent after it,
     * without a timeout, and the window goes down a second time. */
    t_init(&T);
    t_slow(&T);
    z = flight(10, 40);
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(10) });
    CHECK(t_next_seg(&T).seq == z);
    uint32_t ss = t_info(&T).ssthresh;
    t_write(&T, 2 * 1448);
    CHECK(t_left(&T) == 2);
    t_wait(&T, 45);
    T.seen = T.r.ntx = 0;
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(12) });
    g = t_next_seg(&T);
    CHECK(g.seq == z && t_stats(&T).rto == 0 && t_info(&T).ssthresh < ss);
    t_ack(&T, M(12));
    CHECK(!t_info(&T).recovering && !(T.c->flags & F_REORDER));
    t_done(&T);

    /* Reordering seen: three SACKs are no longer proof, the wait is. */
    t_init(&T);
    t_slow(&T);
    z = flight(6, 40);
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(3) });
    t_ack(&T, M(6));                    /* the first came late, never sent twice */
    CHECK(T.c->flags & F_REORDER && t_stats(&T).retransmits == 0);
    T.rcv = z = M(6);
    t_write(&T, 6 * 1448);
    T.seen = T.r.ntx;
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(5) });
    NONE(&T);
    t_wait(&T, 11);
    CHECK(t_left(&T) == 1);
    /* It was only late: the duplicate is reported, and we wait longer from
     * now on (N + 1 quarters after N round trips with one). */
    T.seen = T.r.ntx = 0;
    t_sack(&T, M(6), 1, (uint32_t[]){ z, M(1) });
    CHECK(T.c->reo_mult == 2 && t_stats(&T).dsack_rx == 1);
    t_done(&T);

    /* SACK blocks a peer invents: outside what is out, backwards, or half a
     * segment. Nothing is taken for delivered. */
    t_init(&T);
    t_slow(&T);
    z = flight(4, 40);
    t_wait(&T, 10);
    t_sack(&T, z, 3, (uint32_t[]){ M(9), M(10), M(3), M(2), M(3), M(4) + 1 });
    CHECK(T.c->sacked == 0);
    t_sack(&T, z, 2, (uint32_t[]){ M(1) + 1, M(2) + 5, z + 0x80000000u, M(1) });
    CHECK(T.c->sacked == 0);
    t_sack(&T, z, 1, (uint32_t[]){ M(1) - 7, M(3) + 7 });      /* covers two whole ones */
    CHECK(T.c->sacked == 2 * 1448);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(3) });               /* told again */
    CHECK(T.c->sacked == 2 * 1448);
    t_done(&T);
    /* Several at once come newest first: that is no reordering. */
    t_init(&T);
    t_slow(&T);
    z = flight(8, 40);
    t_wait(&T, 40);
    t_sack(&T, z, 3, (uint32_t[]){ M(5), M(6), M(3), M(4), M(1), M(2) });
    CHECK(T.c->sacked == 3 * 1448 && !(T.c->flags & F_REORDER));
    t_done(&T);
}

static void tail_loss(void)
{
    /* The end of a flight is lost: nobody will complain. After two round
     * trips the last segment goes again, and the SACK for it tells the rest
     * (RFC 8985 7). */
    t_init(&T);
    t_slow(&T);
    uint32_t z = flight(5, 40);
    t_wait(&T, 40);
    t_ack(&T, M(2));
    uint32_t pto = (2 * t_info(&T).srtt_us + 999) / 1000;
    t_wait(&T, pto - 1);
    NONE(&T);
    t_wait(&T, 1);
    struct seg g = t_next_seg(&T);
    CHECK(g.seq == M(4) && g.len == 1448 && t_stats(&T).tlp == 1);
    t_wait(&T, 40);
    t_sack(&T, M(2), 1, (uint32_t[]){ M(4), M(5) });
    CHECK(t_next_seg(&T).seq == M(2) && t_stats(&T).rto == 0);
    T.seen = T.r.ntx;
    t_wait(&T, 40);
    t_ack(&T, M(5));
    CHECK(t_info(&T).unacked == 0 && t_stats(&T).rto == 0);
    /* Something new was measured: the next flight may probe again. */
    T.rcv = M(5);
    t_write(&T, 3 * 1448);
    t_wait(&T, 40);
    t_drain(&T);
    t_write(&T, 3 * 1448);
    t_wait(&T, 200);
    CHECK(t_stats(&T).tlp == 2 && t_stats(&T).rto == 0);
    t_done(&T);

    /* A clock that comes much too late: the timeout, not what was planned before it. */
    for (int k = 0; k < 2; k++) {
        t_init(&T);
        t_slow(&T);
        z = flight(5, 40);
        if (k) {
            t_wait(&T, 40);
            t_sack(&T, z, 1, (uint32_t[]){ M(1), M(2) });
            CHECK(T.c->tkind == T_REO);
        }
        NOW += 5000;
        net_tick(S, NOW);
        CHECK(t_stats(&T).rto == 1 && t_stats(&T).tlp == 0 && t_stats(&T).fast_recovery == 0);
        t_done(&T);
    }

    /* Only the last was lost and the probe repaired it: still a loss
     * (7.4.2), noticed when something later is acknowledged. */
    t_init(&T);
    t_slow(&T);
    z = flight(5, 40);
    t_wait(&T, 40);
    t_ack(&T, M(4));
    t_wait(&T, 400);                    /* one segment out: its ACK may be delayed */
    CHECK(t_next_seg(&T).seq == M(4) && t_stats(&T).tlp == 1);
    uint32_t cwnd = t_info(&T).cwnd;
    t_ack(&T, M(5));
    CHECK(t_info(&T).cwnd == cwnd || t_info(&T).cwnd > cwnd);
    T.rcv = M(5);
    t_write(&T, 1448);
    t_ack(&T, M(6));
    CHECK(t_stats(&T).fast_recovery == 1 && t_info(&T).cwnd < cwnd);
    T.rcv = M(6);
    t_write(&T, 1448);
    t_ack(&T, M(7));
    CHECK(t_stats(&T).fast_recovery == 1);      /* once */
    t_done(&T);
    /* Both copies arrived: no loss. */
    t_init(&T);
    t_slow(&T);
    z = flight(5, 40);
    t_wait(&T, 40);
    t_ack(&T, M(4));
    t_wait(&T, 400);
    t_sack(&T, M(5), 1, (uint32_t[]){ M(4), M(5) });
    T.rcv = M(5);
    t_write(&T, 1448);
    t_ack(&T, M(6));
    CHECK(t_stats(&T).fast_recovery == 0);
    t_done(&T);

    /* New data goes first if there is some, past the congestion window. */
    t_init(&T);
    t_slow(&T);
    z = flight(4, 40);
    T.c->x.cc.cwnd = 4 * 1448;
    t_write(&T, 3000);
    NONE(&T);
    t_wait(&T, 80);
    CHECK(t_next_seg(&T).seq == M(4) && t_stats(&T).tlp == 1 && t_left(&T) == 0);
    /* No second probe without an answer: the timeout is next, counted anew. */
    t_wait(&T, 999);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_next_seg(&T).seq == z && t_stats(&T).rto == 1);
    t_done(&T);
}

/* Before anything was measured the probe comes after a second (7.2), and it
 * needs no measurement at the start of a connection (7.3). */
static void first_probe(void)
{
    t_init(&T);
    t_syn(&T);
    t_wait(&T, 1000);
    t_next_seg(&T);
    t_send(&T, SYN | ACK, T.iss, T.rcv, NULL, 0);
    T.snd = T.iss + 1;
    t_next_seg(&T);
    CHECK(t_info(&T).srtt_us == 0 && t_info(&T).rto_ms == 3000);
    t_write(&T, 100);
    t_next_seg(&T);
    t_wait(&T, 999);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_next_seg(&T).len == 100 && t_stats(&T).tlp == 1);
    t_done(&T);

    /* RACK's clock wraps after 71 minutes: what it knew before a long pause
     * says nothing about what is sent after it. */
    t_init(&T);
    t_slow(&T);
    uint32_t z = flight(4, 40);
    t_wait(&T, 40);
    t_drain(&T);
    t_wait(&T, 45 * 60000);
    T.rcv = z = T.c->una;
    t_write(&T, 5 * 1448);
    T.seen = T.r.ntx;
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(2) });
    t_wait(&T, 15);
    CHECK(t_next_seg(&T).seq == z && t_stats(&T).rto == 0 && T.c->lost == 0);
    t_done(&T);
}

/* What leaves during recovery: 7 for every 10 that arrive (RFC 9937 6.2). */
static void in_proportion(void)
{
    t_init(&T);
    T.ws = 4;
    t_slow(&T);
    T.c->x.cc.cwnd = 40 * 1448;
    uint32_t z = flight(40, 40);
    t_write(&T, 100 * 1448);
    NONE(&T);
    T.seen = T.r.ntx = 0;
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(4) });       /* three let three go, then recovery */
    CHECK(t_info(&T).recovering);
    int before_it = t_left(&T);
    for (int i = 5; i <= 40; i++)
        t_sack(&T, z, 1, (uint32_t[]){ M(1), M(i) });
    int sent = t_left(&T);
    CHECK(before_it >= 1 && before_it <= 3 && sent >= 26 && sent <= 28);
    CHECK(t_info(&T).cwnd <= t_info(&T).ssthresh + 1448);
    t_done(&T);

    /* Most of it lost: no more goes out than arrives (8, the second example). */
    t_init(&T);
    T.ws = 4;
    t_slow(&T);
    T.c->x.cc.cwnd = 20 * 1448;
    z = flight(20, 40);
    T.seen = T.r.ntx = 0;
    t_wait(&T, 40);
    for (int i = 13; i <= 20; i++)
        t_sack(&T, z, 1, (uint32_t[]){ M(12), M(i) });
    CHECK(t_info(&T).recovering && t_left(&T) >= 6 && t_left(&T) <= 8);
    t_done(&T);
}

static void after_timeout(void)
{
    /* RFC 5681 3.1, RFC 9438 4.8: one segment, the threshold at 7/10, and
     * slow start; the threshold stays when it goes off again. */
    t_init(&T);
    t_slow(&T);
    T.c->flags |= F_NODF;               /* no black hole is looked for: another test */
    uint32_t z = flight(10, 40);
    t_wait(&T, 80 + 1000);              /* probe, then timeout */
    struct seg g = { 0 };
    while (t_left(&T))
        g = t_next_seg(&T);
    CHECK(g.seq == z && t_stats(&T).rto == 1 && !(T.c->flags & (F_TLP | F_TLP_RETX)));
    CHECK(t_info(&T).cwnd == 1448 && t_info(&T).ssthresh == 10 * 1448 * 7 / 10);
    t_wait(&T, 2000);
    CHECK(t_stats(&T).rto == 2 && t_info(&T).ssthresh == 10 * 1448 * 7 / 10);
    T.seen = T.r.ntx;
    t_ack(&T, M(1));                    /* all the others were sent long before it */
    CHECK(t_left(&T) == 2 && t_info(&T).recovering);
    t_ack(&T, M(10));
    CHECK(!t_info(&T).recovering);
    t_done(&T);

    /* The last text takes the FIN along, and both have been sent twice. */
    t_init(&T);
    t_slow(&T);
    t_write(&T, 100);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    T.seen = T.r.ntx;                   /* the text went before the FIN was asked for */
    t_wait(&T, 100);
    g = t_next_seg(&T);
    CHECK(t_stats(&T).tlp == 1 && t_stats(&T).rto == 0);
    CHECK(g.len == 100 && (g.flags & FIN) && (g.flags & PSH) && T.c->seg_n == 2);
    CHECK((tcp_seg(T.c, 0)->flags & SEG_RETX) && (tcp_seg(T.c, 1)->flags & SEG_RETX));
    t_ack(&T, T.rcv + 101);
    CHECK(t_info(&T).state == NET_TCP_FIN_WAIT_2);
    t_done(&T);

    /* A peer that throws away what it had confirmed (RFC 2018 8). */
    t_init(&T);
    t_slow(&T);
    z = flight(4, 40);
    t_wait(&T, 40);
    t_sack(&T, z, 1, (uint32_t[]){ M(1), M(4) });
    T.seen = T.r.ntx;
    t_ack(&T, M(1));
    CHECK(T.c->sacked == 3 * 1448);
    t_wait(&T, 1100);
    g = t_next_seg(&T);
    CHECK(g.seq == M(1) && T.c->sacked == 0 && t_stats(&T).reneged == 1);
    T.rcv = z;
    t_drain(&T);
    CHECK(t_info(&T).unsent == 0);
    t_done(&T);

    /* The timer and a late ACK of the first half of a segment. */
    t_init(&T);
    t_slow(&T);
    z = flight(3, 40);
    t_ack(&T, M(1) - 700);
    CHECK(t_info(&T).unacked == 2 * 1448 + 700);
    t_sack(&T, M(1) - 700, 1, (uint32_t[]){ M(1), M(3) });
    t_wait(&T, 2000);
    g = (struct seg){ 0 };
    while (t_left(&T))
        g = t_next_seg(&T);
    CHECK(g.seq == M(1) - 700 && g.len == 700);
    t_ack(&T, M(3));
    CHECK(t_info(&T).unacked == 0);
    t_done(&T);
}

/* One event sends 32 segments at most, the rest follows a millisecond later. */
static void burst(void)
{
    t_init(&T);
    T.ws = 4;
    t_slow(&T);
    T.c->x.cc.cwnd = 1448;
    t_write(&T, 51 * 1448);
    CHECK(t_left(&T) == 1);
    T.seen = T.r.ntx;
    T.c->x.cc.cwnd = 60 * 1448;
    t_ack(&T, T.rcv + 1448);
    CHECK(t_left(&T) == NET_TCP_BURST);
    net_tick(S, NOW);
    CHECK(t_left(&T) == NET_TCP_BURST);
    t_wait(&T, 1);
    CHECK(t_left(&T) == 50);
    t_done(&T);
}

static void without_sack(void)
{
    /* After a timeout everything counts as lost (RFC 5681 3.1). */
    t_init(&T);
    T.sack = 0;
    t_slow(&T);
    T.c->flags |= F_NODF;
    uint32_t y = flight(4, 40);
    t_wait(&T, 10);
    t_ack(&T, y + 1448);
    t_write(&T, 1448);
    t_wait(&T, 1000);
    CHECK(t_stats(&T).rto == 1);
    T.seen = T.r.ntx;
    t_ack(&T, y + 2 * 1448);
    CHECK(t_next_seg(&T).seq == y + 2 * 1448 && t_next_seg(&T).seq == y + 3 * 1448 && !t_left(&T));
    t_done(&T);
    /* RFC 6582: the third duplicate, then one hole per round trip. */
    t_init(&T);
    T.sack = 0;
    t_slow(&T);
    uint32_t z = flight(10, 40);
    t_wait(&T, 40);
    t_ack(&T, z);
    t_ack(&T, z);
    NONE(&T);
    t_ack(&T, z);
    CHECK(t_next_seg(&T).seq == z && t_info(&T).recovering);
    /* What is no duplicate by RFC 5681 2 does not count. */
    for (int i = 0; i < 6; i++)
        t_ack(&T, z);
    CHECK(t_info(&T).recovering);
    T.seen = T.r.ntx;
    t_ack(&T, M(4));                    /* partial: the next hole */
    CHECK(t_next_seg(&T).seq == M(4) && t_info(&T).recovering && t_stats(&T).fast_recovery == 1);
    t_ack(&T, M(10));
    CHECK(!t_info(&T).recovering && t_info(&T).unacked == 0 && t_stats(&T).rto == 0);
    t_done(&T);
    t_init(&T);
    T.sack = 0;
    t_slow(&T);
    z = flight(4, 40);
    for (unsigned i = 0; i < 9; i++) {
        T.wnd = 50000 + i;              /* window updates */
        t_ack(&T, z);
    }
    for (int i = 0; i < 9; i++) {       /* data */
        t_send(&T, ACK, T.snd, z, "x", 1);
        T.snd++;
    }
    CHECK(!t_info(&T).recovering && t_stats(&T).retransmits == 0);
    t_done(&T);
}

/* ---- whole transfers ---- */

static struct pair P;

static uint64_t look = 1;
static uint64_t transfer(const char *name, uint64_t seed, struct sim_link l, unsigned mtu, uint64_t ab, uint64_t ba,
                         uint64_t limit)
{
    pair_init(&P, seed, &l, mtu);
    P.ab.want = ab;
    P.ba.want = ba;
    P.check_every = look;
    pair_open(&P);
    uint64_t t = pair_run(&P, limit);
    int ok = P.ab.got == ab && P.ba.got == ba && !P.ab.bad && !P.ba.bad && !P.err_a && !P.err_b && P.ab.eof && P.ba.eof;
    CHECK(ok);
    if (!ok)
        fprintf(stderr, "%s seed %llu: %llu/%llu %llu/%llu after %llu ms, errors %d %d\n", name,
                (unsigned long long)seed, (unsigned long long)P.ab.got, (unsigned long long)ab,
                (unsigned long long)P.ba.got, (unsigned long long)ba, (unsigned long long)t, P.err_a, P.err_b);
    return t;
}

static void impairments(void)
{
    static const struct { const char *name; struct sim_link l; unsigned mtu; uint32_t ab, ba; int seeds; } v[] = {
        { "clean", { .delay_ms = 10, .bits_per_s = 50000000 }, 1500, 1000000, 300000, 2 },
        { "loss 1%", { .loss = 10, .delay_ms = 10 }, 1500, 600000, 200000, 6 },
        { "loss 10%", { .loss = 100, .delay_ms = 5 }, 1500, 150000, 50000, 6 },
        { "loss 30%", { .loss = 300, .delay_ms = 5 }, 1500, 25000, 10000, 6 },
        { "reordering", { .reorder = 200, .reorder_ms = 15, .delay_ms = 10 }, 1500, 600000, 200000, 6 },
        { "jitter", { .delay_ms = 5, .jitter_ms = 40 }, 1500, 300000, 300000, 6 },
        { "duplication", { .dup = 300, .delay_ms = 5 }, 1500, 600000, 200000, 4 },
        { "corruption", { .corrupt = 50, .delay_ms = 5 }, 1500, 200000, 100000, 6 },
        { "short queue", { .bits_per_s = 5000000, .queue = 8, .delay_ms = 20 }, 1500, 600000, 0, 4 },
        { "everything", { .loss = 30, .dup = 30, .reorder = 50, .corrupt = 20, .delay_ms = 10, .jitter_ms = 10,
                          .reorder_ms = 30, .bits_per_s = 20000000, .queue = 40 }, 1500, 200000, 200000, 10 },
        { "MTU 68", { .loss = 10, .delay_ms = 2 }, 68, 20000, 5000, 3 },
        { "MTU 576", { .loss = 10, .dup = 10, .delay_ms = 5 }, 576, 150000, 50000, 4 },
        { "MTU 9000", { .loss = 10, .delay_ms = 5 }, 9000, 2000000, 500000, 3 },
        { "MTU 65535", { .loss = 5, .delay_ms = 1 }, 65535, 2000000, 500000, 2 },
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++)
        for (int k = 0; k < v[i].seeds; k++) {
            transfer(v[i].name, 100 * i + (uint64_t)k + 1, v[i].l, v[i].mtu, v[i].ab, v[i].ba, 600000);
            pair_free(&P);
        }
}

/* Sequence numbers and timestamps of both ends pass 2^32 on the way. */
static void wrap(void)
{
    for (uint64_t seed = 1; seed <= 6; seed++) {
        struct sim_link l = { .loss = seed & 1 ? 20 : 0, .reorder = seed & 2 ? 50 : 0, .delay_ms = 5, .bits_per_s = 100000000 };
        pair_init(&P, seed, &l, 1500);
        struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
        struct tcp_ep a = { .laddr = IPA(10, 0, 0, 1), .raddr = IPA(10, 0, 0, 2), .lport = 7000, .rport = 80 };
        struct tcp_ep b = { .laddr = a.raddr, .raddr = a.laddr, .lport = 80, .rport = 7000 };
        /* The clocks that lead there. */
        uint32_t ts = tcp_ts_off(SA(&P), &a);
        P.m.now = (uint32_t)(0u - 150u - ts);
        P.m.us = P.m.now * 1000;
        P.m.node[P.a].e.us_off = (uint64_t)(uint32_t)(0u - 200000u - tcp_isn(SA(&P), &a, 0)) * 4;
        P.m.node[P.b].e.us_off = (uint64_t)(uint32_t)(0u - 100000u - tcp_isn(SB(&P), &b, 0)) * 4;
        P.ab.want = 1500000;
        P.ba.want = 800000;
        P.l = t_open(SB(&P), P.m.now);
        CHECK(net_tcp_bind(SB(&P), P.l, NULL, 80) == NET_OK && net_tcp_listen(SB(&P), P.l, 8) == NET_OK);
        P.ca = t_open(SA(&P), P.m.now);
        CHECK(net_tcp_bind(SA(&P), P.ca, NULL, 7000) == NET_OK);
        CHECK(net_tcp_connect(SA(&P), P.ca, &to, 80, P.m.now) == NET_EINPROGRESS);
        CHECK(P.ca->iss > 0xffff0000u - 200000u);
        uint32_t first = (uint32_t)P.m.now + P.ca->ts_off;
        pair_run(&P, 100000);
        CHECK(P.cb && P.cb->iss > 0xffff0000u - 200000u);
        CHECK(P.ab.got == P.ab.want && P.ba.got == P.ba.want && !P.ab.bad && !P.ba.bad);
        CHECK(P.ca->nxt < 0x80000000u && P.cb->nxt < 0x80000000u);
        CHECK(first > 0xfffffe00u && (uint32_t)P.m.now + P.ca->ts_off < 0x80000000u);
        pair_free(&P);
    }
}

/* Small buffers, slow readers, windows that close all the time. */
static void small_windows(void)
{
    for (uint64_t seed = 1; seed <= 8; seed++) {
        struct sim_link l = { .loss = seed & 1 ? 50 : 0, .reorder = seed & 2 ? 100 : 0, .delay_ms = 3 };
        pair_init(&P, seed, &l, 1500);
        P.ab.want = 120000;
        P.ba.want = 60000;
        P.ab.chunk = 700;               /* both programs work in small steps, now and then */
        P.ab.every = 5;
        P.ba.chunk = 5000;
        P.ba.every = 30;
        pair_open(&P);
        net_tcp_set(SB(&P), P.l, NET_TCP_RCVBUF, NET_TCP_BUF_MIN, P.m.now);
        net_tcp_set(SB(&P), P.l, NET_TCP_SNDBUF, NET_TCP_BUF_MIN, P.m.now);
        pair_run(&P, 600000);
        CHECK(P.ab.got == P.ab.want && P.ba.got == P.ba.want && !P.ab.bad && !P.ba.bad);
        pair_free(&P);
    }
}

/* The path's MTU falls while data flows, with and without a router that
 * says so, and so does the interface's. */
static int swallow(void *ctx, int from, const uint8_t *f, uint32_t len)
{
    (void)from;
    return len > *(unsigned *)ctx + 14 && (f[20] & 0x40);       /* only DF: the others are cut on the way */
}
static void mtu_changes(void)
{
    for (int how = 0; how < 3; how++) {
        struct sim_link l = { .loss = 5, .delay_ms = 10, .bits_per_s = 20000000 };
        unsigned small = 1000;
        pair_init(&P, 40 + (uint64_t)how, &l, 1500);
        P.ab.want = 1500000;
        pair_open(&P);
        pair_run(&P, 200);
        CHECK(P.ab.got > 0 && P.ab.got < P.ab.want);
        if (how == 0)
            P.m.link[0].ptb = small;
        if (how == 1) {
            P.m.filter = swallow;
            P.m.filter_ctx = &small;
        }
        if (how == 2)
            net_if_set_mtu(SA(&P), 2, small);
        pair_run(&P, 100000);
        CHECK(P.ab.got == P.ab.want && !P.ab.bad);
        struct net_tcp_stats st = st_of(SA(&P));
        CHECK(how == 2 || st.pmtu_lower >= 1);
        CHECK(P.ca->mss <= small - 40);
        pair_free(&P);
    }
}

/* One or a few segments lost in the middle of a large transfer cost no
 * timeout; reordering costs next to nothing at all. */
struct drop { uint32_t n, at[8], seen; };
static int drop_some(void *ctx, int from, const uint8_t *f, uint32_t len)
{
    struct drop *d = ctx;
    (void)f;
    if (from != 0 || len < 1000)
        return 0;
    d->seen++;
    for (uint32_t i = 0; i < d->n; i++)
        if (d->at[i] == d->seen)
            return 1;
    return 0;
}
static void no_timeouts(void)
{
    static const struct drop v[] = {
        { .n = 1, .at = { 100 } }, { .n = 3, .at = { 100, 101, 102 } }, { .n = 8, .at = { 90, 95, 100, 105, 110, 115, 120, 125 } },
        { .n = 8, .at = { 100, 101, 102, 103, 104, 105, 106, 107 } }, { .n = 2, .at = { 60, 600 } },
        { .n = 1, .at = { 690 } }, { .n = 3, .at = { 688, 689, 690 } },        /* the last ones: a tail loss probe's work */
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        struct sim_link l = { .delay_ms = 20, .bits_per_s = 100000000 };
        struct drop d = v[i];
        pair_init(&P, 7, &l, 1500);
        P.m.filter = drop_some;
        P.m.filter_ctx = &d;
        P.ab.want = 1000000;
        pair_open(&P);
        pair_run(&P, 30000);
        struct net_tcp_stats st = st_of(SA(&P));
        CHECK(P.ab.got == P.ab.want && !P.ab.bad);
        CHECK(st.rto == 0);
        CHECK(st.retransmits >= d.n && st.retransmits <= d.n + 1);   /* what was lost, once, and perhaps a probe */
        pair_free(&P);
    }
    for (uint64_t seed = 1; seed <= 4; seed++) {
        struct sim_link l = { .delay_ms = 20, .reorder = 20, .reorder_ms = 4, .bits_per_s = 100000000 };
        transfer("mild reordering", seed, l, 1500, 2000000, 0, 60000);
        struct net_tcp_stats st = st_of(SA(&P));
        CHECK(st.rto == 0 && st.retransmits <= 4);
        pair_free(&P);
    }
}

/* Two transfers through one bottleneck share it (RFC 9438 5). */
static void fairness(void)
{
    struct sim_link l = { .delay_ms = 20, .bits_per_s = 20000000, .queue = 80 };
    pair_init(&P, 3, &l, 1500);
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    struct net_tcp *lis = t_open(SB(&P), P.m.now), *c[2], *d[2] = { NULL, NULL };
    CHECK(net_tcp_bind(SB(&P), lis, NULL, 80) == NET_OK && net_tcp_listen(SB(&P), lis, 8) == NET_OK);
    struct flow f[2] = { { .want = 1ull << 40, .salt = 1 }, { .want = 1ull << 40, .salt = 2 } };
    int e = 0;
    uint64_t at[2] = { 0, 0 };
    for (int i = 0; i < 2; i++) {
        c[i] = t_open(SA(&P), P.m.now);
        CHECK(net_tcp_connect(SA(&P), c[i], &to, 80, P.m.now) == NET_EINPROGRESS);
        /* The second comes 5 s later, when the first has everything. */
        for (int ms = 0; ms < (i ? 60000 : 5000); ms++) {
            for (int k = 0; k <= i; k++) {
                pump_out(SA(&P), c[k], &f[k], P.m.now, &e);
                if (!d[k])
                    net_tcp_accept(SB(&P), lis, &d[k]);
                if (d[k])
                    pump_in(SB(&P), d[k], &f[k], P.m.now, &e);
            }
            sim_run(&P.m, 1);
            if (i && ms == 20000)
                for (int k = 0; k < 2; k++)
                    at[k] = f[k].got;
        }
        tcp_check(SA(&P));
        tcp_check(SB(&P));
    }
    double x = (double)(f[0].got - at[0]), y = (double)(f[1].got - at[1]);
    double jain = (x + y) * (x + y) / (2 * (x * x + y * y)), used = (x + y) * 8 / 40.0 / 20e6;
    printf("two flows, 20 Mbit/s: %.1f and %.1f Mbit/s, Jain's index %.3f, link used %.0f %%, timeouts %llu\n",
           x * 8 / 40e6, y * 8 / 40e6, jain, used * 100, (unsigned long long)st_of(SA(&P)).rto);
    CHECK(!e && !f[0].bad && !f[1].bad && jain > 0.9 && used > 0.85 && st_of(SA(&P)).rto == 0);
    for (int i = 0; i < 2; i++) {
        net_tcp_abort(SA(&P), c[i], P.m.now);
        net_tcp_close(SA(&P), c[i], P.m.now);
        net_tcp_close(SB(&P), d[i], P.m.now);
    }
    P.l = lis;
    pair_free(&P);
}

/* ECN on both sides and a queue that marks: slower without any loss. */
static void marks(void)
{
    struct sim_link l = { .delay_ms = 10, .bits_per_s = 20000000, .mark = 20, .queue = 200 };
    pair_init(&P, 9, &l, 1500);
    P.ab.want = 5000000;
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    P.l = t_open(SB(&P), P.m.now);
    CHECK(net_tcp_bind(SB(&P), P.l, NULL, 80) == NET_OK && net_tcp_listen(SB(&P), P.l, 8) == NET_OK);
    P.ca = t_open(SA(&P), P.m.now);
    net_tcp_set(SA(&P), P.ca, NET_TCP_ECN, 1, P.m.now);
    CHECK(net_tcp_connect(SA(&P), P.ca, &to, 80, P.m.now) == NET_EINPROGRESS);
    uint64_t t = pair_run(&P, 60000);
    struct net_tcp_stats st = st_of(SA(&P));
    CHECK(P.ab.got == P.ab.want && !P.ab.bad && P.m.queue_drop == 0);
    CHECK(st.ecn_reduced >= 1 && st.retransmits == 0 && t < 2600);
    pair_free(&P);
}

static void speeds(void)
{
    static const struct { const char *name; struct sim_link l; } v[] = {
        { "100 Mbit/s, 20 ms there and back", { .delay_ms = 10, .bits_per_s = 100000000, .queue = 200 } },
        { "the same with 0.1 % lost", { .delay_ms = 10, .bits_per_s = 100000000, .queue = 200, .loss = 1 } },
        { "the same with 1 % lost", { .delay_ms = 10, .bits_per_s = 100000000, .queue = 200, .loss = 10 } },
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        look = 20;
        uint64_t t = transfer(v[i].name, 5, v[i].l, 1500, 20000000, 0, 120000);
        struct net_tcp_stats st = st_of(SA(&P));
        printf("20 MB at %s: %.1f Mbit/s, %llu sent again, %llu timeouts\n", v[i].name, 160000.0 / (double)t,
               (unsigned long long)st.retransmits, (unsigned long long)st.rto);
        CHECK(i || t < 2200);
        pair_free(&P);
    }
}

/* A stack talks to itself: 127.0.0.1, nothing lost although the queue of the
 * loopback holds 64 packets only. */
static void loopback(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    struct net_tcp *l = t_open(r.s, r.now), *c = t_open(r.s, r.now), *d = NULL;
    CHECK(net_tcp_bind(r.s, l, NULL, 80) == NET_OK && net_tcp_listen(r.s, l, 1) == NET_OK);
    CHECK(net_tcp_connect(r.s, c, &lo, 80, r.now) == NET_EINPROGRESS);
    CHECK(net_tcp_accept(r.s, l, &d) == NET_OK && d);
    struct flow f = { .want = 30000000, .salt = 5 };
    int e = 0;
    for (int i = 0; i < 20000 && !f.eof && d; i++) {
        pump_out(r.s, c, &f, r.now, &e);
        pump_in(r.s, d, &f, r.now, &e);
        r.now += i % 4 == 0;
        net_tick(r.s, r.now);
        tcp_check(r.s);
    }
    struct net_stats st = rig_stats(&r);
    CHECK(f.eof && f.got == f.want && !f.bad && !e && !st.loop_dropped && !st_of(r.s).retransmits);
    net_tcp_close(r.s, d, r.now);
    net_tcp_close(r.s, c, r.now);
    net_tcp_close(r.s, l, r.now);
    rig_done(&r);
}

/* For tcpdump, which knows nothing of us (check_pcap.py). */
static void capture(const char *path)
{
    struct sim_link l = { .delay_ms = 5, .loss = 30, .bits_per_s = 50000000 };
    pair_init(&P, 21, &l, 1500);
    if (sim_pcap(&P.m, path)) {
        CHECK(!"the capture can be written");
        return;
    }
    P.ab.want = 300000;
    P.ba.want = 50000;
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    struct net_tcp *no = t_open(SA(&P), P.m.now);
    CHECK(net_tcp_connect(SA(&P), no, &to, 81, P.m.now) == NET_EINPROGRESS);    /* nobody there: RST */
    P.l = t_open(SB(&P), P.m.now);
    CHECK(net_tcp_bind(SB(&P), P.l, NULL, 80) == NET_OK && net_tcp_listen(SB(&P), P.l, 8) == NET_OK);
    P.ca = t_open(SA(&P), P.m.now);
    net_tcp_set(SA(&P), P.ca, NET_TCP_ECN, 1, P.m.now);
    CHECK(net_tcp_connect(SA(&P), P.ca, &to, 80, P.m.now) == NET_EINPROGRESS);
    pair_run(&P, 60000);
    CHECK(P.ab.got == P.ab.want && P.ba.got == P.ba.want);
    CHECK(net_tcp_error(SA(&P), no) == NET_ECONNREFUSED);
    net_tcp_close(SA(&P), no, P.m.now);
    pair_free(&P);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        capture(argv[1]);
        CHECK_DONE("test_tcp_loss (capture)");
    }
    loopback();
    rack();
    tail_loss();
    first_probe();
    in_proportion();
    after_timeout();
    burst();
    without_sack();
    impairments();
    wrap();
    small_windows();
    mtu_changes();
    no_timeouts();
    fairness();
    marks();
    speeds();
    CHECK_DONE("test_tcp_loss");
}
