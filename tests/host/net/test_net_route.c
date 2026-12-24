/* Routes, interfaces, addresses, source selection, loopback and sockets.
 * Our own code. */
#include "net_test.h"

static uint32_t mask(unsigned p) { return p ? 0xffffffffu << (32 - p) : 0; }

/* The model: the same table kept the plain way. */
struct mrt { int used, ifi; uint32_t dst, gw; unsigned prefix, metric; };

static void test_model(void)
{
    static struct rig r;
    rig_bare(&r, 1500);
    int ifi[3] = { r.ifi };
    for (int i = 1; i < 3; i++) {
        struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
        memcpy(c.mac, MAC_OUR, 6);
        c.mac[5] = (uint8_t)(10 + i);
        ifi[i] = net_if_add(r.s, &c);
    }
    CHECK(net_if_set_up(r.s, ifi[1], 1, 0) == NET_OK);
    CHECK(net_if_set_up(r.s, ifi[2], 1, 0) == NET_OK);
    int up[3] = { 1, 1, 1 };
    static struct mrt m[NET_MAX_ROUTE];
    uint64_t seed = 3;
    int found = 0, full = 0;
    /* Few distinct bits, so that prefixes nest and clash. */
    for (int it = 0; it < 60000; it++) {
        uint32_t a = IPA(10 + t_next(&seed) % 3, t_next(&seed) % 3, t_next(&seed) % 2, t_next(&seed) % 4);
        unsigned pfx = (unsigned)(t_next(&seed) % 5 ? (t_next(&seed) % 5) * 8 : t_next(&seed) % 33);
        int w = (int)(t_next(&seed) % 3);
        unsigned op = (unsigned)(t_next(&seed) % 10);
        uint32_t net = a & mask(pfx);
        int lo_net = net >> 24 == 127;
        if (op < 3 && !lo_net) {
            struct net_route nr = { .dst = net, .prefix = (uint8_t)pfx, .ifindex = (uint8_t)ifi[w],
                                    .metric = (uint16_t)(t_next(&seed) % 4) };
            int have = -1, slot = -1;
            for (int i = 0; i < NET_MAX_ROUTE; i++) {
                if (m[i].used && m[i].dst == net && m[i].prefix == pfx && m[i].ifi == ifi[w])
                    have = i;
                if (!m[i].used && slot < 0)
                    slot = i;
            }
            int want = have >= 0 ? NET_EEXIST : slot < 0 ? NET_ENOSPC : NET_OK;
            /* The loopback's own route takes one place. */
            int used = 0;
            for (int i = 0; i < NET_MAX_ROUTE; i++)
                used += m[i].used;
            if (have < 0 && used >= NET_MAX_ROUTE - 1)
                want = NET_ENOSPC;
            CHECK(net_route_add(r.s, &nr) == want);
            full += want == NET_ENOSPC;
            if (want == NET_OK)
                m[slot] = (struct mrt){ 1, ifi[w], net, 0, pfx, nr.metric };
        } else if (op == 3) {
            int have = -1;
            for (int i = 0; i < NET_MAX_ROUTE; i++)
                if (m[i].used && m[i].dst == net && m[i].prefix == pfx && m[i].ifi == ifi[w])
                    have = i;
            if (have < 0) {     /* delete one that is there, too */
                for (int i = 0; i < NET_MAX_ROUTE; i++)
                    if (m[i].used && t_next(&seed) % 5 == 0) {
                        have = i;
                        net = m[i].dst;
                        pfx = m[i].prefix;
                        break;
                    }
                CHECK(net_route_del(r.s, net, pfx, have < 0 ? ifi[w] : m[have].ifi)
                      == (have < 0 ? NET_ENOENT : NET_OK));
            } else {
                CHECK(net_route_del(r.s, net, pfx, ifi[w]) == NET_OK);
            }
            if (have >= 0)
                m[have].used = 0;
        } else if (op == 4 && t_next(&seed) % 20 == 0) {
            up[w] = !up[w];
            CHECK(net_if_set_up(r.s, ifi[w], up[w], 0) == NET_OK);
        } else {
            int only = t_next(&seed) % 3 ? 0 : ifi[w];
            int best = -1;
            for (int i = 0; i < NET_MAX_ROUTE; i++) {
                if (!m[i].used || (a & mask(m[i].prefix)) != m[i].dst || (only && m[i].ifi != only))
                    continue;
                int u = 0;
                for (int k = 0; k < 3; k++)
                    u |= m[i].ifi == ifi[k] && up[k];
                if (!u)
                    continue;
                if (best < 0 || m[i].prefix > m[best].prefix
                    || (m[i].prefix == m[best].prefix && m[i].metric < m[best].metric))
                    best = i;
            }
            struct net_route o;
            int rc = net_route_lookup(r.s, a, only, &o);
            if (best < 0) {
                CHECK(rc == NET_ENETUNREACH);
            } else {
                found++;
                CHECK(rc == NET_OK && o.prefix == m[best].prefix && o.metric == m[best].metric
                      && (a & mask(o.prefix)) == o.dst);
                if (only)
                    CHECK(o.ifindex == only);
            }
        }
        if (check_failures)
            break;
    }
    CHECK(found > 5000 && full > 100);
    rig_done(&r);
}

static void test_routes(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_route o;
    CHECK(net_route_lookup(r.s, PEER, 0, &o) == NET_OK && o.gateway == 0 && o.ifindex == r.ifi && o.prefix == 24);
    CHECK(net_route_lookup(r.s, IPA(127, 1, 2, 3), 0, &o) == NET_OK && o.ifindex == NET_LOOPBACK);
    CHECK(net_route_lookup(r.s, IPA(8, 8, 8, 8), 0, &o) == NET_ENETUNREACH);
    struct net_route def = { .gateway = IPA(10, 0, 0, 254), .ifindex = (uint8_t)r.ifi };
    struct net_route bad = def;
    bad.gateway = IPA(10, 9, 0, 1);             /* not on a connected subnet */
    CHECK(net_route_add(r.s, &bad) == NET_ENETUNREACH);
    bad = def;
    bad.gateway = IPA(10, 0, 0, 255);
    CHECK(net_route_add(r.s, &bad) == NET_EINVAL);
    bad = def;
    bad.gateway = OUR;
    CHECK(net_route_add(r.s, &bad) == NET_EINVAL);
    bad = def;
    bad.dst = IPA(1, 2, 3, 4);                  /* bits outside the prefix */
    bad.prefix = 8;
    CHECK(net_route_add(r.s, &bad) == NET_EINVAL);
    bad = def;
    bad.prefix = 33;
    CHECK(net_route_add(r.s, &bad) == NET_EINVAL);
    bad = def;
    bad.gateway = 0;
    bad.dst = IPA(8, 0, 0, 0);
    bad.prefix = 8;
    bad.ifindex = NET_LOOPBACK;                 /* nothing is sent out through the loopback */
    CHECK(net_route_add(r.s, &bad) == NET_EINVAL);
    bad = def;
    bad.ifindex = 7;
    CHECK(net_route_add(r.s, &bad) == NET_ENODEV);
    CHECK(net_route_add(r.s, &def) == NET_OK);
    /* Through the gateway: its hardware address is asked for. */
    struct net_sock *k = rig_udp(&r, 5000);
    struct net_addr to = net_addr4(IPA(8, 8, 8, 8));
    CHECK(net_sock_send(r.s, k, "x", 1, &to, 53, r.now) == NET_OK);
    CHECK(r.ntx == 1 && r32(r.tx[0].f + 38) == IPA(10, 0, 0, 254));
    /* Deleting the address takes the connected and the gateway routes. */
    CHECK(net_addr_del(r.s, r.ifi, OUR) == NET_OK);
    CHECK(net_addr_del(r.s, r.ifi, OUR) == NET_ENOENT);
    CHECK(net_route_lookup(r.s, PEER, 0, &o) == NET_ENETUNREACH);
    CHECK(net_route_lookup(r.s, IPA(8, 8, 8, 8), 0, &o) == NET_ENETUNREACH);
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.arp_entries == 0 && u.pool_used == 0);
    rig_done(&r);
}

static void test_addr(void)
{
    static struct rig r;
    rig_bare(&r, 1500);
    CHECK(net_addr_add(r.s, r.ifi, IPA(224, 0, 0, 1), 24, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, 0, 24, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, IPA(127, 0, 0, 2), 8, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 0, 0, 0), 24, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 0, 0, 255), 24, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 0, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 33, 0) == NET_EINVAL);
    CHECK(net_addr_add(r.s, 9, OUR, 24, 0) == NET_ENODEV);
    CHECK(net_addr_add(r.s, 0, OUR, 24, 0) == NET_ENODEV);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 24, 0) == NET_OK);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 16, 0) == NET_EEXIST);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 0, 0, 3), 24, 0) == NET_OK);       /* the same subnet twice */
    struct net_route o;
    CHECK(net_addr_del(r.s, r.ifi, OUR) == NET_OK);
    CHECK(net_route_lookup(r.s, PEER, 0, &o) == NET_OK);
    CHECK(net_addr_del(r.s, r.ifi, IPA(10, 0, 0, 3)) == NET_OK);
    CHECK(net_route_lookup(r.s, PEER, 0, &o) == NET_ENETUNREACH);
    for (int i = 0; i < NET_MAX_ADDR; i++)
        CHECK(net_addr_add(r.s, r.ifi, IPA(10, 1, i, 1), 24, 0) == NET_OK);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 2, 0, 1), 24, 0) == NET_ENOSPC);
    /* Interfaces. */
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    CHECK(net_if_add(r.s, &c) == NET_EINVAL);           /* a zero address */
    c.mac[0] = 1;
    CHECK(net_if_add(r.s, &c) == NET_EINVAL);           /* a group address */
    c.mac[0] = 2;
    c.mtu = 67;
    CHECK(net_if_add(r.s, &c) == NET_EINVAL);
    c.mtu = 1500;
    c.xmit = NULL;
    CHECK(net_if_add(r.s, &c) == NET_EINVAL);
    c.xmit = rig_xmit;
    for (int i = 3; i <= NET_MAX_IF; i++)
        CHECK(net_if_add(r.s, &c) == i);
    CHECK(net_if_add(r.s, &c) == NET_ENOSPC);
    CHECK(net_if_set_up(r.s, NET_LOOPBACK, 0, 0) == NET_EINVAL);
    rig_done(&r);
}

static void test_source(void)
{
    static struct rig r;
    rig_init(&r);
    CHECK(net_addr_add(r.s, r.ifi, IPA(192, 168, 5, 1), 24, r.now) == NET_OK);
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    c.mac[5] = 9;
    int b = net_if_add(r.s, &c);
    CHECK(net_if_set_up(r.s, b, 1, r.now) == NET_OK);
    CHECK(net_addr_add(r.s, b, IPA(172, 16, 0, 1), 16, r.now) == NET_OK);
    struct net_route def = { .gateway = IPA(192, 168, 5, 254), .ifindex = (uint8_t)r.ifi };
    CHECK(net_route_add(r.s, &def) == NET_OK);
    struct net_sock *k = rig_udp(&r, 5000);
    /* The address in the next hop's subnet; the sender of the ARP question shows it. */
#define SRC_FOR(dst, want_src, want_hop) do { struct net_addr to_ = net_addr4(dst); rig_clear(&r); \
        CHECK(net_sock_send(r.s, k, "x", 1, &to_, 9, r.now) == NET_OK); CHECK(r.ntx == 1); \
        CHECK(r32(r.tx[0].f + 28) == (want_src)); CHECK(r32(r.tx[0].f + 38) == (want_hop)); } while (0)
    SRC_FOR(PEER, OUR, PEER);
    SRC_FOR(IPA(192, 168, 5, 9), IPA(192, 168, 5, 1), IPA(192, 168, 5, 9));
    SRC_FOR(IPA(172, 16, 9, 9), IPA(172, 16, 0, 1), IPA(172, 16, 9, 9));
    SRC_FOR(IPA(8, 8, 4, 4), IPA(192, 168, 5, 1), IPA(192, 168, 5, 254));
    /* A bound source is kept, and keeps its interface. */
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr a = net_addr4(IPA(172, 16, 0, 1));
    CHECK(net_sock_bind(r.s, k, &a, 0) == NET_OK);
    struct net_addr far = net_addr4(IPA(8, 8, 4, 5));
    CHECK(net_sock_send(r.s, k, "x", 1, &far, 9, r.now) == NET_ENETUNREACH);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_sock_send(r.s, k, "x", 1, &lo, 9, r.now) == NET_EADDRNOTAVAIL);
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_bind(r.s, k, &lo, 0) == NET_OK);
    CHECK(net_sock_send(r.s, k, "x", 1, &far, 9, r.now) == NET_ENETUNREACH);
    /* A source that connect chose is chosen again by the next connect; a bound one stays. */
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr near = net_addr4(PEER), got;
    uint16_t port, port2;
    CHECK(net_sock_connect(r.s, k, &lo, 9) == NET_OK);
    CHECK(net_sock_name(r.s, k, &got, &port) == NET_OK && got.u.v4 == IPA(127, 0, 0, 1));
    CHECK(net_sock_connect(r.s, k, &near, 9) == NET_OK);
    CHECK(net_sock_name(r.s, k, &got, &port2) == NET_OK && got.u.v4 == OUR && port2 == port);
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_bind(r.s, k, &lo, 0) == NET_OK);
    /* A subnet's broadcast is sent only when asked for. */
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr sub_all = net_addr4(IPA(10, 0, 0, 255));
    CHECK(net_sock_send(r.s, k, "x", 1, &sub_all, 9, r.now) == NET_EACCES);
    CHECK(net_sock_connect(r.s, k, &sub_all, 9) == NET_EACCES);
    CHECK(net_sock_set(r.s, k, NET_OPT_BROADCAST, 1) == NET_OK);
    rig_clear(&r);
    CHECK(net_sock_send(r.s, k, "x", 1, &sub_all, 9, r.now) == NET_OK);
    CHECK(r.ntx == 1 && !memcmp(r.tx[0].f, MAC_ALL, 6));
    net_sock_close(r.s, k);
    k = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_bind(r.s, k, &lo, 0) == NET_OK);
    /* Multicast sending is not built. */
    struct net_addr mc = net_addr4(IPA(224, 0, 0, 1));
    CHECK(net_sock_send(r.s, k, "x", 1, &mc, 9, r.now) == NET_EINVAL);
    rig_done(&r);
}

static void test_loopback(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_sock *a = rig_udp(&r, 100), *b = rig_udp(&r, 200);
    char buf[70000];
    struct net_msg m;
    static const uint32_t self[] = { IPA(127, 0, 0, 1), IPA(127, 9, 9, 9), OUR };
    for (int i = 0; i < 3; i++) {
        struct net_addr to = net_addr4(self[i]);
        CHECK(net_sock_send(r.s, a, "self", 4, &to, 200, r.now) == NET_OK);
        CHECK(net_sock_recv(r.s, b, buf, sizeof(buf), &m) == 4 && m.ifindex == NET_LOOPBACK && m.port == 100);
        CHECK(m.from.u.v4 == (self[i] == OUR ? OUR : IPA(127, 0, 0, 1)));
        /* An answer to where it came from. */
        CHECK(net_sock_send(r.s, b, "re", 2, &m.from, m.port, r.now) == NET_OK);
        CHECK(net_sock_recv(r.s, a, buf, sizeof(buf), &m) == 2 && m.port == 200);
        CHECK(m.from.u.v4 == (self[i] == OUR ? OUR : IPA(127, 0, 0, 1)));
    }
    CHECK(r.ntx == 0);
    /* The largest datagram goes whole. */
    static char big[NET_UDP_MAX];
    memset(big, 'z', sizeof(big));
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_sock_send(r.s, a, big, sizeof(big), &lo, 200, r.now) == NET_OK);
    CHECK(net_sock_recv(r.s, b, buf, sizeof(buf), &m) == NET_UDP_MAX && !memcmp(buf, big, NET_UDP_MAX));
    /* A closed port: the error comes back at once. */
    CHECK(net_sock_connect(r.s, a, &lo, 9) == NET_OK);
    CHECK(net_sock_send(r.s, a, "x", 1, NULL, 0, r.now) == NET_OK);
    CHECK(net_sock_recv(r.s, a, buf, sizeof(buf), &m) == NET_ECONNREFUSED);
    CHECK(net_sock_recv(r.s, a, buf, sizeof(buf), &m) == NET_EAGAIN);
    CHECK(r.ntx == 0);
    rig_done(&r);
}

static int woke;
static void wake(void *ctx) { (void)ctx; woke++; }

static void test_sockets(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    uint8_t f[1600], buf[2000];
    struct net_msg m;
    struct net_sock_err e;
    struct net_addr any = net_addr4(0), our = net_addr4(OUR), peer = net_addr4(PEER), bad = net_addr4(IPA(1, 1, 1, 1));
    struct net_sock *w = rig_udp(&r, 7);
    CHECK(net_sock_open(r.s, 9) == NULL);
    struct net_sock *k = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_bind(r.s, k, &any, 7) == NET_EADDRINUSE);
    CHECK(net_sock_bind(r.s, k, &our, 7) == NET_EADDRINUSE);
    CHECK(net_sock_bind(r.s, k, &bad, 8) == NET_EADDRNOTAVAIL);
    struct net_addr v6 = { .family = 6 };
    CHECK(net_sock_bind(r.s, k, &v6, 8) == NET_EINVAL);
    CHECK(net_sock_send(r.s, k, "x", 1, NULL, 0, r.now) == NET_EDESTADDRREQ);
    CHECK(net_sock_send(r.s, k, "x", 1, &peer, 0, r.now) == NET_EINVAL);
    struct net_addr zero = net_addr4(0);
    CHECK(net_sock_send(r.s, k, "x", 1, &zero, 9, r.now) == NET_EINVAL);
    CHECK(net_sock_connect(r.s, k, &zero, 9) == NET_EINVAL);
    CHECK(net_sock_connect(r.s, k, &peer, 0) == NET_EINVAL);
    CHECK(net_sock_bind(r.s, k, &our, 8) == NET_OK);
    CHECK(net_sock_bind(r.s, k, &our, 9) == NET_EINVAL);        /* bound already */
    struct net_addr got;
    uint16_t port;
    CHECK(net_sock_name(r.s, k, &got, &port) == NET_OK && got.u.v4 == OUR && port == 8);
    CHECK(net_sock_set(r.s, k, NET_OPT_TTL, 0) == NET_EINVAL);
    CHECK(net_sock_set(r.s, k, NET_OPT_TTL, 256) == NET_EINVAL);
    CHECK(net_sock_set(r.s, k, 99, 1) == NET_EINVAL);
    CHECK(net_sock_set(r.s, k, NET_OPT_IFINDEX, 7) == NET_ENODEV);
    CHECK(net_sock_set(r.s, k, NET_OPT_TTL, 3) == NET_OK);
    CHECK(net_sock_send(r.s, k, "x", 1, &peer, 9, r.now) == NET_OK);
    CHECK(r.tx[r.ntx - 1].f[22] == 3);
    /* The address wins over the wildcard; the connected peer over both. */
    struct net_sock *c = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_connect(r.s, c, &peer, 4000) == NET_OK);
    CHECK(net_sock_name(r.s, c, &got, &port) == NET_OK && got.u.v4 == OUR && port >= NET_EPHEMERAL_LO);
    uint16_t cport = port;
    net_sock_notify(r.s, c, wake, NULL);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4001, cport, "no", 2));      /* another port: not ours */
    rig_in(&r, f, b_frame_udp(f, IPA(10, 0, 0, 3), OUR, 4000, cport, "no", 2));
    CHECK(woke == 0 && net_sock_recv(r.s, c, buf, sizeof(buf), &m) == NET_EAGAIN);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, cport, "yes", 3));
    CHECK(woke == 1 && net_sock_recv(r.s, c, buf, sizeof(buf), &m) == 3);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 1, 8, "bound", 5));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 5);
    /* A datagram cut to the buffer tells its full length. */
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 1, 7, "0123456789", 10));
    CHECK(net_sock_recv(r.s, w, buf, 4, &m) == 4 && m.len == 10 && !memcmp(buf, "0123", 4));
    CHECK(net_sock_recv(r.s, w, buf, 4, NULL) == NET_EAGAIN);
    /* Checksum 0: none was made (IPv4 allows it). */
    size_t n = b_frame_udp(f, PEER, OUR, 1, 7, "nosum", 5);
    w16(f + 40, 0);
    rig_in(&r, f, n);
    CHECK(net_sock_recv(r.s, w, buf, sizeof(buf), &m) == 5);
    /* A sum that comes out 0 is sent as 0xffff: find such a datagram. */
    for (unsigned v = 0; v < 65536; v++) {
        uint8_t d[2] = { (uint8_t)(v >> 8), (uint8_t)v };
        rig_clear(&r);
        CHECK(net_sock_send(r.s, w, d, 2, &peer, 9, r.now) == NET_OK);
        CHECK(r16(r.tx[0].f + 40) != 0);
        if (r16(r.tx[0].f + 40) == 0xffff)
            break;
        CHECK(v < 65535);
    }
    /* A socket tied to another interface hears nothing from this one. */
    struct net_sock *t = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_set(r.s, t, NET_OPT_IFINDEX, NET_LOOPBACK) == NET_OK);
    CHECK(net_sock_bind(r.s, t, NULL, 55) == NET_OK);
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 1, 55, "not for it", 10));
    CHECK(net_sock_recv(r.s, t, buf, sizeof(buf), &m) == NET_EAGAIN);
    net_sock_close(r.s, t);
    /* The queue is bounded. */
    for (int i = 0; i < NET_RQ_PACKETS + 10; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 1, 7, "q", 1));
    CHECK(rig_stats(&r).rq_full == 10);
    int cnt = 0;
    while (net_sock_recv(r.s, w, buf, sizeof(buf), &m) == 1)
        cnt++;
    CHECK(cnt == NET_RQ_PACKETS);
    static uint8_t big[60000];
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    for (int i = 0; i < 6; i++)
        CHECK(net_sock_send(r.s, k, big, 0, &lo, 7, r.now) != NET_OK);      /* a bound source */
    struct net_sock *s = net_sock_open(r.s, NET_SOCK_UDP);
    for (int i = 0; i < 10; i++)
        CHECK(net_sock_send(r.s, s, big, sizeof(big), &lo, 7, r.now) == NET_OK);
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.pool_used <= NET_RQ_BYTES + 4096);
    cnt = 0;
    while (net_sock_recv(r.s, w, buf, sizeof(buf), &m) >= 0)
        cnt++;
    CHECK(cnt == (int)(NET_RQ_BYTES / sizeof(big)));
    /* ICMP errors reach the socket they are about, and no other. */
    CHECK(net_sock_send(r.s, c, "err", 3, NULL, 0, r.now) == NET_OK);
    static uint8_t sentip[64], msg[128];
    memcpy(sentip, r.tx[r.ntx - 1].f + 14, 31);
    static const struct { unsigned type, code, mtu; int err; } codes[] = {
        { 3, 0, 0, NET_ENETUNREACH }, { 3, 1, 0, NET_EHOSTUNREACH }, { 3, 3, 0, NET_ECONNREFUSED },
        { 3, 4, 1400, NET_EMSGSIZE }, { 3, 13, 0, NET_EHOSTUNREACH }, { 11, 0, 0, NET_EHOSTUNREACH },
        { 12, 0, 0, NET_EPROTO }, { 3, 2, 0, NET_EPROTO },
    };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        size_t ml = b_icmp(msg, codes[i].type, codes[i].code, codes[i].mtu, sentip, 31);
        rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
        CHECK(net_sock_error(r.s, k, &e) == 0 && net_sock_error(r.s, w, &e) == 0);
        CHECK(net_sock_error(r.s, c, &e) == 1 && e.err == codes[i].err && e.mtu == codes[i].mtu
              && e.dst.u.v4 == PEER && e.port == 4000 && e.icmp_type == codes[i].type
              && e.icmp_code == codes[i].code);
    }
    /* Source quench and redirect: ignored (RFC 6633). */
    for (unsigned t = 4; t <= 5; t++) {
        size_t ml = b_icmp(msg, t, 0, 0, sentip, 31);
        rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
        CHECK(net_sock_error(r.s, c, &e) == 0);
    }
    /* A quoted datagram that is not one of ours, or too little of it. */
    static const struct { int at; uint8_t v; } wrong[] = {
        { 15, 9 },      /* source not us */
        { 19, 9 },      /* to someone else than the peer */
        { 21, 1 },      /* another source port */
        { 23, 1 },      /* another destination port */
        { 9, 6 },       /* not UDP */
        { 7, 1 },       /* a later fragment */
        { 0, 0x46 },    /* a header longer than what was quoted allows */
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        uint8_t q[64];
        memcpy(q, sentip, 31);
        q[wrong[i].at] = wrong[i].v;
        size_t ml = b_icmp(msg, 3, 3, 0, q, wrong[i].at == 0 ? 28 : 31);
        rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
        CHECK(net_sock_error(r.s, c, &e) == 0);
    }
    /* An error in a link broadcast is not believed. */
    size_t ml = b_icmp(msg, 3, 3, 0, sentip, 31);
    n = b_frame_ip(f, PEER, 0xffffffffu, 1, msg, ml, 1, 0);
    memcpy(f, MAC_ALL, 6);
    rig_in(&r, f, n);
    CHECK(net_sock_error(r.s, c, &e) == 0);
    /* A quoted source that is not ours, to a socket bound to no address. */
    struct net_sock *u3 = rig_udp(&r, 91);
    CHECK(net_sock_send(r.s, u3, "err", 3, &peer, 4000, r.now) == NET_OK);
    static uint8_t q3[64];
    memcpy(q3, r.tx[r.ntx - 1].f + 14, 31);
    q3[15] = 9;
    size_t l3 = b_icmp(msg, 3, 3, 0, q3, 31);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, l3, 1, 0));
    CHECK(net_sock_error(r.s, u3, &e) == 0);
    net_sock_close(r.s, u3);
    ml = b_icmp(msg, 3, 3, 0, sentip, 31);
    /* The connected socket reports on send too, and once. */
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_send(r.s, c, "y", 1, NULL, 0, r.now) == NET_ECONNREFUSED);
    CHECK(net_sock_send(r.s, c, "y", 1, NULL, 0, r.now) == NET_OK);
    /* An unconnected socket gets errors too, but recv goes on. */
    struct net_sock *u2 = rig_udp(&r, 90);
    CHECK(net_sock_send(r.s, u2, "err", 3, &peer, 4000, r.now) == NET_OK);
    memcpy(sentip, r.tx[r.ntx - 1].f + 14, 31);
    ml = b_icmp(msg, 3, 3, 0, sentip, 31);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_recv(r.s, u2, buf, sizeof(buf), &m) == NET_EAGAIN);
    CHECK(net_sock_send(r.s, u2, "z", 1, &peer, 4000, r.now) == NET_OK);
    CHECK(net_sock_error(r.s, u2, &e) == 1 && e.err == NET_ECONNREFUSED);
    rig_done(&r);
}

static void test_ports(void)
{
    static struct rig r;
    rig_init(&r);
    r.e.rng = 7;
    static struct net_sock *k[NET_SOCK_MAX + 1];
    static uint8_t seen[65536 / 8];
    struct net_addr got;
    uint16_t port;
    int high = 0, stepped = 0, last = 0;
    for (int i = 0; i < NET_SOCK_MAX; i++) {
        k[i] = net_sock_open(r.s, NET_SOCK_UDP);
        CHECK(k[i] && net_sock_bind(r.s, k[i], NULL, 0) == NET_OK);
        CHECK(net_sock_name(r.s, k[i], &got, &port) == NET_OK);
        CHECK(port >= NET_EPHEMERAL_LO && !(seen[port / 8] & 1 << port % 8));
        seen[port / 8] |= (uint8_t)(1 << port % 8);
        high += port > 32768;
        stepped += port == last + 1;
        last = port;
    }
    CHECK(high > 60 && high < 200 && stepped < 4);      /* unpredictable */
    CHECK(net_sock_open(r.s, NET_SOCK_UDP) == NULL);
    for (int i = 0; i < NET_SOCK_MAX; i++)
        net_sock_close(r.s, k[i]);
    /* A random source that always says the same: still a free port each time. */
    r.e.rng = 0;
    for (int i = 0; i < 20; i++) {
        k[i] = net_sock_open(r.s, NET_SOCK_UDP);
        CHECK(net_sock_bind(r.s, k[i], NULL, 0) == NET_OK);
        CHECK(net_sock_name(r.s, k[i], &got, &port) == NET_OK && port == NET_EPHEMERAL_LO + i);
    }
    /* The same port on two interfaces' sockets does not clash. */
    struct net_sock *a = net_sock_open(r.s, NET_SOCK_UDP), *b = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_set(r.s, a, NET_OPT_IFINDEX, r.ifi) == NET_OK);
    CHECK(net_sock_set(r.s, b, NET_OPT_IFINDEX, NET_LOOPBACK) == NET_OK);
    CHECK(net_sock_bind(r.s, a, NULL, 50) == NET_OK && net_sock_bind(r.s, b, NULL, 50) == NET_OK);
    CHECK(net_sock_set(r.s, a, NET_OPT_IFINDEX, 0) == NET_EADDRINUSE);
    CHECK(net_sock_set(r.s, b, NET_OPT_IFINDEX, r.ifi) == NET_EADDRINUSE);
    CHECK(net_sock_set(r.s, b, NET_OPT_IFINDEX, NET_LOOPBACK) == NET_OK);
    /* ... nor by connect choosing an address another socket holds that port at. */
    struct net_sock *c = net_sock_open(r.s, NET_SOCK_UDP), *d = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr near = net_addr4(PEER), lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_sock_connect(r.s, c, &near, 9) == NET_OK);
    CHECK(net_sock_name(r.s, c, &got, &port) == NET_OK);
    CHECK(net_sock_bind(r.s, d, &lo, port) == NET_OK);
    CHECK(net_sock_connect(r.s, c, &lo, 9) == NET_EADDRINUSE);
    r.e.fail_after = 0;
    CHECK(net_sock_open(r.s, NET_SOCK_UDP) == NULL);
    r.e.fail_after = -1;
    rig_done(&r);       /* open sockets are freed with the stack */
}

static void test_ping(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    uint8_t f[1600], msg[128], buf[128];
    struct net_msg m;
    struct net_sock_err e;
    struct net_addr peer = net_addr4(PEER);
    struct net_sock *k = net_sock_open(r.s, NET_SOCK_ECHO);
    CHECK(net_sock_bind(r.s, k, NULL, 0x1234) == NET_OK);
    CHECK(net_sock_send(r.s, k, "ping-c2o", 8, &peer, 1, r.now) == NET_OK);
    CHECK(r.ntx == 1 && r.tx[0].f[34] == 8 && r16(r.tx[0].f + 38) == 0x1234 && r16(r.tx[0].f + 40) == 1);
    CHECK(t_cksum(r.tx[0].f + 34, 16, 0) == 0);
    static uint8_t sentip[64];
    memcpy(sentip, r.tx[0].f + 14, 36);
    size_t ml = b_icmp(msg, 0, 0, 0x99990001, "ping-c2o", 8);       /* another identifier */
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == NET_EAGAIN);
    ml = b_icmp(msg, 0, 0, 0x12340001, "ping-c2o", 8);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 8 && m.port == 1 && m.from.u.v4 == PEER
          && !memcmp(buf, "ping-c2o", 8));
    /* A UDP socket with that port number gets nothing of it. */
    struct net_sock *u = rig_udp(&r, 0x1234);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_recv(r.s, u, buf, sizeof(buf), &m) == NET_EAGAIN);
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 8);
    ml = b_icmp(msg, 3, 1, 0, sentip, 36);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_error(r.s, u, &e) == 0);
    CHECK(net_sock_error(r.s, k, &e) == 1 && e.err == NET_EHOSTUNREACH && e.port == 1);
    /* Only an echo request of ours counts: a quoted reply does not. */
    sentip[20] = 0;
    ml = b_icmp(msg, 3, 1, 0, sentip, 36);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_error(r.s, k, &e) == 0);
    static uint8_t big[NET_UDP_MAX + 1];
    CHECK(net_sock_send(r.s, k, big, NET_UDP_MAX + 1, &peer, 2, r.now) == NET_EMSGSIZE);
    /* Connected: replies from others are not for us. */
    CHECK(net_sock_connect(r.s, k, &peer, 0) == NET_OK);
    ml = b_icmp(msg, 0, 0, 0x12340002, "x", 1);
    rig_in(&r, f, b_frame_ip(f, IPA(10, 0, 0, 3), OUR, 1, msg, ml, 1, 0));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == NET_EAGAIN);
    rig_clear(&r);
    CHECK(net_sock_send(r.s, k, "x", 1, NULL, 2, r.now) == NET_OK);
    CHECK(r.ntx == 1 && r16(r.tx[0].f + 40) == 2);
    /* Ping ourselves over the loopback. */
    struct net_sock *s = net_sock_open(r.s, NET_SOCK_ECHO);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_sock_send(r.s, s, "me", 2, &lo, 9, r.now) == NET_OK);
    CHECK(net_sock_recv(r.s, s, buf, sizeof(buf), &m) == 2 && m.port == 9);
    rig_done(&r);
}

int main(void)
{
    test_model();
    test_routes();
    test_addr();
    test_source();
    test_loopback();
    test_sockets();
    test_ports();
    test_ping();
    CHECK_DONE("test_net_route");
}
