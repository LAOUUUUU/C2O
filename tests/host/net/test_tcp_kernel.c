/* What N2b's kernel side needs from TCP (decision 037): what others were
 * promised stays theirs, options that can be read back, a connection put
 * back into the listener's queue, and the end of all that is closed. Our own
 * code. */
#include "tcp_rig.h"

static struct trig t;

/* How many of the largest datagrams a program can have under way at once. */
static int largest(struct net_stack *s)
{
    static struct pbuf *b[200];
    int n = 0;
    while (n < 200 && (b[n] = net_sock_buf(s, NET_UDP_MAX)))
        n++;
    for (int i = 0; i < n; i++)
        pb_free(b[i]);
    return n;
}

/* ... beside a TCP with so much memory that has taken all of it, or nothing. */
static int beside_tcp(size_t tcp, int taken)
{
    struct tenv e;
    tenv_init(&e);
    struct net_config cfg = { .pool_limit = 4u << 20, .tcp_limit = tcp };
    struct net_stack *s = net_new(&e.env, &cfg);
    void *all = taken ? pb_raw_take(&s->pool, tcp, 0) : NULL;
    CHECK(!taken || all != NULL);
    s->tcp.used = taken ? tcp : 0;
    int n = largest(s);
    s->tcp.used = 0;
    if (all)
        pb_raw_give(&s->pool, all, tcp);
    net_free(s);
    CHECK(e.blocks == 0);
    return n;
}

/* TCP's memory comes on top of the pool: datagrams have what they had without
 * it, no less when it is all taken and no more when it is free. */
static void others_keep_theirs(void)
{
    int n = beside_tcp(NET_TCP_MIN, 1);
    CHECK(n == (int)((4u << 20) * 7 / 8 / (NET_UDP_MAX + 200)));
    CHECK(beside_tcp(28u << 20, 1) == n && beside_tcp(28u << 20, 0) == n);
}

static void options(void)
{
    static const struct { int opt; uint32_t usual, other; } o[] = {
        { NET_TCP_NODELAY, 0, 1 }, { NET_TCP_KEEPALIVE, 0, 1 }, { NET_TCP_KEEPIDLE, 7200, 5 },
        { NET_TCP_KEEPINTVL, 75, 6 }, { NET_TCP_KEEPCNT, 9, 200 }, { NET_TCP_USER_TIMEOUT, NET_TCP_USER_MS, 0 },
        { NET_TCP_SNDBUF, 0, 5000 }, { NET_TCP_RCVBUF, 0, 6000 }, { NET_TCP_TTL, 64, 9 }, { NET_TCP_IFINDEX, 0, 2 },
        { NET_TCP_ECN, 0, 1 },
    };
    enum { N = sizeof(o) / sizeof(o[0]) };
    t_init(&t);
    struct net_tcp *c = t_open(t.r.s, t.r.now);
    uint32_t v;
    for (int i = 0; i < N; i++) {
        v = 77777;
        CHECK(net_tcp_get(t.r.s, c, o[i].opt, &v) == NET_OK);
        if (o[i].opt == NET_TCP_SNDBUF || o[i].opt == NET_TCP_RCVBUF)
            CHECK(v == (o[i].opt == NET_TCP_SNDBUF ? c->sndbuf : c->rcvbuf) && v > 100000);
        else
            CHECK(v == o[i].usual);
        CHECK(net_tcp_set(t.r.s, c, o[i].opt, o[i].other, t.r.now) == NET_OK);
    }
    for (int i = 0; i < N; i++)     /* each its own */
        CHECK(net_tcp_get(t.r.s, c, o[i].opt, &v) == NET_OK && v == o[i].other);
    v = 5;
    CHECK(net_tcp_get(t.r.s, c, 0, &v) == NET_EINVAL && net_tcp_get(t.r.s, c, NET_TCP_ECN + 1, &v) == NET_EINVAL);
    CHECK(v == 5);
    net_tcp_close(t.r.s, c, t.r.now);
    t_done(&t);
}

/* A pending error can be seen without being taken. */
static void error_seen(void)
{
    t_init(&t);
    t_connect(&t);
    CHECK(t_info(&t).error == 0);
    t_send(&t, RST | ACK, t.snd, t.rcv, NULL, 0);
    CHECK(t_info(&t).error == NET_ECONNRESET && t_info(&t).error == NET_ECONNRESET);
    CHECK(net_tcp_error(t.r.s, t.c) == NET_ECONNRESET && t_info(&t).error == 0);
    t_done(&t);
}

/* An error behind text that was taken waits for the next call. */
static void error_later(void)
{
    struct net_span v;
    t_init(&t);
    t_connect(&t);
    CHECK(net_tcp_send_get(t.r.s, t.c, 5, &v, 1, 1) == 5);
    memcpy(v.p, "hello", 5);
    net_tcp_send_put(t.r.s, t.c, 5, 0, t.r.now);
    t_send(&t, RST | ACK, t.snd, t.rcv, NULL, 0);
    CHECK(net_tcp_send_get(t.r.s, t.c, 5, &v, 1, 1) == NET_ECONNRESET);
    CHECK(net_tcp_send_get(t.r.s, t.c, 5, &v, 1, 0) == NET_ECONNRESET);
    CHECK(net_tcp_send_get(t.r.s, t.c, 5, &v, 1, 0) == NET_EPIPE);
    t_done(&t);
}

/* A quarter of the blocks is kept back; closed connections make room for one
 * who opens only up to what is his to use, and if they are too few none ends. */
static void reserved(void)
{
    static struct net_tcp *h[NET_TCP_CONNS];
    struct tenv e;
    struct net_tcp_usage u;
    struct net_tcp *l, *c[2], *x;
    struct net_addr lo = net_addr4(0x7f000001);
    uint64_t now = 1000;
    tenv_init(&e);
    struct net_config cfg = { .tcp_limit = 1u << 20, .tcp_reserve = 4 };
    struct net_stack *s = net_new(&e.env, &cfg);
    /* two connections, closed with text that nobody reads */
    CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &l, now) == NET_OK && net_tcp_bind(s, l, NULL, 80) == NET_OK
          && net_tcp_listen(s, l, 8) == NET_OK);
    struct net_tcp *in[2];
    for (int i = 0; i < 2; i++) {
        CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &c[i], now) == NET_OK);
        CHECK(net_tcp_connect(s, c[i], &lo, 80, now) == NET_EINPROGRESS && net_tcp_accept(s, l, &in[i]) == NET_OK);
        while (net_tcp_send(s, c[i], h, sizeof(h), 0, now) > 0)
            ;
        net_tcp_close(s, c[i], now);
    }
    net_tcp_usage_get(s, &u);
    CHECK(u.conns == 5);
    uint32_t usual = u.conn_max - u.conn_max / 4, n = 0;
    while (u.conns + n < usual)
        CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &h[n++], now) == NET_OK);
    tcp_check(s);
    /* the reserve, without ending anything */
    uint32_t from = n;
    for (uint32_t i = 0; i < 2; i++)
        CHECK(net_tcp_open_reserved(s, NET_TCP_NO_OWNER, &h[n++], now) == NET_OK);
    struct net_tcp_stats st;
    net_tcp_stats_get(s, &st);
    CHECK(st.orphans_evicted == 0);
    /* the usual way it would take three to end, and there are two */
    CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &x, now) == NET_ENOSPC && !x);
    net_tcp_stats_get(s, &st);
    CHECK(st.orphans_evicted == 0);
    /* one less: both end, and there is room for exactly one */
    net_tcp_close(s, h[--n], now);
    CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &h[n++], now) == NET_OK);
    net_tcp_stats_get(s, &st);
    CHECK(st.orphans_evicted == 2);
    CHECK(net_tcp_open(s, NET_TCP_NO_OWNER, &x, now) == NET_ENOSPC);
    /* all of the reserve, and no more */
    net_tcp_usage_get(s, &u);
    while (u.conns < u.conn_max) {
        CHECK(net_tcp_open_reserved(s, NET_TCP_NO_OWNER, &h[n++], now) == NET_OK);
        u.conns++;
    }
    CHECK(net_tcp_open_reserved(s, NET_TCP_NO_OWNER, &x, now) == NET_ENOSPC && n > from + 2);
    tcp_check(s);
    while (n)
        net_tcp_close(s, h[--n], now);
    for (int i = 0; i < 2; i++)
        net_tcp_close(s, in[i], now);
    net_tcp_close(s, l, now);
    net_tcp_drop_closed(s, now);
    net_free(s);
    CHECK(e.blocks == 0);
}

/* put says what it took, and "more" holds nothing back in a full buffer. */
static void put_counts(void)
{
    struct net_span v[2];
    t_init(&t);
    t_connect(&t);
    CHECK(net_tcp_set(t.r.s, t.c, NET_TCP_SNDBUF, 5000, t.r.now) == NET_OK);
    CHECK(net_tcp_send_get(t.r.s, t.c, 1000, v, 2, 0) == 1000);
    CHECK(net_tcp_send_put(t.r.s, t.c, 1000, 1, t.r.now) == 1000);
    NONE(&t);                                               /* there may be more */
    CHECK(net_tcp_send_get(t.r.s, t.c, 9000, v, 2, 0) == 4000);
    CHECK(net_tcp_send_put(t.r.s, t.c, 4000, 1, t.r.now) == 4000);
    for (uint32_t left = 5000; left;) {                     /* full: all of it goes, the short end too */
        struct seg g = t_next_seg(&t);
        CHECK(g.len && g.len <= left);
        if (!g.len || g.len > left)
            break;
        t.rcv += g.len;
        left -= g.len;
        t_ack(&t, t.rcv);
    }
    NONE(&t);
    CHECK(net_tcp_send_get(t.r.s, t.c, 10, v, 2, 0) == 10);
    CHECK(net_tcp_shutdown(t.r.s, t.c, NET_TCP_SHUT_WR, t.r.now) == NET_OK);
    CHECK(net_tcp_send_put(t.r.s, t.c, 10, 0, t.r.now) == 0);
    t_done(&t);
}

static void peer_connects(unsigned port)
{
    t.pport = port;
    t_send(&t, SYN, t.iss, 0, NULL, 0);
    struct seg g = t_next_seg(&t);
    CHECK((g.flags & 0x3f) == (SYN | ACK));
    t_send(&t, ACK, t.iss + 1, g.seq + 1, NULL, 0);
}

static void count(void *n) { ++*(int *)n; }
static void back_into_the_queue(void)
{
    struct net_tcp *a, *b, *x;
    t_init(&t);
    t_listen(&t, 4);
    net_tcp_notify(t.r.s, t.l, t_note, &t);
    peer_connects(5001);
    peer_connects(5002);
    CHECK(net_tcp_accept(t.r.s, t.l, &a) == NET_OK && a->ep.rport == 5001);
    int before = t.notes, theirs = 0;
    net_tcp_notify(t.r.s, a, count, &theirs);
    net_tcp_unaccept(t.r.s, t.l, a, t.r.now);
    CHECK(t.notes == before + 1);           /* somebody else who waits may want it */
    t.pport = 5001;
    t_send(&t, ACK, t.iss + 1, a->nxt, "text", 4);
    CHECK(a->rx_len == 4 && theirs == 0);   /* who gave it back hears no more of it */
    tcp_check(t.r.s);
    struct net_tcp_info i;
    net_tcp_info(t.r.s, t.l, &i);
    CHECK(i.accept_waiting == 2);
    /* first again, and the last is still the last */
    CHECK(net_tcp_accept(t.r.s, t.l, &a) == NET_OK && a->ep.rport == 5001);
    CHECK(net_tcp_accept(t.r.s, t.l, &b) == NET_OK && b->ep.rport == 5002);
    CHECK(net_tcp_accept(t.r.s, t.l, &x) == NET_EAGAIN);
    /* into an empty queue, and one more behind it */
    net_tcp_unaccept(t.r.s, t.l, b, t.r.now);
    tcp_check(t.r.s);
    peer_connects(5003);
    CHECK(net_tcp_accept(t.r.s, t.l, &b) == NET_OK && b->ep.rport == 5002);
    CHECK(net_tcp_accept(t.r.s, t.l, &x) == NET_OK && x->ep.rport == 5003);
    /* the peer gave up meanwhile: there is nothing to put back */
    t.pport = 5001;
    t_send(&t, RST, t.iss + 5, 0, NULL, 0);
    net_tcp_unaccept(t.r.s, t.l, a, t.r.now);
    CHECK(net_tcp_accept(t.r.s, t.l, &a) == NET_EAGAIN);
    tcp_check(t.r.s);
    /* the listener was ended meanwhile: the connection goes */
    t.seen = t.r.ntx;
    net_tcp_abort(t.r.s, t.l, t.r.now);
    net_tcp_unaccept(t.r.s, t.l, b, t.r.now);
    struct seg g = t_next_seg(&t);
    CHECK((g.flags & RST) && g.dport == 5002);
    net_tcp_close(t.r.s, x, t.r.now);
    tcp_check(t.r.s);
    net_tcp_drop_closed(t.r.s, t.r.now);
    t_done(&t);
}

/* Nothing that no program holds is left, and what a program holds stays. */
static void all_closed_ends(void)
{
    struct net_tcp *open, *c;
    struct net_tcp_usage u;
    t_init(&t);
    t_listen(&t, 8);
    for (unsigned p = 1; p <= 4; p++)
        peer_connects(5000 + p);
    CHECK(net_tcp_accept(t.r.s, t.l, &open) == NET_OK);
    for (int i = 0; i < 3; i++) {
        CHECK(net_tcp_accept(t.r.s, t.l, &c) == NET_OK);
        CHECK(net_tcp_send(t.r.s, c, "text", 4, 0, t.r.now) == 4);
        net_tcp_close(t.r.s, c, t.r.now);
    }
    /* one of them gets to TIME-WAIT */
    t.pport = 5002;
    t_send(&t, ACK | FIN, t.iss + 1, c->iss + 6, NULL, 0);
    net_tcp_usage_get(t.r.s, &u);
    CHECK(u.conns >= 4);
    t.seen = t.r.ntx;
    net_tcp_drop_closed(t.r.s, t.r.now);
    tcp_check(t.r.s);
    net_tcp_usage_get(t.r.s, &u);
    CHECK(u.conns == 2 && !u.time_waits);
    CHECK((t_next_seg(&t).flags & RST) != 0);
    CHECK(net_tcp_send(t.r.s, open, "text", 4, 0, t.r.now) == 4);
    net_tcp_close(t.r.s, open, t.r.now);
    net_tcp_drop_closed(t.r.s, t.r.now);
    t_done(&t);
}

int main(void)
{
    others_keep_theirs();
    options();
    error_seen();
    error_later();
    put_counts();
    reserved();
    back_into_the_queue();
    all_closed_ends();
    CHECK_DONE("test_tcp_kernel");
}
