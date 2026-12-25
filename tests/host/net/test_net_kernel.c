/* What N1's kernel side needs from the core (decision 034): the reserve in
 * the buffer pool, the room all socket queues share, buffers handed over
 * without a copy, readiness, the next deadline and the listings. Our own
 * code. */
#include "net_test.h"

static struct rig r;

static void reserve(void)
{
    struct tenv e;
    struct net_pool p;
    tenv_init(&e);
    pb_pool_init(&p, &e.env, 10000);
    /* With 4000 bytes kept back, only 6000 can be had ... */
    struct pbuf *a = pb_alloc_keep(&p, 0, 5000, 0, 4000);
    CHECK(a != NULL);
    CHECK(pb_alloc_keep(&p, 0, 2000, 0, 4000) == NULL);
    CHECK(p.failed == 1);
    CHECK(p.live == 1);
    /* ... and those who may use the rest still get it. */
    struct pbuf *b = pb_alloc(&p, 0, 2000, 0);
    CHECK(b != NULL);
    pb_free(a);
    pb_free(b);
    CHECK(p.used == 0);
    /* keeping back more than there is leaves nothing, it does not wrap */
    CHECK(pb_alloc_keep(&p, 0, 1, 0, 10001) == NULL);
    CHECK(e.blocks == 0);
}

/* A flood nobody reads, to one socket and then to many. */
static void shared_room(void)
{
    static uint8_t f[1600], d[1400];
    rig_init(&r);
    struct net_sock *k[NET_SOCK_MAX];
    struct net_usage u;
    size_t limit = NET_POOL_DEFAULT;
    int n = 200;
    for (int i = 0; i < n; i++)
        k[i] = rig_udp(&r, 2000u + (unsigned)i);
    for (int round = 0; round < NET_RQ_PACKETS + 4; round++)
        for (int i = 0; i < n; i++)
            rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 2000u + (unsigned)i, d, sizeof(d)));
    net_usage_get(r.s, &u);
    CHECK(u.sock_bytes <= limit / 2);
    CHECK(u.sock_bytes > limit / 4);        /* and the room is used, not wasted */
    CHECK(rig_stats(&r).rq_full > 0);
    CHECK(rig_stats(&r).no_memory == 0);
    /* The stack still works: a new neighbour is answered, a new socket gets
     * its datagram. */
    rig_clear(&r);
    rig_in(&r, f, b_arp(f, MAC_ALL, 1, MAC_PEER, PEER, MAC_ALL, OUR));
    CHECK(r.ntx == 1);
    struct net_sock *late = rig_udp(&r, 5000);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 5000, "hi", 2));
    CHECK(net_sock_ready(r.s, late) == 1);
    /* Reading gives the room back. */
    uint8_t b[1500];
    size_t before = u.sock_bytes;
    long got = 0;
    while (net_sock_recv(r.s, k[0], b, sizeof(b), NULL) == (long)sizeof(d))
        got++;
    CHECK(got > 0);
    net_sock_close(r.s, late);
    net_usage_get(r.s, &u);
    CHECK(u.sock_bytes < before);
    for (int i = 0; i < n; i++)
        net_sock_close(r.s, k[i]);
    net_usage_get(r.s, &u);
    CHECK(u.sock_bytes == 0);
    CHECK(u.pool_used == 0);
    rig_done(&r);
}

/* A rig whose pool is so small that a queue meets the shared room's limit
 * long before its own. */
static void small_pool(void)
{
    struct tenv e;
    tenv_init(&e);
    struct net_config cfg = { .pool_limit = 200000 };
    memset(&r, 0, sizeof(r));
    r.e = e;
    r.e.env.ctx = &r.e;
    r.now = 1000;
    r.s = net_new(&r.e.env, &cfg);
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    r.ifi = net_if_add(r.s, &c);
    CHECK(net_if_set_up(r.s, r.ifi, 1, r.now) == NET_OK && net_addr_add(r.s, r.ifi, OUR, 24, r.now) == NET_OK);
}

/* One hog cannot take more than half of the shared room. */
static void one_hog(void)
{
    static uint8_t f[1600], d[1400];
    small_pool();
    struct net_sock *hog = rig_udp(&r, 7), *k = rig_udp(&r, 8);
    struct net_usage u;
    for (int i = 0; i < 60; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 7, d, sizeof(d)));
    net_usage_get(r.s, &u);
    /* The queues' half, less what is kept for each of 37 sockets (5/16 of
     * the pool holds so many): half of that, and its own minimum. */
    size_t own = pb_cost(net_pool(r.s), NET_RQ_MIN), room = 100000 - 37 * own;
    CHECK(net_sock_max(r.s) == 37);
    CHECK(u.sock_bytes <= room / 2 + own + 800);
    CHECK(u.sock_bytes > room / 2 + own - 1600);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 8, d, sizeof(d)));
    CHECK(net_sock_ready(r.s, k) == 1);
    net_sock_close(r.s, hog);
    net_sock_close(r.s, k);
    rig_done(&r);
}

/* How much one socket that nobody reads takes, with frames of n bytes. */
static size_t hogged(unsigned port, size_t n)
{
    static uint8_t f[1600], d[1400];
    struct net_sock *hog = rig_udp(&r, port);
    struct net_usage u;
    for (int i = 0; i < 60; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, port, d, n));
    net_usage_get(r.s, &u);
    net_sock_close(r.s, hog);
    return u.sock_bytes;
}

/* Reading alone gives back all of the shared room that queueing took, with
 * every socket still open: closing puts the count right by another way. */
static void reading_gives_back(void)
{
    static uint8_t f[1600], d[1400], b[1600];
    static const size_t len[] = { 1400, 1, 700, 1400, 300 };
    struct net_sock *k[6];
    small_pool();
    size_t big = hogged(7, 1400), small = hogged(7, 300);
    for (int i = 0; i < 6; i++)
        k[i] = rig_udp(&r, 100u + (unsigned)i);
    for (int round = 0; round < 40; round++) {
        for (int i = 0; i < 6; i++)
            for (int j = 0; j < 2 + i % 4; j++)
                rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 100u + (unsigned)i, d, len[(i + j + round) % 5]));
        for (int i = 0; i < 6; i++) {
            int got = 0;
            while (net_sock_recv(r.s, k[i], b, sizeof(b), NULL) >= 0)
                got++;
            CHECK(got == 2 + i % 4);
        }
        CHECK(hogged(7, 1400) == big && hogged(7, 300) == small);
    }
    for (int i = 0; i < 6; i++)
        net_sock_close(r.s, k[i]);
    rig_done(&r);
}

/* However full the other queues are, an empty one takes a datagram of an
 * Ethernet frame's size; not two, and what it kept is not lent out twice. */
static void own_minimum(void)
{
    static uint8_t f[1600], d[1472], b[1600];
    static struct net_sock *k[NET_SOCK_MAX];
    struct net_usage u;
    rig_init(&r);
    size_t own = pb_cost(net_pool(r.s), NET_RQ_MIN);
    CHECK(net_sock_max(r.s) == NET_SOCK_MAX);
    for (int i = 0; i < NET_SOCK_MAX; i++)
        k[i] = rig_udp(&r, 2000u + (unsigned)i);
    int hogs = 200;
    for (int round = 0; round < 40; round++)
        for (int i = 0; i < hogs; i++) {
            size_t n = round < 30 ? 1000 : 1;       /* small ones fill what is left */
            rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 2000u + (unsigned)i, d, n));
        }
    for (int again = 0; again < 3; again++) {
        int one = 0, two = 0;
        for (int i = hogs; i < NET_SOCK_MAX; i++) {
            rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 2000u + (unsigned)i, d, sizeof(d)));
            rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 2000u + (unsigned)i, d, sizeof(d)));
        }
        net_usage_get(r.s, &u);
        CHECK(u.sock_bytes <= NET_POOL_DEFAULT / NET_POOL_RQ);
        for (int i = hogs; i < NET_SOCK_MAX; i++) {
            one += net_sock_recv(r.s, k[i], b, sizeof(b), NULL) == (long)sizeof(d);
            two += net_sock_recv(r.s, k[i], b, sizeof(b), NULL) >= 0;
        }
        CHECK(one == NET_SOCK_MAX - hogs);
        CHECK(two < 20);            /* the little that is shared is nobody's own */
    }
    /* Read and closed in every order, nothing stays counted: afterwards a
     * hog gets as much as ever. */
    for (int i = 0; i < NET_SOCK_MAX; i++) {
        for (int j = 0; j < i % 5; j++)
            net_sock_recv(r.s, k[i], b, sizeof(b), NULL);
        net_sock_close(r.s, k[i]);
    }
    net_usage_get(r.s, &u);
    CHECK(u.sock_bytes == 0 && u.pool_used == 0);
    static uint8_t big[60000];
    struct net_sock *hog = rig_udp(&r, 7), *from = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    for (int again = 0; again < 20; again++) {      /* what was read is free again */
        while (net_sock_recv(r.s, hog, b, sizeof(b), NULL) > 0)
            ;
        for (int i = 0; i < 10; i++)
            CHECK(net_sock_send(r.s, from, big, sizeof(big), &lo, 7, r.now) == NET_OK);
        net_usage_get(r.s, &u);
        CHECK(u.sock_bytes > NET_RQ_BYTES - 61000 && u.sock_bytes <= NET_RQ_BYTES);
    }
    CHECK(own * NET_SOCK_MAX < NET_POOL_DEFAULT / NET_POOL_RQ);
    net_sock_close(r.s, hog);
    net_sock_close(r.s, from);
    rig_done(&r);
}

/* A batch behind its first message leaves an error for the next call,
 * whenever it arrives. */
static void errors_later(void)
{
    uint8_t f[1600], ip[64], ic[128];
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    struct net_sock *k = rig_udp(&r, 700);
    struct net_addr to = net_addr4(PEER), other = net_addr4(IPA(10, 0, 0, 3));
    struct net_sock_info si;
    struct net_sock_err se;
    struct net_msg m;
    struct pbuf *b;
    CHECK(net_sock_connect(r.s, k, &to, 9) == NET_OK);
    size_t n = b_ip(ip, OUR, PEER, 17, "\x02\xbc\x00\x09\x00\x08\x00\x00", 8, 1, 0);
    size_t len = b_frame_ip(f, PEER, OUR, 1, ic, b_icmp(ic, 3, 3, 0, ip, n), 5, 0);
    /* nothing pending: later changes nothing */
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), NULL, 0, 1, r.now) == NET_OK && r.ntx == 1);
    CHECK(net_sock_take(r.s, k, &b, &m, 1) == NET_EAGAIN && !b);
    /* sending: refused, the buffer taken, nothing sent, the error still there */
    rig_in(&r, f, len);
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), NULL, 0, 1, r.now) == NET_EAGAIN);
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), &to, 9, 1, r.now) == NET_EAGAIN && r.ntx == 1);
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), NULL, 0, 0, r.now) == NET_ECONNREFUSED);
    /* an error of the way itself is told either way, and leaves nothing behind */
    struct net_addr far = net_addr4(IPA(192, 0, 2, 1));
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), &far, 9, 1, r.now) == NET_ENETUNREACH);
    CHECK(net_sock_send_buf(r.s, k, net_sock_buf(r.s, 3), NULL, 0, 0, r.now) == NET_OK && r.ntx == 2);
    /* receiving: a datagram behind it waits too */
    uint8_t g[1600];
    rig_in(&r, g, b_frame_udp(g, PEER, OUR, 9, 700, "hi", 2));
    rig_in(&r, f, len);
    CHECK(net_sock_take(r.s, k, &b, &m, 1) == NET_EAGAIN && !b);
    CHECK(net_sock_take(r.s, k, &b, &m, 0) == NET_ECONNREFUSED && !b);
    CHECK(net_sock_take(r.s, k, &b, &m, 1) == NET_OK && b && b->len == 2);
    pb_free(b);
    /* left for later, and then the socket gets another peer: not its error */
    rig_in(&r, f, len);
    CHECK(net_sock_take(r.s, k, &b, &m, 1) == NET_EAGAIN);
    CHECK(net_sock_connect(r.s, k, &other, 9) == NET_OK);
    net_sock_info(r.s, k, &si);
    CHECK(!si.error && net_sock_ready(r.s, k) == 0);
    CHECK(net_sock_take(r.s, k, &b, &m, 0) == NET_EAGAIN && !net_sock_error(r.s, k, &se));
    net_sock_close(r.s, k);
    CHECK(r.e.blocks > 0);
    rig_done(&r);
}

/* All of the setup or nothing. */
static void setup(void)
{
    struct net_if_info i;
    struct net_route rt;
    int conn;
    rig_bare(&r, 1500);
    CHECK(net_if_set_up(r.s, r.ifi, 0, r.now) == NET_OK);
    rig_clear(&r);
    static const struct { uint32_t addr, gw; unsigned prefix; int err; } bad[] = {
        { OUR, IPA(10, 0, 1, 2), 24, NET_ENETUNREACH },     /* the gateway is in another network */
        { OUR, OUR, 24, NET_EINVAL }, { OUR, IPA(10, 0, 0, 255), 24, NET_EINVAL },
        { OUR, IPA(224, 0, 0, 1), 24, NET_EINVAL },
        { IPA(10, 0, 0, 255), PEER, 24, NET_EINVAL }, { OUR, PEER, 0, NET_EINVAL },
        { IPA(127, 0, 0, 9), 0, 8, NET_EINVAL },
    };
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        CHECK(net_if_setup(r.s, r.ifi, bad[k].addr, bad[k].prefix, bad[k].gw, r.now) == bad[k].err);
        CHECK(net_if_info(r.s, r.ifi, &i) == NET_OK && !i.up && !i.naddr);
        CHECK(net_route_at(r.s, 1, &rt, &conn) == NET_ENOENT);      /* only the loopback's */
        CHECK(r.ntx == 0);
        /* taken back if it was tried */
        net_if_set_up(r.s, r.ifi, 0, r.now);
        net_addr_del(r.s, r.ifi, bad[k].addr);
        rig_clear(&r);
    }
    CHECK(net_if_setup(r.s, 7, OUR, 24, 0, r.now) == NET_ENODEV);
    CHECK(net_if_setup(r.s, NET_LOOPBACK, OUR, 24, 0, r.now) == NET_EINVAL);
    CHECK(net_if_setup(r.s, r.ifi, OUR, 24, PEER, r.now) == NET_OK);
    CHECK(net_if_info(r.s, r.ifi, &i) == NET_OK && i.up && i.naddr == 1);
    CHECK(i.addr[0].addr == OUR && i.addr[0].prefix == 24);
    CHECK(net_route_lookup(r.s, IPA(8, 8, 8, 8), 0, &rt) == NET_OK && rt.gateway == PEER);
    CHECK(r.ntx == 1);                      /* the address was announced, once */
    rig_done(&r);
    rig_bare(&r, 1500);                     /* without a gateway: no default route */
    CHECK(net_if_setup(r.s, r.ifi, OUR, 24, 0, r.now) == NET_OK);
    CHECK(net_route_lookup(r.s, IPA(8, 8, 8, 8), 0, &rt) == NET_ENETUNREACH);
    rig_done(&r);
}

/* The cable was out: one call under one hold of the lock, and no moment in
 * which somebody else finds the interface down. */
static int held, holds, seen_down;
static void look_lock(void *ctx) { (void)ctx; held++; }
static void look_unlock(void *ctx)
{
    struct net_if_info i;
    (void)ctx;
    if (--held || holds < 0)
        return;
    holds++;
    int n = holds;
    holds = -1;                 /* our own look doesn't count */
    seen_down += net_if_info(r.s, r.ifi, &i) || !i.up;
    holds = n;
}
static void renew(void)
{
    static uint8_t big[3000], ff[1600];
    struct net_usage u;
    memset(&r, 0, sizeof(r));
    tenv_init(&r.e);
    r.e.env.lock = look_lock;
    r.e.env.unlock = look_unlock;
    r.now = 1000;
    holds = -1;
    r.s = net_new(&r.e.env, NULL);
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    r.ifi = net_if_add(r.s, &c);
    CHECK(net_if_setup(r.s, r.ifi, OUR, 24, 0, r.now) == NET_OK);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 1, 0, 1), 16, r.now) == NET_OK);
    rig_peer(&r, PEER, MAC_PEER);
    struct net_sock *k = rig_udp(&r, 700);
    struct net_addr to = net_addr4(IPA(10, 0, 0, 9));
    CHECK(net_sock_send(r.s, k, "x", 1, &to, 9, r.now) == NET_OK);
    rig_in(&r, ff, b_frame_ip(ff, PEER, OUR, 17, big, 1480, 5, 0x2000));
    net_usage_get(r.s, &u);
    CHECK(u.arp_entries == 2 && u.arp_pending_bytes && u.reass_contexts == 1);
    rig_clear(&r);
    holds = held = seen_down = 0;
    CHECK(net_if_renew(r.s, r.ifi, r.now) == NET_OK);
    CHECK(holds == 1 && !held && !seen_down);
    holds = -1;
    /* the neighbours and the pieces are forgotten, both addresses announced */
    net_usage_get(r.s, &u);
    CHECK(!u.arp_entries && !u.reass_contexts && !u.pool_used);
    CHECK(r.ntx == 2 && r16(r.tx[0].f + 12) == 0x0806 && r32(r.tx[0].f + 28) == OUR && r32(r.tx[0].f + 38) == OUR);
    CHECK(r16(r.tx[1].f + 12) == 0x0806 && r32(r.tx[1].f + 28) == IPA(10, 1, 0, 1));
    /* one that is off stays off, and says nothing */
    CHECK(net_if_set_up(r.s, r.ifi, 0, r.now) == NET_OK);
    rig_clear(&r);
    uint64_t tried = rig_stats(&r).tx_failed;
    CHECK(net_if_renew(r.s, r.ifi, r.now) == NET_OK && !r.ntx && rig_stats(&r).tx_failed == tried);
    struct net_if_info i;
    CHECK(net_if_info(r.s, r.ifi, &i) == NET_OK && !i.up);
    CHECK(net_if_renew(r.s, NET_LOOPBACK, r.now) == NET_EINVAL && net_if_renew(r.s, 5, r.now) == NET_ENODEV);
    net_sock_close(r.s, k);
    rig_done(&r);
}

static void take_and_send(void)
{
    uint8_t f[1600];
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    struct net_sock *k = rig_udp(&r, 700);
    struct pbuf *b = NULL;
    struct net_msg m;
    CHECK(net_sock_take(r.s, k, &b, &m, 0) == NET_EAGAIN && b == NULL);
    CHECK(net_sock_ready(r.s, k) == 0);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 9, 700, "hello", 5));
    CHECK(net_sock_ready(r.s, k) == 1);
    CHECK(net_sock_take(r.s, k, &b, &m, 0) == NET_OK);
    CHECK(b && b->len == 5 && !memcmp(b->data, "hello", 5));
    CHECK(m.len == 5 && m.port == 9 && m.from.u.v4 == PEER && m.ifindex == r.ifi && m.ttl == 64);
    pb_free(b);
    CHECK(net_sock_ready(r.s, k) == 0);
    /* sending a buffer gives the same frame as sending bytes */
    struct net_addr to = net_addr4(PEER);
    rig_clear(&r);
    CHECK(net_sock_send(r.s, k, "abcde", 5, &to, 9, r.now) == NET_OK);
    b = net_sock_buf(r.s, 5);
    CHECK(b && b->len == 5);
    memcpy(b->data, "abcde", 5);
    CHECK(net_sock_send_buf(r.s, k, b, &to, 9, 0, r.now) == NET_OK);
    CHECK(r.ntx == 2 && r.tx[0].len == r.tx[1].len);
    /* all but the IP identification and its checksum */
    CHECK(!memcmp(r.tx[0].f, r.tx[1].f, 18) && !memcmp(r.tx[0].f + 26, r.tx[1].f + 26, r.tx[0].len - 26));
    /* the buffer is taken, also when it is refused */
    b = net_sock_buf(r.s, 3);
    CHECK(net_sock_send_buf(r.s, k, b, NULL, 0, 0, r.now) == NET_EDESTADDRREQ);
    CHECK(net_sock_buf(r.s, NET_UDP_MAX + 1) == NULL);
    b = net_sock_buf(r.s, 0);
    CHECK(b && net_sock_send_buf(r.s, k, b, &to, 9, 0, r.now) == NET_OK && r.ntx == 3);
    /* a connected socket's error is readable, and comes first */
    CHECK(net_sock_connect(r.s, k, &to, 9) == NET_OK);
    uint8_t ip[64], ic[128];
    size_t n = b_ip(ip, OUR, PEER, 17, "\x02\xbc\x00\x09\x00\x08\x00\x00", 8, 1, 0);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, ic, b_icmp(ic, 3, 3, 0, ip, n), 5, 0));
    CHECK(net_sock_ready(r.s, k) == 1);
    struct net_sock_info si;
    net_sock_info(r.s, k, &si);
    CHECK(si.error == 1);
    CHECK(net_sock_take(r.s, k, &b, &m, 0) == NET_ECONNREFUSED);
    net_sock_info(r.s, k, &si);
    CHECK(si.error == 0);
    CHECK(net_sock_ready(r.s, k) == 0);
    net_sock_close(r.s, k);
    rig_done(&r);
}

/* Datagrams from programs stop at the reserve; replies and questions don't. */
static void senders_keep_out(void)
{
    rig_init(&r);
    static struct pbuf *b[2000];
    int n = 0;
    while (n < 2000 && (b[n] = net_sock_buf(r.s, 60000)))
        n++;
    int most = (int)(NET_POOL_DEFAULT / 8 * 7 / 60000);     /* 61: TCP's part is not theirs, used or not */
    CHECK(n > most - 3 && n <= most);
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(NET_POOL_DEFAULT - u.pool_used >= NET_POOL_DEFAULT / NET_POOL_KEEP);
    uint8_t f[100];
    rig_clear(&r);
    rig_in(&r, f, b_arp(f, MAC_ALL, 1, MAC_PEER, PEER, MAC_ALL, OUR));
    CHECK(r.ntx == 1);
    /* The fragments of a datagram stop there too: with room for it whole and
     * no more, it doesn't go. */
    static uint8_t big[60000];
    struct net_sock *k = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr to = net_addr4(PEER);
    pb_free(b[--n]);
    rig_peer(&r, PEER, MAC_PEER);
    CHECK(net_sock_send(r.s, k, big, sizeof(big), &to, 9, r.now) == NET_ENOMEM && !r.ntx);
    pb_free(b[--n]);
    CHECK(net_sock_send(r.s, k, big, sizeof(big), &to, 9, r.now) == NET_OK && r.ntx == 41);
    net_sock_close(r.s, k);
    while (n)
        pb_free(b[--n]);
    rig_done(&r);
}

static void deadline(void)
{
    rig_init(&r);
    CHECK(net_next(r.s) == NET_NEVER);
    struct net_sock *k = rig_udp(&r, 700);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_sock_send(r.s, k, "x", 1, &to, 9, r.now) == NET_OK);
    uint64_t at = net_next(r.s);
    CHECK(at == r.now + NET_ARP_RETRY_MS);
    CHECK(r.ntx == 1);              /* asking for it ran nothing */
    CHECK(net_tick(r.s, r.now) == at);
    net_sock_close(r.s, k);
    rig_done(&r);
}

static void listings(void)
{
    rig_init(&r);
    struct net_if_info i;
    CHECK(net_if_info(r.s, 0, &i) == NET_ENODEV && net_if_info(r.s, 3, &i) == NET_ENODEV);
    CHECK(net_if_info(r.s, NET_LOOPBACK, &i) == NET_OK && i.loopback && i.up && i.naddr == 1);
    CHECK(i.addr[0].addr == 0x7f000001 && i.addr[0].prefix == 8 && i.mtu == 65535);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 1, 0, 1), 16, r.now) == NET_OK);
    CHECK(net_if_info(r.s, r.ifi, &i) == NET_OK && !i.loopback && i.up && i.naddr == 2 && i.mtu == 1500);
    CHECK(!memcmp(i.mac, MAC_OUR, 6) && i.addr[1].addr == IPA(10, 1, 0, 1) && i.addr[1].prefix == 16);
    CHECK(net_addr_del(r.s, r.ifi, OUR) == NET_OK);
    CHECK(net_if_info(r.s, r.ifi, &i) == NET_OK && i.naddr == 1 && i.addr[0].addr == IPA(10, 1, 0, 1));
    struct net_route rt = { .dst = 0, .gateway = IPA(10, 1, 0, 2), .ifindex = (uint8_t)r.ifi, .metric = 7 }, got;
    CHECK(net_route_add(r.s, &rt) == NET_OK);
    int seen = 0, conn = 0;
    unsigned at = 0;
    while (net_route_at(r.s, at, &got, &conn) == NET_OK) {
        seen += got.gateway == IPA(10, 1, 0, 2) && got.metric == 7 && !conn;
        seen += got.dst == IPA(10, 1, 0, 0) && got.prefix == 16 && conn;
        at++;
    }
    CHECK(seen == 2 && at == 3);            /* and the loopback's */
    CHECK(net_route_at(r.s, 1u << 30, &got, &conn) == NET_ENOENT);
    struct net_sock *k = rig_udp(&r, 700);
    struct net_sock_info si;
    net_sock_info(r.s, k, &si);
    CHECK(si.lport == 700 && !si.connected && !si.laddr.u.v4 && si.ttl == 64 && !si.broadcast && !si.ifindex);
    struct net_addr to = net_addr4(IPA(10, 1, 0, 2));
    CHECK(net_sock_connect(r.s, k, &to, 9) == NET_OK && net_sock_set(r.s, k, NET_OPT_TTL, 3) == NET_OK);
    CHECK(net_sock_set(r.s, k, NET_OPT_BROADCAST, 5) == NET_OK &&
        net_sock_set(r.s, k, NET_OPT_IFINDEX, r.ifi) == NET_OK);
    net_sock_info(r.s, k, &si);
    CHECK(si.connected && si.raddr.u.v4 == IPA(10, 1, 0, 2) && si.rport == 9 && si.laddr.u.v4 == IPA(10, 1, 0, 1));
    CHECK(si.ttl == 3 && si.broadcast == 1 && si.ifindex == r.ifi);
    net_sock_close(r.s, k);
    rig_done(&r);
}

int main(void)
{
    reserve();
    shared_room();
    one_hog();
    reading_gives_back();
    renew();
    own_minimum();
    errors_later();
    setup();
    take_and_send();
    senders_keep_out();
    deadline();
    listings();
    CHECK_DONE("test_net_kernel");
}
