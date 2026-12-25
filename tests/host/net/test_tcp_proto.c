/* TCP's rules one by one (N2a), by a scripted peer: options, windows,
 * acknowledgements, timers, forged segments, floods, path MTU, ECN, the
 * calls. Our own code. */
#include "tcp_rig.h"

static struct trig T;
#define S (T.r.s)
#define NOW (T.r.now)

/* ---- the handshake's options ---- */

static void raw_syn(const char *hex)
{
    uint8_t o[40];
    size_t n = unhex(hex, o);
    t_from(&T, PEER, T.pport, SYN, 500, 0, o, n, NULL, 0);
}

static void options(void)
{
    t_init(&T);
    t_listen(&T, 100);
    raw_syn("");                                /* nothing offered: nothing used */
    struct seg g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.mss == 1460 && g.ws < 0 && !g.sackok && !g.ts);
    T.pport++;
    raw_syn("0303ff000204ffff");                /* a shift of 255 counts as 14; the list ends early */
    g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.ws >= 0 && !g.ts);
    t_from(&T, PEER, T.pport, ACK, 501, g.seq + 1, NULL, 0, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK);
    CHECK(t_info(&T).mss == 536 && t_info(&T).snd_wnd == 60000u << 14);
    net_tcp_abort(S, T.c, NOW);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_next_seg(&T);
    T.pport++;
    raw_syn("02040001");                        /* one byte per segment? 64 it is */
    g = t_next_seg(&T);
    t_from(&T, PEER, T.pport, ACK, 501, g.seq + 1, NULL, 0, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK && t_info(&T).mss == NET_TCP_MSS_MIN);
    /* Another option of the length of a timestamp is none. */
    T.pport++;
    raw_syn("fd0a0102030405060708" "0101");
    g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && !g.ts);
    /* Nobody has port 0. */
    unsigned pp = T.pport;
    T.pport = 0;
    raw_syn("");
    NONE(&T);
    T.pport = pp;
    /* Broken lists: the segment goes, the listener stays. */
    static const char *bad[] = { "02000000", "02010101", "0204ffff08", "0808ffff", "05ff0000", "03030801" "0802" "0808" };
    uint64_t was = t_stats(&T).rx_bad;
    for (int i = 0; i < 5; i++) {
        T.pport++;
        uint8_t o[40] = { 0 };
        size_t n = unhex(bad[i], o);
        t_from(&T, PEER, T.pport, SYN, 500, 0, o, n / 4 * 4, NULL, 0);
    }
    CHECK(t_stats(&T).rx_bad >= was + 4);
    /* Unknown kinds and SACK blocks on a SYN are passed over. */
    while (t_left(&T))
        t_next_seg(&T);
    T.pport++;
    raw_syn("fd06aabbccdd050a00000001000000020204021c");
    CHECK(t_next_seg(&T).flags == (SYN | ACK));
    t_done(&T);

    /* Every cut and every damaged checksum. */
    t_init(&T);
    t_listen(&T, 4);
    uint8_t s[60], f[100], o[40];
    size_t k = t_opts(&T, SYN, o), n = b_tcp(s, PEER, OUR, 5000, 80, 1, 0, SYN, 1000, o, k, NULL, 0);
    for (size_t cut = 0; cut < n; cut++)
        rig_in(&T.r, f, b_frame_ip(f, PEER, OUR, 6, s, cut, 7, 0));
    for (size_t bit = 0; bit < n * 8; bit++) {
        s[bit / 8] ^= (uint8_t)(1 << bit % 8);
        rig_in(&T.r, f, b_frame_ip(f, PEER, OUR, 6, s, n, 7, 0));
        s[bit / 8] ^= (uint8_t)(1 << bit % 8);
    }
    NONE(&T);
    tcp_check(S);
    /* A SYN to a broadcast address, or from no host (MUST-57). */
    n = b_tcp(s, PEER, IPA(10, 0, 0, 255), 5000, 80, 1, 0, SYN, 1000, o, k, NULL, 0);
    b_eth(f, MAC_ALL, MAC_PEER, 0x0800);
    rig_in(&T.r, f, 14 + b_ip(f + 14, PEER, IPA(10, 0, 0, 255), 6, s, n, 7, 0));
    NONE(&T);
    CHECK(t_stats(&T).rx_bad_checksum > 0);
    t_done(&T);

    /* Window scaling only when both offer it (RFC 7323 2.2), and never on a SYN. */
    t_init(&T);
    T.ws = 7;
    T.wnd = 100;
    t_connect(&T);
    CHECK(t_info(&T).snd_wnd == 100);           /* the SYN-ACK's was not scaled */
    t_ack(&T, T.rcv);
    CHECK(t_info(&T).snd_wnd == 100 << 7);
    t_done(&T);
    t_init(&T);
    T.ws = -1;
    T.sack = 0;
    T.ts = 0;
    t_connect(&T);
    CHECK(t_info(&T).snd_wnd == 60000 && t_info(&T).mss == 1460 && !t_info(&T).sack && !t_info(&T).timestamps);
    t_send(&T, ACK, T.snd + 100, T.rcv, "x", 1);        /* a gap: no SACK for who did not ask */
    g = t_next_seg(&T);
    CHECK(g.flags == ACK && g.nsack == 0 && !g.ts && g.wnd == 65535 && g.ws < 0);
    t_done(&T);
}

/* ---- forged segments (RFC 5961) ---- */

static void blind(void)
{
    t_init(&T);
    t_accept(&T);
    uint32_t wnd = t_info(&T).rcv_wnd;
    /* RST: in the window but not exact is asked back, outside is ignored. */
    t_send(&T, RST, T.snd + 1, 0, NULL, 0);
    struct seg g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    t_send(&T, RST, T.snd + wnd - 1, 0, NULL, 0);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    wnd = t_info(&T).rcv_wnd;                   /* the answers offered more */
    t_send(&T, RST, T.snd - 1, 0, NULL, 0);
    t_send(&T, RST, T.snd + wnd, 0, NULL, 0);
    NONE(&T);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    /* SYN: asked back wherever it is, with and without timestamps. */
    t_send(&T, SYN, T.snd, 0, NULL, 0);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    t_send(&T, SYN | ACK, T.snd + 5000000, T.rcv, NULL, 0);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    T.ts = 0;
    t_send(&T, SYN, 1, 0, NULL, 0);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    T.ts = 1;
    /* At most 10 in 5 s, counted for each connection. */
    for (int i = 0; i < 40; i++)
        t_send(&T, i & 1 ? SYN : RST, T.snd + 9, 0, NULL, 0);
    CHECK(t_left(&T) == 5 && t_stats(&T).challenge == 10);
    while (t_left(&T))
        t_next_seg(&T);
    t_wait(&T, 5000);
    t_send(&T, SYN, T.snd, 0, NULL, 0);
    CHECK(t_left(&T) == 1);
    t_next_seg(&T);

    /* Text with a good number and a wrong ACK (5.2). */
    CHECK(t_write(&T, 100) == 100);
    t_next_seg(&T);
    uint32_t una = T.rcv, nxt = T.rcv + 100, mw = 60000;
    static const struct { int32_t off; int ok; } v[] = { { 1, 0 }, { 0x40000000, 0 }, { -0x7fffffff, 0 } };
    for (int i = 0; i < 3; i++) {
        T.tsval += 1000;        /* nor may its timestamp push PAWS ahead */
        t_send(&T, ACK, T.snd, nxt + (uint32_t)v[i].off, "evil", 4);
        CHECK(t_info(&T).unread == 0);
        WANT(t_next_seg(&T), ACK, nxt, T.snd);
        T.tsval -= 1000;
    }
    t_send(&T, ACK, T.snd, una - mw - 1, "evil", 4);
    CHECK(t_info(&T).unread == 0);
    t_next_seg(&T);
    t_send(&T, ACK, T.snd, una - mw, "good", 4);        /* as old as an honest one can be */
    CHECK(t_info(&T).unread == 4 && t_info(&T).unacked == 100);
    T.snd += 4;
    t_send(&T, 0, T.snd, 0, "none", 4);                 /* no ACK at all */
    CHECK(t_info(&T).unread == 4);
    /* Far beyond the window: answered, but it is no duplicate. */
    while (t_left(&T))
        t_next_seg(&T);
    t_send(&T, ACK, T.snd + 3000000, nxt, "far", 3);
    g = t_next_seg(&T);
    CHECK(g.flags == ACK && g.nsack == 0);
    /* A FIN needs both numbers as well. */
    t_send(&T, FIN | ACK, T.snd, nxt + 7, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_send(&T, FIN | ACK, T.snd + wnd + 1, nxt, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_done(&T);

    /* Two ends that disagree about everything do not talk for ever: pure
     * ACKs out of the window are answered 10 times in 5 s. */
    t_init(&T);
    t_accept(&T);
    for (int i = 0; i < 100; i++)
        t_send(&T, ACK, T.snd - 100000, T.rcv, NULL, 0);
    CHECK(t_left(&T) == 10);
    /* RST with a segment in the wrong place of a reset: exact. */
    t_send(&T, RST, T.snd, 0, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
}

static void paws(void)
{
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd, T.rcv, "ab", 2);
    T.snd += 2;
    T.tsval--;
    t_send(&T, ACK, T.snd, T.rcv, "cd", 2);             /* older than the last: an old copy */
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    CHECK(t_info(&T).unread == 2 && t_stats(&T).paws == 1);
    t_send(&T, ACK, T.snd, T.rcv, NULL, 0);             /* without text as well */
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    S->tcp.st.paws = 1;
    T.ts = 0;
    t_send(&T, ACK, T.snd, T.rcv, "cd", 2);             /* none where one was agreed */
    NONE(&T);
    CHECK(t_info(&T).unread == 2 && t_stats(&T).no_timestamp == 1);
    T.ts = 1;
    /* RST is not subject to it (RFC 7323 5.2). Tested last. */
    T.tsval = 5000 + 0x7fffffffu;                       /* as far ahead as can be */
    t_send(&T, ACK, T.snd, T.rcv, "cd", 2);
    T.snd += 2;
    CHECK(t_info(&T).unread == 4);
    T.tsval += 0x7fffffff;                              /* over the wrap */
    t_send(&T, ACK, T.snd, T.rcv, "ef", 2);
    T.snd += 2;
    CHECK(t_info(&T).unread == 6);
    t_ack(&T, T.rcv);
    while (t_left(&T))
        t_next_seg(&T);
    /* What is echoed: the earliest not yet acknowledged (4.3 A). */
    uint32_t first = ++T.tsval;
    t_wait(&T, 100);
    T.tsval = first;
    t_send(&T, ACK, T.snd, T.rcv, "g", 1);
    T.snd++;
    T.tsval = first + 7;
    t_send(&T, ACK, T.snd, T.rcv, "h", 1);
    T.snd++;
    struct seg g = t_next_seg(&T);
    CHECK(g.ack == T.snd && g.tsecr == first);
    /* ... behind a gap the one that last moved RCV.NXT (4.3 B), then the one that fills it (C). */
    T.tsval = first + 20;
    t_send(&T, ACK, T.snd + 1, T.rcv, "j", 1);
    g = t_next_seg(&T);
    CHECK(g.tsecr == first + 7 || g.tsecr == first);
    T.tsval = first + 30;
    t_send(&T, ACK, T.snd, T.rcv, "i", 1);
    T.snd += 2;
    g = t_next_seg(&T);
    CHECK(g.ack == T.snd && g.tsecr == first + 30);
    /* After 24 days of silence an old timestamp counts for nothing (5.5). */
    T.tsval -= 1000;
    t_wait(&T, 24ull * 86400000);
    T.tsval = first - 1000;
    t_send(&T, ACK, T.snd, T.rcv, "k", 1);
    CHECK(t_stats(&T).paws == 2);
    t_wait(&T, 86400000 + 1000);
    T.tsval = first - 1000;
    t_send(&T, ACK, T.snd, T.rcv, "k", 1);
    T.snd++;
    CHECK(t_stats(&T).paws == 2);
    T.tsval = first - 5000;
    t_send(&T, RST, T.snd, 0, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
}

/* ---- receiving ---- */

static void receive_window(void)
{
    static uint8_t d[1460], buf[NET_TCP_BUF_MAX];
    memset(d, 7, sizeof(d));
    t_init(&T);
    t_listen(&T, 4);
    net_tcp_set(S, T.l, NET_TCP_RCVBUF, 20000, NOW);
    t_accept(&T);
    CHECK(t_info(&T).rcv_wnd == 20000);
    uint32_t edge = T.snd + 20000;
    /* Nobody reads: the right edge stands still, the window shrinks to 0. */
    while (T.snd + 1448 <= edge) {
        t_send(&T, ACK, T.snd, T.rcv, d, 1448);
        T.snd += 1448;
        while (t_left(&T)) {
            struct seg g = t_next_seg(&T);
            CHECK(g.ack + g.wnd == edge);
        }
    }
    /* More than fits is cut at the edge. */
    t_send(&T, ACK, T.snd, T.rcv, d, 1448);
    struct seg g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, edge);
    CHECK(g.wnd == 0 && t_info(&T).unread == 20000);
    t_send(&T, FIN | ACK, edge - 100, T.rcv, d, 200);   /* and so is a FIN behind it */
    WANT(t_next_seg(&T), ACK, T.rcv, edge);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    T.snd = edge;
    /* A probe of the closed window: refused and answered. */
    t_send(&T, ACK, T.snd, T.rcv, d, 1);
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, edge);
    CHECK(g.wnd == 0);
    /* ... whose ACKs count that byte, and are still heard. */
    CHECK(t_write(&T, 50) == 50);
    t_next_seg(&T);
    t_send(&T, ACK, T.snd + 1, T.rcv + 50, NULL, 0);
    CHECK(t_info(&T).unacked == 0);
    T.rcv += 50;
    /* Reading a little says nothing (silly windows), a segment's worth does. */
    CHECK(net_tcp_recv(S, T.c, buf, 1000, 0, NOW) == 1000);
    NONE(&T);
    CHECK(net_tcp_recv(S, T.c, buf, 1000, 0, NOW) == 1000);
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, edge);
    CHECK(g.wnd == 2000);
    CHECK(net_tcp_recv(S, T.c, buf, 1000, 0, NOW) == 1000);
    NONE(&T);                                   /* it has something to go on with */
    CHECK(net_tcp_recv(S, T.c, buf, 2000, 0, NOW) == 2000);
    g = t_next_seg(&T);
    CHECK(g.wnd == 5000);
    CHECK(net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW) == 15000);
    g = t_next_seg(&T);
    CHECK(g.wnd == 20000 && t_info(&T).mem < 700);
    /* A FIN takes no room: accepted with the window closed. */
    for (uint32_t n = 0; n < 20000; n += 1000, T.snd += 1000)
        t_send(&T, ACK, T.snd, T.rcv, d, 1000);
    CHECK(t_info(&T).rcv_wnd == 0);
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSE_WAIT);
    t_done(&T);

    /* A large window is scaled. The edge goes back by less than a unit of the
     * scale at most (RFC 7323 2.4), and what was offered is still taken. */
    t_init(&T);
    t_accept(&T);
    uint32_t last = 0;
    for (int i = 1; i < 20; i += 2) {   /* once something was read there is room to round up */
        t_send(&T, ACK, T.snd, T.rcv, d, (size_t)i);
        t_send(&T, ACK, T.snd + (uint32_t)i, T.rcv, d, 2);
        T.snd += (uint32_t)i + 2;
        g = t_next_seg(&T);
        CHECK(i < 5 || !before(g.ack + (g.wnd << 3), last));
        last = g.ack + (g.wnd << 3);
        CHECK(net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW) == i + 2);
    }
    last = 0;
    for (int i = 0; i < 600; i++) {
        uint32_t n = 1 + (uint32_t)i * 7 % 1400;
        t_send(&T, ACK, T.snd, T.rcv, d, n);
        T.snd += n;
        while (t_left(&T) && T.seen < TX_KEEP) {
            g = t_next_seg(&T);
            uint32_t e = g.ack + (g.wnd << 3);
            CHECK(!last || !before(e, last - 7));
            last = !last || after(e, last) ? e : last;
        }
        if (i % 50 == 49)
            net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW);
        T.seen = 0;
        rig_clear(&T.r);
    }
    t_done(&T);

    /* SHUT_RD: what is there and what comes is acknowledged and gone. */
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd, T.rcv, d, 1000);
    T.snd += 1000;
    CHECK(net_tcp_shutdown(S, T.c, NET_TCP_SHUT_RD, NOW) == NET_OK);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    CHECK(net_tcp_recv(S, T.c, buf, 10, 0, NOW) == 0);
    t_send(&T, ACK, T.snd, T.rcv, d, 1000);
    t_send(&T, ACK, T.snd + 1000, T.rcv, d, 1000);
    T.snd += 2000;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(g.wnd << 3 >= 65536 && t_info(&T).unread == 0 && t_info(&T).mem < 700);
    t_done(&T);
}

static void out_of_order(void)
{
    static uint8_t d[8000], buf[8000];
    for (size_t i = 0; i < sizeof(d); i++)
        d[i] = (uint8_t)(i * 7 + i / 256);
    t_init(&T);
    t_accept(&T);
    uint32_t z = T.snd;
#define PIECE(a, b) t_send(&T, ACK, z + (a), T.rcv, d + (a), (b) - (a))
    /* RFC 2018 7 and 2883 4.1.3: the newest piece first, at most three with timestamps. */
    PIECE(1000, 1500);
    struct seg g = t_next_seg(&T);
    CHECK(g.ack == z && g.nsack == 1 && g.sack[0][0] == z + 1000 && g.sack[0][1] == z + 1500);
    PIECE(2000, 2500);
    g = t_next_seg(&T);
    CHECK(g.nsack == 2 && g.sack[0][0] == z + 2000 && g.sack[1][0] == z + 1000);
    PIECE(3000, 3500);
    PIECE(4000, 4500);
    t_next_seg(&T);
    g = t_next_seg(&T);
    CHECK(g.nsack == 3 && g.sack[0][0] == z + 4000 && g.sack[1][0] == z + 3000 && g.sack[2][0] == z + 2000);
    PIECE(4500, 5000);                          /* grows one */
    g = t_next_seg(&T);
    CHECK(g.nsack == 3 && g.sack[0][0] == z + 4000 && g.sack[0][1] == z + 5000 && g.sack[1][0] == z + 3000);
    PIECE(4500, 5000);                          /* a duplicate is told first, then the piece it lies in */
    g = t_next_seg(&T);
    CHECK(g.nsack == 3 && g.sack[0][0] == z + 4500 && g.sack[0][1] == z + 5000 && g.sack[1][0] == z + 4000
          && g.sack[1][1] == z + 5000);
    PIECE(1400, 2100);                          /* joins two, overlapping both */
    g = t_next_seg(&T);
    CHECK(g.sack[0][0] == z + 1000 && g.sack[0][1] == z + 2500);
    PIECE(0, 1200);                             /* fills the gap, overlapping */
    g = t_next_seg(&T);
    CHECK(g.ack == z + 2500 && t_info(&T).unread == 2500);
    PIECE(500, 1000);                           /* old: told below the ACK */
    g = t_next_seg(&T);
    CHECK(g.ack == z + 2500 && g.sack[0][0] == z + 500 && g.sack[0][1] == z + 1000);
    PIECE(2000, 3000);                          /* half old, fills the next gap */
    g = t_next_seg(&T);
    CHECK(g.ack == z + 3500 && g.sack[0][0] == z + 2000 && g.sack[0][1] == z + 2500);
    /* FIN behind a gap waits for its text. */
    t_send(&T, FIN | ACK, z + 5000, T.rcv, d + 5000, 100);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    PIECE(3500, 4000);
    t_send(&T, FIN | ACK, z + 5000, T.rcv, d + 5000, 100);
    CHECK(t_state(&T) == NET_TCP_CLOSE_WAIT);
    CHECK(net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW) == 5100 && !memcmp(buf, d, 5100));
    t_done(&T);

    /* Every other byte: the list of pieces is bounded, and what does not go
     * into it is not claimed. */
    t_init(&T);
    t_accept(&T);
    z = T.snd;
    for (uint32_t i = 1; i < 400; i += 2)
        PIECE(i, i + 1);
    CHECK(T.c->ooo->n == NET_TCP_RANGES && t_stats(&T).ooo_dropped == 200 - NET_TCP_RANGES);
    CHECK(t_info(&T).mem < 700 + 512 + 4096);
    PIECE(0, 1000);
    CHECK(t_info(&T).unread == 1000 && !T.c->ooo);
    CHECK(net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW) == 1000 && !memcmp(buf, d, 1000));
    t_done(&T);

    /* Random pieces against a model. */
    uint64_t rng = 5;
    for (int round = 0; round < 60; round++) {
        static uint8_t have[8000];
        memset(have, 0, sizeof(have));
        t_init(&T);
        t_accept(&T);
        z = T.snd;
        uint32_t next = 0;
        for (int i = 0; i < 400 && next < 6000; i++) {
            uint32_t a = (uint32_t)(t_next(&rng) % 6000), n = 1 + (uint32_t)(t_next(&rng) % 700);
            if (i % 8 == 0)
                a = next;
            if (a + n > 6000)
                n = 6000 - a;
            PIECE(a, a + n);
            memset(have + a, 1, n);
            while (next < 6000 && have[next])
                next++;
            CHECK(t_info(&T).unread == next);
            while (t_left(&T)) {
                g = t_next_seg(&T);
                for (int k = 0; k < g.nsack; k++) {
                    CHECK(before(g.sack[k][0], g.sack[k][1]));
                    for (uint32_t q = g.sack[k][0]; q != g.sack[k][1]; q++)
                        if (!have[q - z])
                            CHECK(!"a block claims what never came");
                }
            }
            T.seen = 0;
            rig_clear(&T.r);
        }
        CHECK(net_tcp_recv(S, T.c, buf, sizeof(buf), 0, NOW) == next && !memcmp(buf, d, next));
        t_done(&T);
    }
#undef PIECE
}

/* What is next in line goes before pieces behind a gap (RFC 2018 8). */
static void give_way(void)
{
    static uint8_t d[1448], buf[1448];
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd + 5000, T.rcv, d, 1000);
    CHECK(T.c->ooo && T.c->rx.chunks == 1);
    size_t max = S->tcp.shared_max;
    S->tcp.shared_max = S->tcp.shared;          /* others have taken the rest */
    memset(d, 9, sizeof(d));
    t_send(&T, ACK, T.snd, T.rcv, d, 1448);
    CHECK(!T.c->ooo && t_info(&T).unread == 1448 && t_stats(&T).renege == 1);
    /* Its own minimum is enough to send, too: text is taken only if it can go. */
    S->tcp.shared_max = S->tcp.shared;
    CHECK(t_write(&T, 9000) == 4064 && t_info(&T).unacked == 2 * 1448);
    CHECK(net_tcp_recv(S, T.c, buf, 1448, 0, NOW) == 1448 && !memcmp(buf, d, 1448));
    S->tcp.shared_max = max;
    t_done(&T);

    /* The same in the middle of a segment: a part had a place already. A FIN
     * counts only once all text before it could be kept. */
    static uint8_t e[6000], got[6000];
    for (size_t i = 0; i < sizeof(e); i++)
        e[i] = (uint8_t)(i * 5 + 1);
    t_init(&T);
    t_accept(&T);
    uint32_t z = T.snd;
    t_send(&T, ACK, z, T.rcv, e, 1400);
    t_send(&T, ACK, z + 1400, T.rcv, e + 1400, 1400);
    t_send(&T, ACK, z + 9000, T.rcv, e, 100);
    max = S->tcp.shared_max;
    S->tcp.shared_max = S->tcp.shared;
    t_send(&T, ACK, z + 2800, T.rcv, e + 2800, 1448);
    CHECK(!T.c->ooo && t_info(&T).unread == 4248);
    S->tcp.shared_max = S->tcp.shared;
    for (uint32_t at = 4248; at < 8448; at += 1400)     /* to the end of the second chunk */
        t_send(&T, ACK, z + at, T.rcv, d, 1400);
    CHECK(t_info(&T).unread == 8128);
    t_send(&T, FIN | ACK, z + 8128, T.rcv, d, 100);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && t_info(&T).unread == 8128);
    CHECK(net_tcp_recv(S, T.c, got, 4248, 0, NOW) == 4248 && !memcmp(got, e, 4248));
    S->tcp.shared_max = max;
    t_done(&T);
}

static void delayed_acks(void)
{
    static uint8_t d[1460];
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd, T.rcv, d, 1448);
    T.snd += 1448;
    NONE(&T);
    t_wait(&T, NET_TCP_DELACK_MS - 1);
    NONE(&T);
    t_wait(&T, 1);                              /* under half a second (MUST-40) */
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    for (int i = 0; i < 2; i++, T.snd += 1448)
        t_send(&T, ACK, T.snd, T.rcv, d, 1448);
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);    /* every second one at once (SHLD-19) */
    t_send(&T, ACK, T.snd, T.rcv, d, 100);
    T.snd += 100;
    CHECK(t_write(&T, 10) == 10);               /* it rides on data */
    WANT(t_next_seg(&T), ACK | PSH, T.rcv, T.snd);
    t_ack(&T, T.rcv + 10);
    t_wait(&T, 1000);
    NONE(&T);
    t_done(&T);
}

/* ---- sending ---- */

static void nagle(void)
{
    t_init(&T);
    t_accept(&T);
    CHECK(t_write(&T, 10) == 10);               /* nothing on its way: goes */
    struct seg g = t_next_seg(&T);
    CHECK(g.len == 10 && (g.flags & PSH) && g.ecn == 0);
    CHECK(t_write(&T, 10) == 10 && t_write(&T, 20) == 20);
    NONE(&T);                                   /* waits (SHLD-7) */
    CHECK(t_write(&T, 1448) == 1448);           /* a full one goes */
    g = t_next_seg(&T);
    CHECK(g.len == 1448 && !(g.flags & PSH));
    NONE(&T);
    T.rcv += 10;
    t_ack(&T, T.rcv);
    NONE(&T);
    T.rcv += 1448;
    t_ack(&T, T.rcv);
    g = t_next_seg(&T);
    CHECK(g.len == 30 && (g.flags & PSH));      /* the rest, together */
    CHECK(t_write(&T, 5) == 5);
    NONE(&T);
    CHECK(net_tcp_set(S, T.c, NET_TCP_NODELAY, 1, NOW) == NET_OK);      /* MUST-17 */
    CHECK(t_next_seg(&T).len == 5);
    CHECK(t_write(&T, 5) == 5 && t_next_seg(&T).len == 5);
    T.rcv += 40;
    t_ack(&T, T.rcv);
    /* more: held back even with nothing on its way, but not for ever. */
    CHECK(net_tcp_send(S, T.c, "abc", 3, 1, NOW) == 3);
    NONE(&T);
    CHECK(net_tcp_send(S, T.c, "def", 3, 0, NOW) == 3);
    CHECK(t_next_seg(&T).len == 6);
    T.rcv += 6;
    t_ack(&T, T.rcv);
    net_tcp_send(S, T.c, "abc", 3, 1, NOW);
    t_wait(&T, 199);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_next_seg(&T).len == 3);
    T.rcv += 3;
    t_ack(&T, T.rcv);
    net_tcp_send(S, T.c, "abc", 3, 1, NOW);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    g = t_next_seg(&T);
    CHECK(g.len == 3 && (g.flags & FIN));
    t_done(&T);

    /* With something on its way the rest of a small window waits (Nagle's part
     * of the rule), unless the program wants it otherwise. */
    t_init(&T);
    T.wnd = 1500;
    t_accept(&T);
    CHECK(t_write(&T, 100) == 100 && t_next_seg(&T).len == 100);
    CHECK(t_write(&T, 5000) == 5000);
    NONE(&T);
    net_tcp_set(S, T.c, NET_TCP_NODELAY, 1, NOW);
    CHECK(t_next_seg(&T).len == 1400);
    t_done(&T);

    /* A window smaller than a segment (3.8.6.2.1): half of the largest seen
     * may go, less waits for the override. */
    t_init(&T);
    T.wnd = 2000;
    t_accept(&T);
    CHECK(t_write(&T, 5000) == 5000);
    CHECK(t_next_seg(&T).len == 1448);
    NONE(&T);                                   /* 552 are free: silly */
    T.rcv += 1448;
    T.wnd = 900;
    t_ack(&T, T.rcv);
    NONE(&T);
    T.wnd = 1000;
    t_ack(&T, T.rcv);
    CHECK(t_next_seg(&T).len == 1000);
    T.rcv += 1000;
    T.wnd = 300;
    t_ack(&T, T.rcv);
    NONE(&T);
    t_wait(&T, 999);
    NONE(&T);
    t_wait(&T, 1);                              /* rule 4 */
    CHECK(t_next_seg(&T).len == 300);
    t_done(&T);
}

/* RFC 6298 computed apart from the stack, in floating point. */
struct ref { double srtt, var; int have; };
static double ref_rto(struct ref *r, double rtt)
{
    if (!r->have) {
        r->srtt = rtt;
        r->var = rtt / 2;
        r->have = 1;
    } else {
        double e = r->srtt > rtt ? r->srtt - rtt : rtt - r->srtt;
        r->var = 0.75 * r->var + 0.25 * e;
        r->srtt = 0.875 * r->srtt + 0.125 * rtt;
    }
    double rto = r->srtt + (4 * r->var > 1 ? 4 * r->var : 1);
    return rto < 1000 ? 1000 : rto > 60000 ? 60000 : rto;
}

static void rto_formula(void)
{
    for (int ts = 0; ts < 2; ts++) {
        t_init(&T);
        T.ts = ts;
        T.sack = 0;             /* no tail loss probes: the timer alone */
        struct ref r = { 0 };
        t_syn(&T);
        t_wait(&T, 400);
        t_send(&T, SYN | ACK, T.iss, T.rcv, NULL, 0);
        T.snd = T.iss + 1;
        t_next_seg(&T);
        double want = ref_rto(&r, 400);
        CHECK(t_info(&T).rto_ms == (unsigned)(want + 0.999));
        static const unsigned rtt[] = { 300, 500, 900, 1500, 1500, 1500, 200, 200, 200, 3000, 2500, 100, 100 };
        for (size_t i = 0; i < sizeof(rtt) / sizeof(rtt[0]); i++) {
            CHECK(t_write(&T, 100) == 100);
            t_next_seg(&T);
            if (rtt[i] > t_info(&T).rto_ms)
                break;
            t_wait(&T, rtt[i] - 1);
            NONE(&T);
            t_wait(&T, 1);
            T.seen = T.r.ntx;
            T.rcv += 100;
            t_ack(&T, T.rcv);
            want = ref_rto(&r, rtt[i]);
            double got = t_info(&T).rto_ms;
            CHECK(got - want < 2.5 && want - got < 1.5);
            T.seen = 0;
            rig_clear(&T.r);
        }
        t_done(&T);
    }

    /* 5.4 to 5.6: when it goes off, again after twice the time, up to 60 s. */
    t_init(&T);
    T.sack = 0;
    T.ts = 0;
    t_connect(&T);
    net_tcp_set(S, T.c, NET_TCP_USER_TIMEOUT, 0, NOW);
    CHECK(t_write(&T, 3000) == 3000);
    uint32_t una = T.rcv;
    CHECK(t_next_seg(&T).len == 1460 && t_next_seg(&T).len == 1460 && t_left(&T) == 0);
    uint64_t wait = 1000;
    for (int i = 0; i < 12; i++) {
        t_wait(&T, wait - 1);
        NONE(&T);
        t_wait(&T, 1);
        struct seg g = t_next_seg(&T);
        CHECK(g.seq == una && g.len == 1460);   /* the first only */
        NONE(&T);
        wait = wait * 2 < 60000 ? wait * 2 : 60000;
    }
    CHECK(t_info(&T).retries == 12 && t_info(&T).cwnd == t_info(&T).mss);
    /* Karn: the ACK of what went twice is no sample; the timer stays backed
     * off until something new is measured. */
    T.rcv += 1460;
    t_wait(&T, 7);
    t_ack(&T, T.rcv);
    CHECK(t_info(&T).rto_ms == 60000 && t_info(&T).retries == 0);
    CHECK(T.c->rto_at == NOW + 60000);          /* 5.3: it starts over */
    CHECK(t_next_seg(&T).seq == T.rcv);
    T.rcv += 1460;
    t_ack(&T, T.rcv);
    CHECK(t_info(&T).rto_ms == 60000);
    CHECK(t_next_seg(&T).len == 80);            /* new data */
    t_wait(&T, 10);
    T.rcv += 80;
    t_ack(&T, T.rcv);
    CHECK(t_info(&T).rto_ms == 1000);
    t_done(&T);

    /* The timer that starts over does so with the new value. */
    t_init(&T);
    T.sack = 0;
    t_connect(&T);
    t_write(&T, 1448 * 3);
    t_wait(&T, 900);
    t_ack(&T, T.rcv + 1448);
    CHECK(t_info(&T).rto_ms > 1000 && T.c->rto_at == NOW + t_info(&T).rto_ms);
    t_done(&T);

    /* With timestamps the echo says which copy it was (RFC 6298 3). */
    t_init(&T);
    T.sack = 0;
    t_connect(&T);
    CHECK(t_write(&T, 100) == 100);
    t_next_seg(&T);
    t_wait(&T, 3000);
    t_next_seg(&T);
    t_next_seg(&T);                             /* the third copy, 3000 ms after the first */
    t_wait(&T, 50);
    t_ack(&T, T.rcv + 100);
    CHECK(t_info(&T).rto_ms == 1000 && t_info(&T).srtt_us < 60000);
    t_done(&T);

    /* The handshake is a measurement for the side that was called as well,
     * unless its SYN-ACK went twice. */
    for (int twice = 0; twice < 2; twice++) {
        t_init(&T);
        t_listen(&T, 1);
        t_send(&T, SYN, T.iss, 0, NULL, 0);
        struct seg g = t_next_seg(&T);
        if (twice) {
            t_send(&T, SYN, T.iss, 0, NULL, 0);
            t_next_seg(&T);
        }
        t_wait(&T, 300);
        t_send(&T, ACK, T.iss + 1, g.seq + 1, NULL, 0);
        CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK);
        CHECK(t_info(&T).srtt_us == (twice ? 0 : 300000) && t_info(&T).cwnd == (twice ? 1448 : 14480));
        t_done(&T);
    }

    /* 5.7: after a SYN sent twice 3 s, and one segment to begin with. */
    t_init(&T);
    t_syn(&T);
    t_wait(&T, 1000);
    CHECK(t_next_seg(&T).flags == SYN);
    t_send(&T, SYN | ACK, T.iss, T.rcv, NULL, 0);
    CHECK(t_info(&T).rto_ms == 3000 && t_info(&T).cwnd == 1448);
    t_done(&T);
    t_init(&T);
    t_connect(&T);
    CHECK(t_info(&T).cwnd == 14480);            /* RFC 6928 */
    /* A window nobody has used for longer than an RTO is not trusted (RFC
     * 5681 4.1); one in use is. */
    T.c->x.cc.cwnd = 50000;
    for (int i = 0; i < 5; i++) {
        t_write(&T, 1448);
        t_wait(&T, 5);
        t_drain(&T);
        t_wait(&T, 400);
    }
    CHECK(t_info(&T).cwnd >= 50000);
    t_wait(&T, 700);
    t_write(&T, 1448);
    CHECK(t_info(&T).cwnd == 14480);
    t_done(&T);
}

static void syn_timeout(void)
{
    /* At 1, 3, 7, 15, 31, 63 and 123 s, and the end after 180 (MUST-23). */
    t_init(&T);
    struct seg g = t_syn(&T);
    uint64_t start = NOW;
    static const unsigned at[] = { 1, 3, 7, 15, 31, 63, 123 };
    for (int i = 0; i < 7; i++) {
        t_wait(&T, at[i] * 1000 - (NOW - start) - 1);
        NONE(&T);
        t_wait(&T, 1);
        struct seg h = t_next_seg(&T);
        CHECK(h.flags == SYN && h.seq == g.seq && h.mss == g.mss && h.ws == g.ws);
    }
    t_wait(&T, 180000 - 123000 - 1);
    CHECK(t_state(&T) == NET_TCP_SYN_SENT);
    t_wait(&T, 1);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ETIMEDOUT);
    NONE(&T);
    t_done(&T);
    /* What ICMP said on the way is told in the end. */
    t_init(&T);
    t_syn(&T);
    net_tcp_set(S, T.c, NET_TCP_USER_TIMEOUT, 5000, NOW);
    uint8_t q[28], m[64], f[128];
    memcpy(q, T.r.tx[0].f + 14, 28);
    rig_in(&T.r, f, b_frame_ip(f, PEER, OUR, 1, m, b_icmp(m, 3, 1, 0, q, 28), 1, 0));
    CHECK(t_state(&T) == NET_TCP_SYN_SENT && t_info(&T).soft_error == NET_EHOSTUNREACH);
    t_wait(&T, 7000);
    CHECK(net_tcp_error(S, T.c) == NET_EHOSTUNREACH);
    t_done(&T);
}

static void zero_window(void)
{
    t_init(&T);
    t_accept(&T);
    T.wnd = 0;
    t_ack(&T, T.rcv);
    CHECK(t_write(&T, 3000) == 3000);
    NONE(&T);
    /* The first probe after an RTO, then twice the time each (SHLD-29, 30). */
    uint64_t wait = 1000;
    for (int i = 0; i < 10; i++) {
        t_wait(&T, wait - 1);
        NONE(&T);
        t_wait(&T, 1);
        struct seg g = t_next_seg(&T);
        CHECK(g.seq == T.rcv && g.len == 1);
        t_ack(&T, T.rcv);                       /* still closed */
        NONE(&T);
        wait = wait * 2 < 60000 ? wait * 2 : 60000;
    }
    /* As long as it answers we stay (MUST-37), and it is no congestion. */
    for (int i = 0; i < 30; i++) {
        t_wait(&T, 60000);
        T.seen = T.r.ntx;
        t_ack(&T, T.rcv);
    }
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && t_stats(&T).rto == 0 && t_info(&T).cwnd >= 14480);
    CHECK(t_stats(&T).probes == 40);
    /* It opens, and the news arrives by itself. */
    T.seen = T.r.ntx = 0;
    T.wnd = 60000;
    t_ack(&T, T.rcv);
    uint32_t n = 0;
    for (struct seg g; t_left(&T); n += g.len)
        g = t_next_seg(&T);
    CHECK(n == 1 + 1448 * 2 && !t_info(&T).recovering);
    t_drain(&T);
    CHECK(t_info(&T).unsent == 0);

    /* The news is lost: the next probe brings it (the deadlock of 3.8.6.1). */
    T.wnd = 0;
    t_ack(&T, T.rcv);
    CHECK(t_write(&T, 100) == 100);
    T.seen = T.r.ntx = 0;
    t_wait(&T, 1000);
    CHECK(t_next_seg(&T).len == 1);
    T.wnd = 60000;                              /* it opened meanwhile and took the byte */
    t_ack(&T, T.rcv + 1);
    struct seg g = t_next_seg(&T);
    CHECK(g.seq == T.rcv + 1 && g.len == 99);
    T.rcv += 100;
    t_ack(&T, T.rcv);
    /* A FIN waits like a byte, and probes like one. */
    T.wnd = 0;
    t_ack(&T, T.rcv);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    NONE(&T);
    t_wait(&T, 1000);
    g = t_next_seg(&T);
    CHECK((g.flags & FIN) && g.seq == T.rcv && !g.len);
    t_done(&T);

    /* No answer at all: the user timeout counts. */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_USER_TIMEOUT, 100000, NOW);
    T.wnd = 0;
    t_ack(&T, T.rcv);
    t_write(&T, 100);
    t_wait(&T, 99000);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_wait(&T, 62000);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ETIMEDOUT);
    t_done(&T);

    /* A window that shrinks under what is out (MUST-34, SHLD-16): sent again
     * by the timer, nothing new. */
    t_init(&T);
    T.sack = 0;
    t_accept(&T);
    t_write(&T, 8000);
    while (t_left(&T))
        t_next_seg(&T);
    T.wnd = 100;
    T.rcv += 1448;
    t_ack(&T, T.rcv);
    NONE(&T);
    t_wait(&T, 1000);
    g = t_next_seg(&T);
    CHECK(g.seq == T.rcv && g.len == 1448);
    T.wnd = 60000;
    t_drain(&T);
    CHECK(t_info(&T).unsent == 0);
    t_done(&T);

    /* Closed under what is out: the timer asks, and it is no congestion. */
    t_init(&T);
    T.sack = 0;
    t_accept(&T);
    t_write(&T, 1448 * 5);
    T.wnd = 0;
    t_ack(&T, T.rcv);
    t_wait(&T, 1500);
    CHECK(t_info(&T).retries == 1 && t_stats(&T).rto == 0 && t_info(&T).cwnd >= 14480);
    t_done(&T);

    /* Closed by the program against a window that never opens: given up. */
    t_init(&T);
    t_accept(&T);
    T.wnd = 0;
    t_ack(&T, T.rcv);
    t_write(&T, 100);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    for (int i = 0; i < 20; i++) {
        t_wait(&T, 10000);
        t_ack(&T, T.rcv);
    }
    struct net_tcp_usage u;
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1);
    t_done(&T);
}

static void timeouts(void)
{
    /* Data nobody acknowledges: 5 minutes, or what the program says. */
    for (int k = 0; k < 2; k++) {
        t_init(&T);
        t_accept(&T);
        uint32_t lim = k ? 7000 : NET_TCP_USER_MS;
        if (k)
            CHECK(net_tcp_set(S, T.c, NET_TCP_USER_TIMEOUT, lim, NOW) == NET_OK);
        t_write(&T, 10);
        t_wait(&T, lim - 1);
        CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
        t_wait(&T, 1);
        CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ETIMEDOUT);
        t_done(&T);
    }
    /* Keepalive: off unless asked for (MUST-25). */
    t_init(&T);
    t_accept(&T);
    t_wait(&T, 86400000);
    NONE(&T);
    CHECK(net_tcp_set(S, T.c, NET_TCP_KEEPALIVE, 1, NOW) == NET_OK);
    t_ack(&T, T.rcv);
    t_wait(&T, 7199999);                        /* no less than two hours (MUST-28) */
    NONE(&T);
    t_wait(&T, 1);
    struct seg g = t_next_seg(&T);
    CHECK(g.flags == ACK && g.seq == T.rcv - 1 && g.ack == T.snd && g.len == 0);
    t_ack(&T, T.rcv);                           /* alive */
    t_wait(&T, 7199999);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_left(&T) == 1);
    t_wait(&T, 75000 * 8);
    CHECK(t_left(&T) == 9 && t_state(&T) == NET_TCP_ESTABLISHED);       /* one lost answer proves nothing (MUST-29) */
    t_wait(&T, 75000);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ETIMEDOUT);
    t_done(&T);
    /* Not while our FIN is on its way: that has its own timer (MUST-26). */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_KEEPIDLE, 1, NOW);
    net_tcp_set(S, T.c, NET_TCP_KEEPINTVL, 1, NOW);
    net_tcp_set(S, T.c, NET_TCP_KEEPALIVE, 1, NOW);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    t_wait(&T, 6000);
    CHECK(t_stats(&T).keepalives == 0 && t_stats(&T).rto >= 2);
    t_done(&T);
    /* Its times are the program's. */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_KEEPIDLE, 10, NOW);
    net_tcp_set(S, T.c, NET_TCP_KEEPINTVL, 2, NOW);
    net_tcp_set(S, T.c, NET_TCP_KEEPCNT, 3, NOW);
    net_tcp_set(S, T.c, NET_TCP_KEEPALIVE, 1, NOW);
    t_wait(&T, 9999);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_left(&T) == 1);
    t_wait(&T, 5999);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_wait(&T, 1);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
}

/* ---- floods ---- */

static void syn_flood(void)
{
    t_init(&T);
    t_listen(&T, 16);
    struct net_tcp_usage u0, u;
    /* 32 half-open ones for a backlog of 16, then cookies. */
    for (unsigned i = 0; i < 5000; i++) {
        T.pport = 1000 + i;
        t_send(&T, SYN, 77 * i, 0, NULL, 0);
        if (i == 31)
            net_tcp_usage_get(S, &u0);
        T.seen = 0;
        CHECK((T.r.tx[0].f[14 + 20 + 13] & 0x3f) == (SYN | ACK));       /* everybody gets an answer */
        struct tcp_ep who = { .laddr = OUR, .raddr = PEER, .lport = 80, .rport = (uint16_t)T.pport };
        CHECK(!after(t_next_seg(&T).tsval, (uint32_t)NOW + tcp_ts_off(S, &who)));       /* never from the future */
        T.seen = 0;
        rig_clear(&T.r);
    }
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 32 && u.bytes == u0.bytes);
    CHECK(t_stats(&T).cookies_sent == 5000 - 32);
    /* In the middle of it an honest peer connects, with all its options. */
    T.pport = 9;
    T.ws = 5;
    T.mss = 1300;
    t_accept(&T);
    CHECK(t_stats(&T).cookies_ok == 1);
    struct net_tcp_info i = t_info(&T);
    CHECK(i.sack && i.timestamps && i.mss == 1220 - 12 && i.snd_wnd == 60000u << 5);
    t_send(&T, ACK, T.snd, T.rcv, "hi", 2);
    char b[4];
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 2);
    T.snd += 2;
    CHECK(t_left(&T) == 1 && t_next_seg(&T).wnd > 4064 >> 3);    /* a cookie offers little; now there is more */
    CHECK(t_write(&T, 100) == 100);
    struct seg g = t_next_seg(&T);
    CHECK(g.len == 100 && g.ts);                /* its timestamps go on where the cookie's were */
    net_tcp_abort(S, T.c, NOW);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    /* Without timestamps: plain. */
    T.pport = 10;
    T.ts = 0;
    t_send(&T, SYN, T.iss, 0, NULL, 0);
    T.seen = T.r.ntx - 1;
    g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.ws < 0 && !g.sackok && !g.ts);
    /* Guesses: a wrong hash, a wrong peer, a wrong number, too late. */
    uint64_t rst = t_stats(&T).tx_rst;
    t_send(&T, ACK, T.iss + 1, g.seq + 2, NULL, 0);
    t_send(&T, ACK, T.iss + 2, g.seq + 1, NULL, 0);
    T.pport = 11;
    t_send(&T, ACK, T.iss + 1, g.seq + 1, NULL, 0);
    T.pport = 10;
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_EAGAIN && t_stats(&T).tx_rst == rst + 3);
    t_send(&T, ACK, T.iss + 100, g.seq + 1, "later", 5);        /* text whose beginning was lost: silence */
    CHECK(t_stats(&T).tx_rst == rst + 3);
    t_wait(&T, 64000);
    t_send(&T, ACK, T.iss + 1, g.seq + 1, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK);
    net_tcp_abort(S, T.c, NOW);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_wait(&T, 64000);
    t_send(&T, ACK, T.iss + 1, g.seq + 1, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_EAGAIN);
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 0);                         /* the flood's are gone */
    /* Long after a flood no ACK out of nowhere makes a connection. */
    t_done(&T);

    /* The queue of finished handshakes is bounded: SYNs then meet silence,
     * and a handshake that finishes waits. */
    t_init(&T);
    t_listen(&T, 2);
    struct seg last = { 0 };
    for (unsigned k = 0; k < 3; k++) {
        T.pport = 100 + k;
        t_send(&T, SYN, 500, 0, NULL, 0);
        last = t_next_seg(&T);
        if (k < 2)
            t_send(&T, ACK, 501, last.seq + 1, NULL, 0);
        else
            NONE(&T);
    }
    CHECK(last.len == 0xffffffffu && t_stats(&T).accept_full == 1 && t_stats(&T).syn_dropped == 1);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK && t_info(&T).rport == 100);   /* in order */
    t_send(&T, SYN, 500, 0, NULL, 0);
    last = t_next_seg(&T);
    CHECK(last.flags == (SYN | ACK));
    struct net_tcp *c2 = NULL, *c3 = NULL;
    T.pport = 103;
    t_send(&T, SYN, 500, 0, NULL, 0);
    struct seg l3 = t_next_seg(&T);
    T.pport = 102;
    t_send(&T, ACK, 501, last.seq + 1, NULL, 0);
    T.pport = 103;
    t_send(&T, ACK, 501, l3.seq + 1, NULL, 0);          /* full: kept half open */
    NONE(&T);
    CHECK(net_tcp_accept(S, T.l, &c2) == NET_OK && net_tcp_accept(S, T.l, &c3) == NET_OK);
    net_tcp_close(S, c2, NOW);
    net_tcp_close(S, c3, NOW);
    CHECK(net_tcp_accept(S, T.l, &c2) == NET_EAGAIN);
    T.seen = T.r.ntx;
    t_wait(&T, 1000);                                   /* our SYN-ACK again, its ACK again */
    int found = 0;
    while (t_left(&T)) {
        struct seg g2 = t_next_seg(&T);
        found |= g2.dport == 103 && g2.flags == (SYN | ACK);
    }
    CHECK(found);
    t_send(&T, ACK, 501, l3.seq + 1, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &c2) == NET_OK);
    net_tcp_close(S, c2, NOW);
    /* One that is reset while it waits is never handed out. */
    T.pport = 104;
    t_send(&T, SYN, 500, 0, NULL, 0);
    T.seen = T.r.ntx - 1;
    last = t_next_seg(&T);
    t_send(&T, ACK, 501, last.seq + 1, NULL, 0);
    t_send(&T, RST, 501, 0, NULL, 0);
    CHECK(net_tcp_accept(S, T.l, &c2) == NET_EAGAIN && !net_tcp_events(S, T.l));
    t_done(&T);

    /* TIME-WAIT is bounded: the oldest goes first. */
    t_init(&T);
    t_listen(&T, 8);
    net_tcp_usage_get(S, &u);
    uint32_t max = u.time_wait_max;
    for (uint32_t i2 = 0; i2 < max + 5; i2++) {
        T.pport = 2000 + i2;
        T.seen = T.r.ntx = 0;
        t_send(&T, SYN, 500, 0, NULL, 0);
        struct seg g2 = t_next_seg(&T);
        t_send(&T, ACK, 501, g2.seq + 1, NULL, 0);
        CHECK(net_tcp_accept(S, T.l, &c2) == NET_OK);
        net_tcp_close(S, c2, NOW);
        t_send(&T, FIN | ACK, 501, g2.seq + 2, NULL, 0);
    }
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == max && t_stats(&T).tw_evicted == 5 && u.conns == 1);
    CHECK(!tcp_find(S, OUR, 80, PEER, 2004) && tcp_find(S, OUR, 80, PEER, 2005));
    T.pport = 9999;                                     /* one that we opened, too */
    T.seen = T.r.ntx = 0;
    t_connect(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_send(&T, FIN | ACK, T.snd, T.rcv + 1, NULL, 0);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == max && t_stats(&T).tw_evicted == 6);
    t_done(&T);
}

/* ---- path MTU, ICMP ---- */

static void icmp(unsigned type, unsigned code, uint32_t rest, int tx, uint32_t seq_shift, uint32_t src)
{
    uint8_t q[28], m[64], f[128];
    memcpy(q, T.r.tx[tx].f + 14, 28);
    w32(q + 24, r32(q + 24) + seq_shift);
    rig_in(&T.r, f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, type, code, rest, q, 28), 1, 0));
    tcp_check(S);
}

static void path_mtu(void)
{
    t_init(&T);
    t_accept(&T);
    CHECK(t_write(&T, 6000) == 6000);
    struct seg g = t_next_seg(&T);
    CHECK(g.df && g.iplen == 1500);
    int first = T.seen - 1;
    while (t_left(&T))
        t_next_seg(&T);
    uint32_t cwnd = t_info(&T).cwnd;
    /* A router in the way: what was too big goes again, whole and free to be
     * cut; what is new fits. No congestion (RFC 1191 6.4). */
    icmp(3, 4, 1400, first, 0, IPA(10, 0, 0, 9));
    CHECK(t_info(&T).mss == 1400 - 52 && t_stats(&T).pmtu_lower == 1 && !t_info(&T).recovering);
    CHECK(t_info(&T).cwnd == (uint64_t)cwnd * 1348 / 1448);
    uint32_t again = 0;
    for (; t_left(&T); again++) {
        g = t_next_seg(&T);
        CHECK(!g.df || g.iplen <= 1400);
    }
    CHECK(again == 4);
    icmp(3, 4, 1400, first, 0, PEER);           /* the same news again: nothing */
    NONE(&T);
    CHECK(t_stats(&T).pmtu_lower == 1);
    t_drain(&T);
    t_write(&T, 2000);
    g = t_next_seg(&T);
    CHECK(g.df && g.iplen == 1400);
    t_drain(&T);
    /* Now 1400 is known to arrive: a claim of less waits for proof (RFC 5927
     * 7.2) and is dropped when the segment arrives after all. */
    t_write(&T, 2696);
    t_next_seg(&T);
    icmp(3, 4, 600, 0, 0, PEER);
    CHECK(t_info(&T).mss == 1348 && T.c->icmp_mtu == 600);
    T.rcv += 1348;
    t_ack(&T, T.rcv);
    CHECK(T.c->icmp_mtu == 0);
    T.rcv += 1348;
    t_ack(&T, T.rcv);
    T.seen = T.r.ntx = 0;
    t_write(&T, 1348);
    icmp(3, 4, 600, 0, 0, PEER);
    t_wait(&T, 1500);                           /* it does not arrive: believed */
    CHECK(t_info(&T).mss == 600 - 52);
    t_done(&T);

    /* Claims that cannot be true. */
    t_init(&T);
    t_accept(&T);
    t_write(&T, 100);
    icmp(3, 4, 600, 0 + T.seen, 0, PEER);       /* larger than anything we sent */
    icmp(3, 4, 60, 0 + T.seen, 0, PEER);        /* less than IP allows */
    T.rcv += 100;
    t_ack(&T, T.rcv);
    T.seen = T.r.ntx = 0;
    t_write(&T, 1448);
    icmp(3, 4, 1400, 0, 1448, PEER);            /* a number we have not reached */
    icmp(3, 4, 1400, 0, (uint32_t)-1, PEER);    /* one long acknowledged */
    CHECK(t_info(&T).mss == 1448 && t_stats(&T).pmtu_lower == 0);
    /* An old router says 0: the next plateau below (RFC 1191 7.1). Far too
     * small: 552, and DF ends. */
    icmp(3, 4, 0, 0, 0, PEER);
    CHECK(t_info(&T).mss == 1492 - 52);
    T.c->maxsent = 1492;
    icmp(3, 4, 100, 0, 0, PEER);
    CHECK(t_info(&T).mss == 552 - 52);
    T.rcv += 1448;
    t_ack(&T, T.rcv);
    T.seen = T.r.ntx = 0;
    t_write(&T, 500);
    g = t_next_seg(&T);
    CHECK(!g.df && g.iplen == 552);
    t_done(&T);

    /* A black hole: two timeouts of a full segment, then smaller ones (RFC
     * 4821 7.7). The interface's own MTU counts at once. */
    t_init(&T);
    t_accept(&T);
    t_write(&T, 14480);
    t_wait(&T, 2999);
    CHECK(t_info(&T).mss == 1448);
    t_wait(&T, 100);
    CHECK(t_info(&T).mss == 1024 - 52);
    t_done(&T);
    t_init(&T);
    T.mss = 1000;                               /* 1040 with the headers */
    t_accept(&T);
    t_write(&T, 14480);
    t_wait(&T, 3100);
    CHECK(T.c->pmtu == 1024);
    t_done(&T);
    t_init(&T);
    t_accept(&T);
    net_if_set_mtu(S, T.r.ifi, 700);
    t_write(&T, 3000);
    CHECK(t_next_seg(&T).iplen == 700);
    net_if_set_mtu(S, T.r.ifi, 1500);
    t_ack(&T, T.rcv + 1296);
    T.seen = T.r.ntx;
    t_write(&T, 3000);
    CHECK(t_info(&T).mss == 1448);
    t_done(&T);

    /* After ten minutes the way may have grown (RFC 1191 6.3). */
    t_init(&T);
    t_accept(&T);
    t_write(&T, 1448);
    icmp(3, 4, 1400, T.seen, 0, PEER);
    t_ack(&T, T.rcv += 1448);
    t_wait(&T, 599000);
    t_write(&T, 10);
    CHECK(t_info(&T).mss == 1348);
    t_ack(&T, T.rcv += 10);
    t_wait(&T, 3000);
    t_write(&T, 10);
    CHECK(t_info(&T).mss == 1448);
    t_done(&T);
}

static void icmp_errors(void)
{
    /* While connecting a hard error ends it (SHLD-26) ... */
    t_init(&T);
    t_syn(&T);
    icmp(3, 3, 0, 0, 1, PEER);                  /* wrong number: ignored */
    CHECK(t_state(&T) == NET_TCP_SYN_SENT);
    icmp(3, 3, 0, 0, 0, PEER);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ECONNREFUSED);
    t_done(&T);
    /* ... afterwards nothing does (MUST-56, RFC 5927 5.2). */
    t_init(&T);
    t_accept(&T);
    t_write(&T, 100);
    for (unsigned code = 0; code < 16; code++)
        if (code != 4)
            icmp(3, code, 0, T.seen, 0, PEER);
    icmp(11, 0, 0, T.seen, 0, PEER);
    icmp(12, 0, 0, T.seen, 0, PEER);
    icmp(4, 0, 0, T.seen, 0, PEER);             /* source quench: silently nothing (MUST-55) */
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && t_info(&T).soft_error);
    CHECK(!(net_tcp_events(S, T.c) & NET_TCP_ERR));
    T.c->soft_error = 0;
    T.r.tx[T.seen].f[14 + 9] = 17;              /* about UDP between the same ports: not ours */
    icmp(3, 1, 0, T.seen, 0, PEER);
    CHECK(!t_info(&T).soft_error);
    t_done(&T);

    /* No neighbour at that address: connect says so after ARP gave up. */
    t_init(&T);
    struct net_addr to = net_addr4(IPA(10, 0, 0, 77));
    T.c = t_open(S, NOW);
    CHECK(net_tcp_connect(S, T.c, &to, 80, NOW) == NET_EINPROGRESS);
    t_wait(&T, 4000);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_EHOSTUNREACH);
    t_done(&T);
    /* A neighbour that is gone is no reason to give up, but it is told. */
    t_init(&T);
    t_accept(&T);
    arp_flush(S, T.r.ifi);
    t_write(&T, 100);
    for (int i = 0; i < 40; i++)
        net_tick(S, NOW += 100);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && t_info(&T).soft_error == NET_EHOSTUNREACH);
    t_done(&T);
    /* No route: at once, and the handle can be used again. */
    t_init(&T);
    to = net_addr4(IPA(99, 0, 0, 1));
    T.c = t_open(S, NOW);
    CHECK(net_tcp_connect(S, T.c, &to, 80, NOW) == NET_ENETUNREACH);
    to = net_addr4(IPA(10, 0, 0, 255));
    CHECK(net_tcp_connect(S, T.c, &to, 80, NOW) == NET_EACCES);
    t_connect(&T);
    /* The interface goes away under a connection and comes back. */
    net_if_set_up(S, T.r.ifi, 0, NOW);
    CHECK(t_write(&T, 100) == 100);
    t_wait(&T, 10000);
    tcp_check(S);
    net_if_set_up(S, T.r.ifi, 1, NOW);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_done(&T);
}

/* ---- ECN (RFC 3168 6.1) ---- */

static void ce_text(uint32_t seq, uint32_t ack, unsigned flags, unsigned ecn, size_t n)
{
    static uint8_t d[1000];
    uint8_t s[1600], f[1600], o[40];
    size_t k = t_opts(&T, ACK, o), len = b_tcp(s, PEER, OUR, T.pport, T.port, seq, ack, flags, T.wnd, o, k, d, n);
    len = b_frame_ip(f, PEER, OUR, 6, s, len, 7, 0);
    f[15] = (uint8_t)ecn;
    b_ip_fix(f + 14);
    rig_in(&T.r, f, len);
    tcp_check(S);
}

static void ecn(void)
{
    /* We answer who asks, and ask only when told to. */
    t_init(&T);
    struct seg g = t_syn(&T);
    CHECK(!(g.flags & (ECE | CWR)));
    t_done(&T);
    t_init(&T);
    T.ecn = ECE | CWR;
    t_listen(&T, 4);
    t_send(&T, SYN | ECE | CWR, T.iss, 0, NULL, 0);
    g = t_next_seg(&T);
    CHECK((g.flags & (ECE | CWR)) == ECE && g.ecn == 0);
    t_send(&T, RST, T.iss + 1, 0, NULL, 0);
    t_send(&T, SYN | ECE, T.iss, 0, NULL, 0);           /* not the setup */
    g = t_next_seg(&T);
    CHECK(!(g.flags & (ECE | CWR)));
    t_send(&T, RST, T.iss + 1, 0, NULL, 0);
    t_accept(&T);
    CHECK(t_info(&T).ecn);
    /* Our data is marked ECT(0), our pure ACKs are not. */
    t_write(&T, 14480);
    uint32_t sent = 0;
    for (; t_left(&T); sent += g.len) {
        g = t_next_seg(&T);
        CHECK(g.ecn == 2 && !(g.flags & (ECE | CWR)));
    }
    /* A mark on its data: echoed until it says CWR. */
    ce_text(T.snd, T.rcv, ACK, 3, 500);
    T.snd += 500;
    g = t_next_seg(&T);
    CHECK(g.flags == (ACK | ECE) && g.ecn == 0);
    ce_text(T.snd, T.rcv, ACK, 2, 500);
    ce_text(T.snd + 500, T.rcv, ACK, 2, 500);
    T.snd += 1000;
    g = t_next_seg(&T);
    CHECK(g.flags == (ACK | ECE));
    ce_text(T.snd, T.rcv, ACK | CWR, 2, 500);
    ce_text(T.snd + 500, T.rcv, ACK, 2, 500);
    T.snd += 1000;
    g = t_next_seg(&T);
    CHECK(g.flags == ACK);
    /* Its echo slows us, once per window, and we say so on new data. */
    uint32_t cwnd = t_info(&T).cwnd;
    t_send(&T, ACK | ECE, T.snd, T.rcv + 1448, NULL, 0);
    uint32_t less = t_info(&T).cwnd;
    CHECK(less == cwnd * 7 / 10 && t_stats(&T).ecn_reduced == 1 && !t_stats(&T).retransmits);
    t_send(&T, ACK | ECE, T.snd, T.rcv + 2896, NULL, 0);
    CHECK(t_info(&T).cwnd == less && t_stats(&T).ecn_reduced == 1);
    t_ack(&T, T.rcv + sent);
    T.rcv += sent;
    t_write(&T, 2896);
    g = t_next_seg(&T);
    CHECK((g.flags & CWR) && g.ecn == 2);
    g = t_next_seg(&T);
    CHECK(!(g.flags & CWR));
    /* Never on what is sent again (6.1.5). */
    t_wait(&T, 1500);
    int again = 0;
    while (t_left(&T)) {
        g = t_next_seg(&T);
        CHECK(g.ecn == 0 && !(g.flags & CWR));
        again++;
    }
    CHECK(again);
    t_done(&T);

    /* A loss is told as well: CWR on the first new text after it. */
    t_init(&T);
    T.ecn = ECE | CWR;
    t_accept(&T);
    t_write(&T, 14480);
    t_wait(&T, 40);
    T.seen = T.r.ntx;
    t_sack(&T, T.rcv, 1, (uint32_t[]){ T.rcv + 1448, T.rcv + 14480 });
    CHECK(t_info(&T).recovering && !(t_next_seg(&T).flags & CWR));
    t_write(&T, 1448);
    g = t_next_seg(&T);
    CHECK(g.len == 1448 && (g.flags & CWR));
    t_done(&T);

    /* Down to one segment: the next waits for the timer. */
    t_init(&T);
    T.ecn = ECE | CWR;
    t_accept(&T);
    T.c->x.cc.cwnd = T.c->mss;
    t_write(&T, 2896);
    CHECK(t_next_seg(&T).len == 1448);
    t_send(&T, ACK | ECE, T.snd, T.rcv + 1448, NULL, 0);
    NONE(&T);
    t_wait(&T, 999);
    NONE(&T);
    t_wait(&T, 1);
    CHECK(t_next_seg(&T).len == 1448);
    t_done(&T);

    /* Asked for: the first SYN carries it, the second does not. */
    t_init(&T);
    T.c = t_open(S, NOW);
    net_tcp_set(S, T.c, NET_TCP_ECN, 1, NOW);
    g = t_syn(&T);
    CHECK(g.flags == (SYN | ECE | CWR));
    t_send(&T, SYN | ACK | ECE, T.iss, T.rcv, NULL, 0);
    CHECK(t_info(&T).ecn);
    t_done(&T);
    t_init(&T);
    T.c = t_open(S, NOW);
    net_tcp_set(S, T.c, NET_TCP_ECN, 1, NOW);
    t_syn(&T);
    t_wait(&T, 1000);
    CHECK(t_next_seg(&T).flags == SYN);
    t_send(&T, SYN | ACK | ECE, T.iss, T.rcv, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && !t_info(&T).ecn);
    t_done(&T);
    t_init(&T);
    T.c = t_open(S, NOW);
    net_tcp_set(S, T.c, NET_TCP_ECN, 1, NOW);
    t_syn(&T);
    t_send(&T, SYN | ACK | ECE | CWR, T.iss, T.rcv, NULL, 0);   /* a mirror, not an answer (6.1.1.2) */
    CHECK(!t_info(&T).ecn);
    t_done(&T);
}

/* ---- numbers and ports ---- */

static void numbers(void)
{
    /* ISNs: 250 a millisecond for one pair, unrelated between pairs. */
    t_init(&T);
    struct tcp_ep a = { .laddr = OUR, .raddr = PEER, .lport = 1, .rport = 2 }, b = a;
    b.lport = 3;
    uint32_t x = tcp_isn(S, &a, 1000), y = tcp_isn(S, &b, 1000);
    CHECK(tcp_isn(S, &a, 1001) == x + 250 && tcp_isn(S, &a, 2000) == x + 250000);
    CHECK(x != y && tcp_ts_off(S, &a) != tcp_ts_off(S, &b) && tcp_ts_off(S, &a) != x);
    b = a;
    b.raddr ^= 1;
    CHECK(tcp_isn(S, &b, 1000) != x);
    b = a;
    b.rport ^= 1;
    CHECK(tcp_isn(S, &b, 1000) != x);
    b = a;
    b.laddr ^= 1;
    CHECK(tcp_isn(S, &b, 1000) != x);
    /* Another key, other numbers. */
    S->tcp.key[0] ^= 1;
    CHECK(tcp_isn(S, &a, 1000) != x);

    T.r.e.rng = 5;              /* random from here on */
    /* Ports: ours to take once; connections count as pairs. */
    struct net_tcp *k[4];
    for (int i = 0; i < 4; i++)
        k[i] = t_open(S, NOW);
    struct net_addr me = net_addr4(OUR), other = net_addr4(IPA(1, 2, 3, 4)), lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_tcp_bind(S, k[0], &other, 90) == NET_EADDRNOTAVAIL);
    CHECK(net_tcp_bind(S, k[0], &me, 90) == NET_OK && net_tcp_bind(S, k[0], &me, 91) == NET_EINVAL);
    CHECK(net_tcp_bind(S, k[1], NULL, 90) == NET_EADDRINUSE);
    CHECK(net_tcp_bind(S, k[1], &lo, 90) == NET_OK);
    CHECK(net_tcp_listen(S, k[2], 0) == NET_OK);        /* picks a port */
    struct net_tcp_info i2;
    net_tcp_info(S, k[2], &i2);
    CHECK(i2.lport >= NET_EPHEMERAL_LO && i2.state == NET_TCP_LISTEN);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_tcp_connect(S, k[2], &to, 80, NOW) == NET_EINVAL);
    CHECK(net_tcp_connect(S, k[3], &to, 0, NOW) == NET_EINVAL && net_tcp_connect(S, k[3], NULL, 1, NOW) == NET_EINVAL);
    char c;
    CHECK(net_tcp_send(S, k[3], "x", 1, 0, NOW) == NET_ENOTCONN && net_tcp_recv(S, k[3], &c, 1, 0, NOW) == NET_ENOTCONN);
    CHECK(net_tcp_shutdown(S, k[3], NET_TCP_SHUT_WR, NOW) == NET_ENOTCONN);
    CHECK(net_tcp_shutdown(S, k[3], 0, NOW) == NET_EINVAL);
    CHECK(net_tcp_accept(S, k[3], &k[3]) == NET_EINVAL);
    CHECK(!k[3]);
    k[3] = NULL;
    for (int i = 0; i < 3; i++)
        net_tcp_close(S, k[i], NOW);
    CHECK(S->tcp.conns == 1);
    tcp_free(S, S->tcp.all);
    for (int i = 0; i < 400; i++) {
        struct net_tcp *q = t_open(S, NOW);
        CHECK(net_tcp_bind(S, q, NULL, 0) == NET_OK && q->ep.lport >= NET_EPHEMERAL_LO);
        net_tcp_close(S, q, NOW);
    }
    k[0] = t_open(S, NOW);
    to.family = 6;
    CHECK(net_tcp_connect(S, k[0], &to, 80, NOW) == NET_EINVAL && net_tcp_bind(S, k[0], &to, 80) == NET_EINVAL);
    to.family = NET_AF_INET4;
    net_tcp_close(S, k[0], NOW);
    /* Every try another port, and never one that is taken. */
    static uint8_t used[65536];
    memset(used, 0, sizeof(used));
    struct net_tcp *many[200];
    int fresh = 0, up = 0;
    for (int i = 0; i < 200; i++) {
        many[i] = t_open(S, NOW);
        CHECK(net_tcp_connect(S, many[i], &to, 80, NOW) == NET_EINPROGRESS);
        net_tcp_info(S, many[i], &i2);
        CHECK(i2.lport >= NET_EPHEMERAL_LO);
        fresh += !used[i2.lport];
        used[i2.lport] = 1;
        up += i2.laddr.u.v4 == OUR;
    }
    CHECK(fresh == 200 && up == 200);
    for (int i = 0; i < 200; i++)
        net_tcp_close(S, many[i], NOW);
    t_done(&T);

    /* A listener on one address of two is deaf to the other. */
    t_init(&T);
    CHECK(net_addr_add(S, T.r.ifi, IPA(10, 0, 0, 5), 24, NOW) == NET_OK);
    struct net_tcp *one = t_open(S, NOW), *five = t_open(S, NOW);
    struct net_addr a5 = net_addr4(IPA(10, 0, 0, 5));
    CHECK(net_tcp_bind(S, five, &a5, 80) == NET_OK && net_tcp_listen(S, five, 1) == NET_OK);
    T.seen = T.r.ntx;
    t_send(&T, SYN, 500, 0, NULL, 0);
    CHECK(t_next_seg(&T).flags == (RST | ACK));
    CHECK(net_tcp_bind(S, one, &me, 80) == NET_OK && net_tcp_listen(S, one, 1) == NET_OK);
    t_send(&T, SYN, 500, 0, NULL, 0);
    CHECK(t_next_seg(&T).flags == (SYN | ACK) && one->x.l.syns == 1 && five->x.l.syns == 0);
    net_tcp_close(S, one, NOW);
    net_tcp_close(S, five, NOW);
    t_done(&T);

    /* Options and their bounds. */
    t_init(&T);
    T.c = t_open(S, NOW);
    static const struct { int opt; uint32_t v; int want; } o[] = {
        { NET_TCP_TTL, 0, NET_EINVAL }, { NET_TCP_TTL, 256, NET_EINVAL }, { NET_TCP_TTL, 9, NET_OK },
        { NET_TCP_KEEPIDLE, 0, NET_EINVAL }, { NET_TCP_KEEPINTVL, 0, NET_EINVAL }, { NET_TCP_KEEPCNT, 0, NET_EINVAL },
        { NET_TCP_KEEPCNT, 256, NET_EINVAL }, { NET_TCP_KEEPIDLE, 1000001, NET_EINVAL }, { 99, 1, NET_EINVAL },
        { NET_TCP_USER_TIMEOUT, 0x80000000u, NET_EINVAL }, { NET_TCP_IFINDEX, 5, NET_ENODEV },
        { NET_TCP_IFINDEX, 200, NET_ENODEV }, { NET_TCP_IFINDEX, 2, NET_OK }, { NET_TCP_SNDBUF, 1, NET_OK },
        { NET_TCP_RCVBUF, 0xffffffffu, NET_OK }, { NET_TCP_TTL, 1, NET_OK }, { NET_TCP_TTL, 9, NET_OK },
        { NET_TCP_USER_TIMEOUT, 0x7fffffff, NET_OK }, { NET_TCP_KEEPIDLE, 1000000, NET_OK }, { NET_TCP_KEEPCNT, 255, NET_OK },
    };
    for (size_t i = 0; i < sizeof(o) / sizeof(o[0]); i++)
        CHECK(net_tcp_set(S, T.c, o[i].opt, o[i].v, NOW) == o[i].want);
    CHECK(T.c->sndbuf == NET_TCP_BUF_MIN && T.c->rcvbuf == NET_TCP_BUF_MAX);
    t_connect(&T);
    CHECK(T.r.tx[T.seen - 1].f[14 + 8] == 9);           /* the TTL */
    CHECK(net_tcp_set(S, T.c, NET_TCP_IFINDEX, 0, NOW) == NET_EINVAL);
    CHECK(net_tcp_listen(S, T.c, 1) == NET_EINVAL && t_state(&T) == NET_TCP_ESTABLISHED);
    t_done(&T);

    /* A listener tied to an interface: heard there, and only alone there. */
    t_init(&T);
    struct net_tcp *w[3];
    for (int i = 0; i < 3; i++)
        w[i] = t_open(S, NOW);
    net_tcp_set(S, w[0], NET_TCP_IFINDEX, 2, NOW);
    net_tcp_set(S, w[1], NET_TCP_IFINDEX, 1, NOW);
    CHECK(net_tcp_bind(S, w[0], NULL, 80) == NET_OK && net_tcp_bind(S, w[1], NULL, 80) == NET_OK);
    CHECK(net_tcp_bind(S, w[2], NULL, 80) == NET_EADDRINUSE);
    net_tcp_set(S, w[2], NET_TCP_IFINDEX, 2, NOW);
    CHECK(net_tcp_bind(S, w[2], NULL, 80) == NET_EADDRINUSE);
    CHECK(net_tcp_set(S, w[0], NET_TCP_IFINDEX, 1, NOW) == NET_EINVAL);        /* the port depends on it */
    CHECK(net_tcp_listen(S, w[0], 1) == NET_OK);
    net_tcp_set(S, w[0], NET_TCP_KEEPIDLE, 11, NOW);
    net_tcp_set(S, w[0], NET_TCP_KEEPINTVL, 12, NOW);
    net_tcp_set(S, w[0], NET_TCP_KEEPCNT, 13, NOW);
    net_tcp_set(S, w[0], NET_TCP_USER_TIMEOUT, 14, NOW);
    net_tcp_set(S, w[0], NET_TCP_SNDBUF, 15000, NOW);
    net_tcp_set(S, w[0], NET_TCP_NODELAY, 1, NOW);
    T.l = w[0];
    t_accept(&T);
    CHECK(T.c->keepidle_s == 11 && T.c->keepintvl_s == 12 && T.c->keepcnt == 13 && T.c->user_ms == 14
          && T.c->sndbuf == 15000 && (T.c->flags & F_NODELAY));         /* what it was told holds for its connections */
    net_tcp_close(S, w[1], NOW);
    net_tcp_close(S, w[2], NOW);
    t_done(&T);
}

/* ---- buffers handed over ---- */

static void pieces(void)
{
    t_init(&T);
    t_accept(&T);
    struct net_span v[4];
    long n = net_tcp_send_get(S, T.c, 10000, v, 4, 0);
    CHECK(n == 10000 && v[0].n == 4064 && v[1].n == 4064 && v[2].n == 10000 - 8128 && v[3].n == 0);
    CHECK(net_tcp_send_get(S, T.c, 1, v + 3, 1, 0) == NET_EALREADY);
    for (int i = 0; i < 3; i++)
        memset(v[i].p, 'a' + i, v[i].n);
    NONE(&T);
    net_tcp_send_put(S, T.c, 5000, 0, NOW);             /* fewer than taken */
    tcp_check(S);
    uint32_t got = 0;
    while (t_left(&T)) {
        struct seg g = t_next_seg(&T);
        for (uint32_t i = 0; i < g.len; i++)
            CHECK(g.data[i] == (got + i < 4064 ? 'a' : 'b'));
        got += g.len;
    }
    CHECK(got == 1448 * 3 && t_info(&T).unsent == 5000 - got);
    /* The connection dies between get and put: the pieces stay, then go. */
    n = net_tcp_send_get(S, T.c, 100, v, 1, 0);
    CHECK(n == 100);
    t_send(&T, ACK, T.snd, T.rcv, "abcdef", 6);
    struct net_span r[2];
    CHECK(net_tcp_recv_get(S, T.c, 100, r, 2) == 6 && !memcmp(r[0].p, "abcdef", 6));
    CHECK(net_tcp_recv_get(S, T.c, 100, r + 1, 1) == NET_EALREADY);
    t_send(&T, RST, T.snd + 6, 0, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    memset(v[0].p, 1, 100);
    CHECK(!memcmp(r[0].p, "abcdef", 6));
    net_tcp_send_put(S, T.c, 100, 0, NOW);
    net_tcp_recv_put(S, T.c, 6, NOW);
    tcp_check(S);
    CHECK(t_info(&T).mem < 700);
    CHECK(net_tcp_recv(S, T.c, r, 1, 0, NOW) == NET_ECONNRESET);
    t_done(&T);

    /* Nothing written after all: nothing kept. */
    t_init(&T);
    t_accept(&T);
    CHECK(net_tcp_send_get(S, T.c, 9000, v, 4, 0) == 9000);
    net_tcp_send_put(S, T.c, 0, 0, NOW);
    CHECK(t_info(&T).mem == sizeof(struct net_tcp) && t_left(&T) == 0);
    t_done(&T);

    /* Peek, short reads, nothing asked for. */
    t_init(&T);
    t_accept(&T);
    char b[16];
    t_send(&T, ACK, T.snd, T.rcv, "abcdef", 6);
    CHECK(net_tcp_recv(S, T.c, b, 16, 1, NOW) == 6 && net_tcp_recv(S, T.c, b, 4, 1, NOW) == 4);
    CHECK(net_tcp_recv(S, T.c, b, 0, 0, NOW) == 0 && net_tcp_send(S, T.c, b, 0, 0, NOW) == 0);
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 4 && !memcmp(b, "abcd", 4));
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 2 && !memcmp(b, "ef", 2));
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == NET_EAGAIN);
    t_done(&T);

    /* A send that was refused is news enough: no need to ask for the events. */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_SNDBUF, 20000, NOW);
    CHECK(t_write(&T, 50000) == 20000 && t_write(&T, 1) == NET_EAGAIN);
    T.notes = 0;
    t_ack(&T, T.rcv += 1448 * 6);
    CHECK(T.notes == 1);
    t_ack(&T, T.rcv += 1448);
    CHECK(T.notes == 1);                                /* told once */
    t_done(&T);

    /* Back-pressure: a full buffer says so, an acknowledgement wakes. */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_SNDBUF, 20000, NOW);
    CHECK(t_write(&T, 50000) == 20000 && t_write(&T, 1) == NET_EAGAIN);
    CHECK(!(net_tcp_events(S, T.c) & NET_TCP_OUT));
    T.notes = 0;
    t_ack(&T, T.rcv += 1448);
    CHECK(T.notes == 0 && !(net_tcp_events(S, T.c) & NET_TCP_OUT));     /* a little room is no news */
    t_ack(&T, T.rcv += 1448 * 5);
    CHECK(T.notes == 1 && (net_tcp_events(S, T.c) & NET_TCP_OUT));
    t_done(&T);
}

int main(void)
{
    options();
    blind();
    paws();
    receive_window();
    out_of_order();
    give_way();
    delayed_acks();
    nagle();
    rto_formula();
    syn_timeout();
    zero_window();
    timeouts();
    syn_flood();
    path_mtu();
    icmp_errors();
    ecn();
    numbers();
    pieces();
    CHECK_DONE("test_tcp_proto");
}
