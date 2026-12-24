/* TCP's state machine (N2a): every state and every way between them, by a
 * scripted peer (RFC 9293 figure 5 and 3.10). Our own code. */
#include "tcp_rig.h"

static struct trig T;
#define S (T.r.s)
#define NOW (T.r.now)
#define R_TW(s) ((s)->tcp.tw_head)

static void open_close_active(void)
{
    /* CLOSED, SYN-SENT, ESTABLISHED, FIN-WAIT-1, FIN-WAIT-2, TIME-WAIT, CLOSED. */
    t_init(&T);
    T.c = t_open(S, NOW);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    struct seg g = t_syn(&T);
    CHECK(t_state(&T) == NET_TCP_SYN_SENT);
    CHECK(g.mss == 1460 && g.ws == 3 && g.sackok && g.ts && g.tsecr == 0 && g.ack == 0 && !g.len);
    CHECK(net_tcp_events(S, T.c) == 0);
    char b[8];
    CHECK(net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_EAGAIN && net_tcp_recv(S, T.c, b, 8, 0, NOW) == NET_EAGAIN);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_EALREADY);
    T.notes = 0;
    t_send(&T, SYN | ACK, T.iss, T.rcv, NULL, 0);
    T.snd = T.iss + 1;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(g.ts && g.tsecr == T.tsval && T.notes > 0);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && net_tcp_events(S, T.c) == NET_TCP_OUT);
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_EISCONN);

    CHECK(net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW) == NET_OK);
    g = t_next_seg(&T);
    WANT(g, FIN | ACK, T.rcv, T.snd);
    CHECK(t_state(&T) == NET_TCP_FIN_WAIT_1);
    CHECK(net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_EPIPE);
    T.rcv++;
    t_ack(&T, T.rcv);
    CHECK(t_state(&T) == NET_TCP_FIN_WAIT_2);
    NONE(&T);
    /* Half closed: the peer still sends. */
    t_send(&T, ACK | PSH, T.snd, T.rcv, "abc", 3);
    CHECK(net_tcp_events(S, T.c) == (NET_TCP_IN | NET_TCP_OUT));
    CHECK(net_tcp_recv(S, T.c, b, 8, 0, NOW) == 3 && !memcmp(b, "abc", 3));
    T.snd += 3;
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);
    T.snd++;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    CHECK(net_tcp_events(S, T.c) == (NET_TCP_IN | NET_TCP_OUT | NET_TCP_HUP));
    CHECK(net_tcp_recv(S, T.c, b, 8, 0, NOW) == 0 && net_tcp_recv(S, T.c, b, 8, 0, NOW) == 0);
    /* Its FIN again: acknowledged, and the wait begins anew. */
    t_wait(&T, 50000);
    t_send(&T, FIN | ACK, T.snd - 1, T.rcv, NULL, 0);
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    t_wait(&T, 2 * NET_TCP_MSL_MS - 1);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    t_wait(&T, 1);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    CHECK(net_tcp_recv(S, T.c, b, 8, 0, NOW) == 0 && net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_EPIPE);
    t_done(&T);
}

static void open_close_passive(void)
{
    /* LISTEN, SYN-RECEIVED, ESTABLISHED, CLOSE-WAIT, LAST-ACK, CLOSED. */
    t_init(&T);
    t_listen(&T, 4);
    CHECK(net_tcp_events(S, T.l) == 0 && net_tcp_accept(S, T.l, &T.c) == NET_EAGAIN && !T.c);
    t_send(&T, SYN, T.iss, 0, NULL, 0);
    struct seg g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.ack == T.iss + 1 && g.mss == 1460 && g.ws >= 0 && g.sackok && g.ts
          && g.tsecr == T.tsval);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_EAGAIN);
    net_tcp_notify(S, T.l, t_note, &T);
    struct net_tcp_usage u;
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 1 && u.conns == 1);     /* a small block and the listener */
    T.snd = T.iss + 1;
    T.rcv = g.seq + 1;
    /* The ACK brings text and even the FIN. */
    t_send(&T, ACK | PSH | FIN, T.snd, T.rcv, "hello", 5);
    T.snd += 6;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(net_tcp_events(S, T.l) == NET_TCP_IN && T.notes);
    CHECK(net_tcp_accept(S, T.l, &T.c) == NET_OK && t_state(&T) == NET_TCP_CLOSE_WAIT);
    struct net_tcp_info i = t_info(&T);
    CHECK(i.lport == 80 && i.rport == 5000 && i.raddr.u.v4 == PEER && i.laddr.u.v4 == OUR && i.unread == 5);
    char b[8];
    CHECK(net_tcp_recv(S, T.c, b, 8, 0, NOW) == 5 && !memcmp(b, "hello", 5));
    CHECK(net_tcp_recv(S, T.c, b, 8, 0, NOW) == 0);
    /* We may still write. */
    CHECK(net_tcp_send(S, T.c, "answer", 6, 0, NOW) == 6);
    g = t_next_seg(&T);
    WANT(g, ACK | PSH, T.rcv, T.snd);
    CHECK(g.len == 6 && !memcmp(g.data, "answer", 6));
    T.rcv += 6;
    t_ack(&T, T.rcv);
    CHECK(net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW) == NET_OK);
    CHECK(t_state(&T) == NET_TCP_LAST_ACK);
    g = t_next_seg(&T);
    WANT(g, FIN | ACK, T.rcv, T.snd);
    T.rcv++;
    t_ack(&T, T.rcv);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_OK);
    CHECK(net_tcp_events(S, T.c) & NET_TCP_HUP);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == 0);               /* the side that closed second does not wait */
    t_done(&T);
}

static void simultaneous_open(void)
{
    t_init(&T);
    t_syn(&T);
    t_send(&T, SYN, T.iss, 0, NULL, 0);     /* SYNs cross */
    T.snd = T.iss + 1;
    struct seg g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.seq == T.irs && g.ack == T.snd && g.mss && g.ts);
    CHECK(t_state(&T) == NET_TCP_SYN_RCVD);
    t_send(&T, SYN | ACK, T.iss, T.rcv, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED && t_stats(&T).connects == 1);
    CHECK(t_write(&T, 10) == 10);
    g = t_next_seg(&T);
    WANT(g, ACK | PSH, T.rcv, T.snd);
    t_done(&T);

    /* The same, ended by a plain ACK; and our SYN-ACK is repeated until then. */
    t_init(&T);
    t_syn(&T);
    t_wait(&T, 500);
    t_send(&T, SYN, T.iss, 0, NULL, 0);
    T.snd = T.iss + 1;
    t_next_seg(&T);
    t_wait(&T, 999);
    NONE(&T);
    t_wait(&T, 1);
    g = t_next_seg(&T);
    CHECK(g.flags == (SYN | ACK) && g.seq == T.irs);
    t_ack(&T, T.rcv + 1);                   /* acknowledges what was not sent */
    g = t_next_seg(&T);
    CHECK(g.flags == RST && g.seq == T.rcv + 1 && t_state(&T) == NET_TCP_SYN_RCVD);
    t_ack(&T, T.rcv);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    t_done(&T);

    /* RST in SYN-RECEIVED after an active open: refused. */
    t_init(&T);
    t_syn(&T);
    t_send(&T, SYN, T.iss, 0, NULL, 0);
    t_next_seg(&T);
    t_send(&T, RST, T.iss + 1, 0, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSED && net_tcp_error(S, T.c) == NET_ECONNREFUSED);
    t_done(&T);

    /* Closed in SYN-RECEIVED: FIN once it is connected. */
    t_init(&T);
    t_syn(&T);
    t_send(&T, SYN, T.iss, 0, NULL, 0);
    T.snd = T.iss + 1;
    t_next_seg(&T);
    CHECK(net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW) == NET_OK && t_state(&T) == NET_TCP_SYN_RCVD);
    t_ack(&T, T.rcv);
    CHECK(t_state(&T) == NET_TCP_FIN_WAIT_1);
    g = t_next_seg(&T);
    CHECK((g.flags & FIN) && g.seq == T.rcv);
    t_done(&T);
}

static void simultaneous_close(void)
{
    /* FIN-WAIT-1 to CLOSING to TIME-WAIT. */
    t_init(&T);
    t_accept(&T);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    CHECK(t_next_seg(&T).flags == (FIN | ACK));
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);       /* has not seen ours */
    T.snd++;
    CHECK(t_state(&T) == NET_TCP_CLOSING);
    struct seg g = t_next_seg(&T);
    WANT(g, ACK, T.rcv + 1, T.snd);
    T.rcv++;
    t_ack(&T, T.rcv);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    t_done(&T);

    /* FIN-WAIT-1 straight to TIME-WAIT: FIN and the ACK of ours in one. */
    t_init(&T);
    t_accept(&T);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    t_next_seg(&T);
    T.rcv++;
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);
    T.snd++;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    t_done(&T);
}

static void resets(void)
{
    static const int states[] = { NET_TCP_ESTABLISHED, NET_TCP_FIN_WAIT_1, NET_TCP_FIN_WAIT_2, NET_TCP_CLOSE_WAIT,
                                  NET_TCP_CLOSING, NET_TCP_LAST_ACK, NET_TCP_TIME_WAIT };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        int st = states[i];
        t_init(&T);
        t_accept(&T);
        char b[4];
        if (st == NET_TCP_CLOSE_WAIT || st == NET_TCP_LAST_ACK)
            t_send(&T, FIN | ACK, T.snd++, T.rcv, NULL, 0);
        if (st != NET_TCP_ESTABLISHED && st != NET_TCP_CLOSE_WAIT)
            net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
        if (st == NET_TCP_CLOSING)
            t_send(&T, FIN | ACK, T.snd++, T.rcv, NULL, 0);
        if (st == NET_TCP_FIN_WAIT_2)
            t_ack(&T, T.rcv + 1);
        if (st == NET_TCP_TIME_WAIT)
            t_send(&T, FIN | ACK, T.snd++, T.rcv + 1, NULL, 0);
        CHECK(t_state(&T) == st);
        t_send(&T, RST, T.snd, 0, NULL, 0);
        CHECK(t_state(&T) == NET_TCP_CLOSED);
        /* Told only where it cost something (3.10.7.4). */
        int quiet = st == NET_TCP_CLOSING || st == NET_TCP_LAST_ACK || st == NET_TCP_TIME_WAIT;
        long r = net_tcp_recv(S, T.c, b, 4, 0, NOW);
        CHECK(quiet ? r == 0 : r == NET_ECONNRESET);
        CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 0);
        t_done(&T);
    }
    /* What was received and not read is gone after a reset. */
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd, T.rcv, "abcd", 4);
    t_send(&T, RST | ACK, T.snd + 4, T.rcv, NULL, 0);
    char b[4];
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == NET_ECONNRESET);
    t_done(&T);
}

static void syn_sent_answers(void)
{
    /* RFC 9293 3.10.7.3, each case. */
    t_init(&T);
    t_syn(&T);
    t_send(&T, ACK, 77, T.rcv + 5, NULL, 0);            /* a wrong ACK: RST with its number */
    struct seg g = t_next_seg(&T);
    CHECK(g.flags == RST && g.seq == T.rcv + 5);
    t_send(&T, SYN | ACK, 77, T.irs, NULL, 0);          /* ISS itself is not acknowledged */
    g = t_next_seg(&T);
    CHECK(g.flags == RST && g.seq == T.irs);
    t_send(&T, RST | ACK, 77, T.rcv + 5, NULL, 0);      /* no RST for a RST, and not believed */
    t_send(&T, RST, 77, 0, NULL, 0);
    t_send(&T, ACK, 77, T.rcv, NULL, 0);                /* a good ACK without SYN: nothing */
    NONE(&T);
    CHECK(t_state(&T) == NET_TCP_SYN_SENT);
    T.notes = 0;
    t_send(&T, RST | ACK, 0, T.rcv, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_CLOSED && T.notes);
    CHECK(net_tcp_events(S, T.c) & NET_TCP_ERR);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_ECONNREFUSED);         /* told once */
    CHECK(net_tcp_connect(S, T.c, &to, 5000, NOW) == NET_EINVAL && net_tcp_error(S, T.c) == NET_OK);
    t_done(&T);

    /* Closed while connecting: nothing is sent, nothing stays. */
    t_init(&T);
    t_syn(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    NONE(&T);
    struct net_tcp_usage u;
    net_tcp_usage_get(S, &u);
    CHECK(!u.conns && !u.bytes);
    t_done(&T);
}

static void closed_and_listen(void)
{
    t_init(&T);
    /* No such port (3.10.7.1). */
    T.port = 81;
    t_send(&T, SYN, 500, 0, NULL, 0);
    struct seg g = t_next_seg(&T);
    WANT(g, RST | ACK, 0, 501);
    CHECK(g.ts && g.tsval == 0 && g.tsecr == T.tsval);
    t_send(&T, ACK, 500, 900, "ab", 2);
    g = t_next_seg(&T);
    CHECK(g.flags == RST && g.seq == 900);
    t_send(&T, FIN, 500, 0, "ab", 2);
    g = t_next_seg(&T);
    WANT(g, RST | ACK, 0, 503);
    t_send(&T, RST, 500, 0, NULL, 0);
    t_send(&T, RST | ACK, 500, 900, NULL, 0);
    NONE(&T);
    /* LISTEN: RST ignored, ACK answered by RST, neither SYN nor ACK dropped. */
    T.port = 80;
    t_listen(&T, 4);
    t_send(&T, RST, 500, 0, NULL, 0);
    t_send(&T, FIN, 500, 0, NULL, 0);
    t_send(&T, 0, 500, 0, "x", 1);
    NONE(&T);
    t_send(&T, ACK, 500, 900, NULL, 0);
    g = t_next_seg(&T);
    CHECK(g.flags == RST && g.seq == 900);
    /* Flags no honest peer sets together. */
    t_send(&T, SYN | FIN, 500, 0, NULL, 0);
    t_send(&T, SYN | RST, 500, 0, NULL, 0);
    NONE(&T);
    /* SYN-RECEIVED: RST sends it back to LISTEN, silently. */
    t_send(&T, SYN, 500, 0, NULL, 0);
    g = t_next_seg(&T);
    t_send(&T, RST, 502, 0, NULL, 0);           /* not the exact number: asked back */
    WANT(t_next_seg(&T), ACK, g.seq + 1, 501);
    t_send(&T, RST, 501, 0, NULL, 0);
    CHECK(t_stats(&T).rx_rst == 1);
    struct net_tcp_usage u;
    net_tcp_usage_get(S, &u);
    CHECK(!u.syns);
    /* ... a wrong ACK gets a RST and changes nothing. */
    t_send(&T, SYN, 500, 0, NULL, 0);
    g = t_next_seg(&T);
    t_send(&T, ACK, 501, g.seq + 2, NULL, 0);
    struct seg h = t_next_seg(&T);
    CHECK(h.flags == RST && h.seq == g.seq + 2);
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 1);
    /* ... nor does the right one with a number before the window or past it. */
    t_send(&T, ACK, 500, g.seq + 1, NULL, 0);
    t_send(&T, ACK, 501 + 65535, g.seq + 1, NULL, 0);
    WANT(t_next_seg(&T), ACK, g.seq + 1, 501);
    WANT(t_next_seg(&T), ACK, g.seq + 1, 501);
    T.ts = 0;                       /* ... nor one that forgot what was agreed */
    t_send(&T, ACK, 501, g.seq + 1, NULL, 0);
    T.ts = 1;
    T.tsval--;                      /* ... or comes from before */
    t_send(&T, ACK, 501, g.seq + 1, NULL, 0);
    T.tsval++;
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 1 && u.conns == 1);
    /* ... the same SYN again gets the same answer again, a third time by itself. */
    t_send(&T, SYN, 500, 0, NULL, 0);
    h = t_next_seg(&T);
    CHECK(h.flags == (SYN | ACK) && h.seq == g.seq && h.ack == 501);
    t_wait(&T, 1000);
    h = t_next_seg(&T);
    CHECK(h.flags == (SYN | ACK) && h.seq == g.seq);
    /* ... another SYN is challenged (RFC 5961). */
    t_send(&T, SYN, 9000, 0, NULL, 0);
    h = t_next_seg(&T);
    WANT(h, ACK, g.seq + 1, 501);
    /* It gives up after 1 + 2 + 4 + 8 + 16 + 32 s. */
    t_wait(&T, 61999);
    net_tcp_usage_get(S, &u);
    CHECK(u.syns == 1 && t_left(&T) == 4);
    t_wait(&T, 1);
    net_tcp_usage_get(S, &u);
    CHECK(!u.syns && t_stats(&T).syn_expired == 1);
    t_done(&T);
}

static void close_calls(void)
{
    /* close with everything read: FIN, and the rest happens without us. */
    t_init(&T);
    t_accept(&T);
    CHECK(t_write(&T, 100) == 100);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    struct seg g = t_next_seg(&T);
    CHECK(g.len == 100);
    uint32_t ts = g.tsval;
    g = t_next_seg(&T);
    CHECK(g.flags == (FIN | ACK) && g.seq == T.rcv + 100);
    T.rcv += 101;
    t_ack(&T, T.rcv);
    struct net_tcp_usage u;
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1 && u.time_waits == 1);           /* FIN-WAIT-2 in a small block */
    t_ack(&T, T.rcv);                                   /* nothing new: nothing happens */
    NONE(&T);
    CHECK(R_TW(S)->ep.kind == EP_FIN2);
    t_send(&T, ACK, T.snd - 5, T.rcv, "old", 3);        /* so is old text */
    WANT(t_next_seg(&T), ACK, T.rcv, T.snd);
    t_send(&T, ACK, T.snd - 1, T.rcv, NULL, 0);         /* a keepalive is answered */
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(g.wnd > 1000);                                /* its FIN needs a window to come through */
    t_send(&T, FIN | ACK, T.snd, T.rcv, NULL, 0);
    T.snd++;
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    CHECK(g.tsval == ts && g.tsecr == T.tsval);         /* the clock goes on as before */
    t_wait(&T, 10000);
    /* What is too old, or acknowledges too much, does not make the wait longer. */
    T.tsval -= 20000;
    t_send(&T, FIN | ACK, T.snd - 1, T.rcv, NULL, 0);
    T.tsval += 20000;
    t_send(&T, FIN | ACK, T.snd - 1, T.rcv + 1, NULL, 0);
    CHECK(R_TW(S)->deadline == NOW + 2 * NET_TCP_MSL_MS - 10000);
    CHECK(t_left(&T) == 2);
    T.seen = T.r.ntx;
    t_wait(&T, 20000);
    t_send(&T, FIN | ACK, T.snd - 1, T.rcv, NULL, 0);
    g = t_next_seg(&T);
    WANT(g, ACK, T.rcv, T.snd);
    t_wait(&T, 59999);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == 1);
    t_wait(&T, 1);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == 0);
    t_done(&T);

    /* Text for a closed connection: RST (SHLD-3), from the big block ... */
    t_init(&T);
    t_accept(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_next_seg(&T);
    t_send(&T, ACK, T.snd, T.rcv, "late", 4);
    g = t_next_seg(&T);
    CHECK((g.flags & RST) && g.seq == T.rcv + 1);
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1 && !u.time_waits);
    t_done(&T);
    /* ... and from the small one. */
    t_init(&T);
    t_accept(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_next_seg(&T);
    t_ack(&T, ++T.rcv);
    t_send(&T, ACK, T.snd, T.rcv, "late", 4);
    g = t_next_seg(&T);
    CHECK((g.flags & RST) && g.seq == T.rcv);
    net_tcp_usage_get(S, &u);
    CHECK(!u.time_waits);
    t_done(&T);
    /* A RST with the exact number ends it, another does not. */
    t_init(&T);
    t_accept(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_next_seg(&T);
    t_ack(&T, ++T.rcv);
    t_send(&T, RST, T.snd + 1, 0, NULL, 0);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == 1);
    t_send(&T, RST, T.snd, 0, NULL, 0);
    net_tcp_usage_get(S, &u);
    CHECK(!u.time_waits);
    t_done(&T);
    /* Keepalive's clock is not TIME-WAIT's. */
    t_init(&T);
    t_accept(&T);
    net_tcp_set(S, T.c, NET_TCP_KEEPALIVE, 1, NOW);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    t_send(&T, FIN | ACK, T.snd, T.rcv + 1, NULL, 0);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    t_wait(&T, 2 * NET_TCP_MSL_MS - 1);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
    t_wait(&T, 1);
    CHECK(t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
    /* close with something unread: RST at once. */
    t_init(&T);
    t_accept(&T);
    t_send(&T, ACK, T.snd, T.rcv, "abcd", 4);
    T.snd += 4;
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    g = t_next_seg(&T);
    CHECK((g.flags & RST) && g.seq == T.rcv);
    net_tcp_usage_get(S, &u);
    CHECK(u.conns == 1 && !u.time_waits);
    t_done(&T);
    /* FIN-WAIT-2 without a program does not wait for ever. */
    t_init(&T);
    t_accept(&T);
    net_tcp_close(S, T.c, NOW);
    T.c = NULL;
    t_next_seg(&T);
    t_ack(&T, ++T.rcv);
    t_wait(&T, NET_TCP_FIN2_MS - 1);
    net_tcp_usage_get(S, &u);
    CHECK(u.time_waits == 1);
    t_wait(&T, 1);
    net_tcp_usage_get(S, &u);
    CHECK(!u.time_waits);
    t_done(&T);
    /* With one it does: a half-closed connection may stay (3.6.1). */
    t_init(&T);
    t_accept(&T);
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    t_next_seg(&T);
    t_ack(&T, ++T.rcv);
    t_wait(&T, 3600000);
    CHECK(t_state(&T) == NET_TCP_FIN_WAIT_2);
    t_done(&T);

    /* abort: RST where the peer knows of us, the handle says so. */
    t_init(&T);
    t_accept(&T);
    t_write(&T, 10);
    t_next_seg(&T);
    net_tcp_abort(S, T.c, NOW);
    g = t_next_seg(&T);
    CHECK((g.flags & RST) && g.seq == T.rcv + 10 && t_state(&T) == NET_TCP_CLOSED);
    CHECK(net_tcp_send(S, T.c, "x", 1, 0, NOW) == NET_ECONNRESET);
    t_done(&T);
    t_init(&T);
    t_accept(&T);
    t_send(&T, FIN | ACK, T.snd++, T.rcv, NULL, 0);
    t_next_seg(&T);
    net_tcp_abort(S, T.c, NOW);                         /* in CLOSE-WAIT as well */
    CHECK(t_next_seg(&T).flags & RST);
    t_done(&T);
    /* A listener's end: half-open ones vanish, waiting ones are reset. */
    t_init(&T);
    t_listen(&T, 4);
    t_send(&T, SYN, 500, 0, NULL, 0);
    g = t_next_seg(&T);
    t_send(&T, ACK, 501, g.seq + 1, NULL, 0);
    T.pport++;
    t_send(&T, SYN, 700, 0, NULL, 0);
    t_next_seg(&T);
    net_tcp_close(S, T.l, NOW);
    T.l = NULL;
    struct seg h = t_next_seg(&T);
    CHECK((h.flags & RST) && h.dport == 5000 && h.seq == g.seq + 1);
    net_tcp_usage_get(S, &u);
    CHECK(!u.conns && !u.syns && !u.bytes);
    NONE(&T);
    t_done(&T);
}

static void self_connect(void)
{
    /* A socket that connects to its own address and port meets itself. */
    t_init(&T);
    struct net_addr me = net_addr4(IPA(127, 0, 0, 1));
    T.c = t_open(S, NOW);
    CHECK(net_tcp_bind(S, T.c, &me, 4000) == NET_OK);
    CHECK(net_tcp_connect(S, T.c, &me, 4000, NOW) == NET_EINPROGRESS);
    CHECK(t_state(&T) == NET_TCP_ESTABLISHED);
    CHECK(net_tcp_send(S, T.c, "me", 2, 0, NOW) == 2);
    char b[4];
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 2 && !memcmp(b, "me", 2));
    net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
    tcp_check(S);
    CHECK(net_tcp_recv(S, T.c, b, 4, 0, NOW) == 0);
    CHECK(t_state(&T) == NET_TCP_TIME_WAIT || t_state(&T) == NET_TCP_CLOSED);
    t_done(&T);
}

static void time_wait_reuse(void)
{
    /* RFC 6191 2: which SYN may follow. had: timestamps before; gives: with it. */
    static const struct { int had, gives, dts, dseq, ok; } v[] = {
        { 1, 1, 1, -100, 1 }, { 1, 1, 0, 1, 1 }, { 1, 1, 0, -100, 0 }, { 1, 1, -1, 100, 0 },
        { 1, 0, 0, 1, 1 }, { 1, 0, 0, -100, 0 }, { 0, 1, 0, -100, 1 }, { 0, 0, 0, 0, 1 }, { 0, 0, 0, -1, 0 },
    };
    for (int full = 0; full < 2; full++)
        for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
            t_init(&T);
            T.ts = v[i].had;
            t_accept(&T);
            net_tcp_shutdown(S, T.c, NET_TCP_SHUT_WR, NOW);
            t_next_seg(&T);
            t_send(&T, FIN | ACK, T.snd++, ++T.rcv, NULL, 0);
            t_next_seg(&T);
            CHECK(t_state(&T) == NET_TCP_TIME_WAIT);
            if (!full) {
                net_tcp_close(S, T.c, NOW);
                T.c = NULL;
            }
            T.ts = v[i].gives;
            T.tsval += (uint32_t)v[i].dts;
            uint32_t seq = T.snd + (uint32_t)v[i].dseq;
            t_send(&T, SYN, seq, 0, NULL, 0);
            struct seg g = t_next_seg(&T);
            if (v[i].ok) {
                CHECK(g.flags == (SYN | ACK) && g.ack == seq + 1);
                CHECK(after(g.seq, T.rcv - 1));     /* above all the old one used */
                CHECK(t_stats(&T).tw_reused == 1);
                t_send(&T, ACK, seq + 1, g.seq + 1, NULL, 0);
                struct net_tcp *n;
                CHECK(net_tcp_accept(S, T.l, &n) == NET_OK);
                net_tcp_close(S, n, NOW);
            } else {
                CHECK(!(g.flags & SYN) && t_stats(&T).tw_reused == 0);
            }
            t_done(&T);
        }
}

int main(void)
{
    open_close_active();
    open_close_passive();
    simultaneous_open();
    simultaneous_close();
    resets();
    syn_sent_answers();
    closed_and_listen();
    close_calls();
    self_connect();
    time_wait_reuse();
    CHECK_DONE("test_tcp_state");
}
