/* IPv4 and ICMP, receive and send: frames with their exact bytes, every
 * truncation, options, strange sources. Our own code. */
#include "net_test.h"

#define H_ECHOREQ "02000000000102000000000208004500002442420000400124950a0000020a0000010800a7271234000170696e672d63326f00000000000000000000"
#define H_ECHOREP "020000000002020000000001080045000024aaab00004001bc2b0a0000010a0000020000af271234000170696e672d63326f00000000000000000000"
#define H_UDPIN "02000000000102000000000208004500002111110000401155b90a0000020a0000010fa00007000d985868656c6c6f00000000000000000000000000"
#define H_UDPOUT "020000000002020000000001080045000021ccd40000401199f50a0000010a00000200070fa0000d985868656c6c6f00000000000000000000000000"
#define H_CLOSED "02000000000102000000000208004500002122220000401144a80a0000020a0000010fa00009000d985668656c6c6f00000000000000000000000000"
#define H_UNREACH "02000000000202000000000108004500003daaab00004001bc120a0000010a0000020303111e000000004500002122220000401144a80a0000020a0000010fa00009000d985668656c6c6f"

/* An echo request from src to dst in an Ethernet frame to us. */
static size_t echo(uint8_t *f, uint32_t src, uint32_t dst)
{
    uint8_t m[64];
    return b_frame_ip(f, src, dst, 1, m, b_icmp(m, 8, 0, 0x12340001, "ping-c2o", 8), 1, 0);
}
static void ready(struct rig *r)
{
    rig_init(r);
    rig_peer(r, PEER, MAC_PEER);
}

static void test_frames(void)
{
    static struct rig r;
    uint8_t f[128], want[128];
    ready(&r);
    size_t n = unhex(H_ECHOREQ, f);
    rig_in(&r, f, n);
    size_t wn = unhex(H_ECHOREP, want);
    CHECK(r.ntx == 1 && r.tx[0].len == wn && !memcmp(r.tx[0].f, want, wn));
    CHECK(rig_stats(&r).icmp_echo_replied == 1);
    rig_done(&r);

    ready(&r);                  /* the first identification went with the question in ready() */
    struct net_sock *k = rig_udp(&r, 7);
    rig_in(&r, f, unhex(H_UDPIN, f));
    char buf[64];
    struct net_msg m;
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 5 && !memcmp(buf, "hello", 5));
    CHECK(m.from.family == NET_AF_INET4 && m.from.u.v4 == PEER && m.port == 4000 && m.len == 5);
    CHECK(m.ifindex == r.ifi && m.ttl == 64);
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == NET_EAGAIN);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_sock_send(r.s, k, "hello", 5, &to, 4000, r.now) == NET_OK);
    wn = unhex(H_UDPOUT, want);
    CHECK(r.ntx == 1 && r.tx[0].len == wn && !memcmp(r.tx[0].f, want, wn));
    rig_done(&r);

    ready(&r);
    n = unhex(H_CLOSED, f);
    rig_in(&r, f, n);
    wn = unhex(H_UNREACH, want);
    CHECK(r.ntx == 1 && r.tx[0].len == wn && !memcmp(r.tx[0].f, want, wn));
    CHECK(rig_stats(&r).udp_no_port == 1 && rig_stats(&r).icmp_errors_sent == 1);
    rig_done(&r);
}

static void test_truncations(void)
{
    static const char *good[] = { H_ECHOREQ, H_UDPIN, H_CLOSED, H_UNREACH };
    static const size_t whole[] = { 50, 47, 47, 75 };     /* without the padding */
    static struct rig r;
    for (int g = 0; g < 4; g++) {
        uint8_t f[128];
        size_t n = unhex(good[g], f);
        if (g == 3) {           /* turned around: an error arriving at us */
            uint8_t *ip = f + 14, *q = ip + 28;
            memcpy(f, MAC_OUR, 6);
            memcpy(f + 6, MAC_PEER, 6);
            w32(ip + 12, PEER);
            w32(ip + 16, OUR);
            w32(q + 12, OUR);
            w32(q + 16, PEER);
            b_ip_fix(q);
            w16(ip + 22, 0);
            w16(ip + 22, t_cksum(ip + 20, 41, 0));
            b_ip_fix(ip);
        }
        for (size_t cut = 0; cut <= n; cut++) {
            ready(&r);
            struct net_sock *k = rig_udp(&r, g == 3 ? 4000 : 7);
            rig_in(&r, f, cut);
            char buf[64];
            struct net_msg m;
            struct net_sock_err e;
            int got = net_sock_recv(r.s, k, buf, sizeof(buf), &m) >= 0;
            int err = net_sock_error(r.s, k, &e);
            int full = cut >= whole[g];
            CHECK(r.ntx == (full && (g == 0 || g == 2)));
            CHECK(got == (full && g == 1));
            CHECK(err == (full && g == 3));
            if (err)
                CHECK(e.err == NET_ECONNREFUSED && e.dst.u.v4 == PEER && e.port == 9
                      && e.icmp_type == 3 && e.icmp_code == 3);
            rig_done(&r);
        }
    }
}

static void test_header(void)
{
    static struct rig r;
    uint8_t f[128];
    ready(&r);
    size_t n = echo(f, PEER, OUR);
    uint8_t *ip = f + 14;
#define BAD(at, v, field, fix) do { uint8_t g[128]; memcpy(g, f, n); g[14 + (at)] = (v); if (fix) b_ip_fix(g + 14); \
        uint64_t was = rig_stats(&r).field; rig_clear(&r); rig_in(&r, g, n); \
        CHECK(r.ntx == 0); CHECK(rig_stats(&r).field == was + 1); } while (0)
    BAD(0, 0x65, ip_bad_header, 1);             /* version 6 */
    BAD(0, 0x44, ip_bad_header, 0);             /* header of 16 bytes */
    BAD(0, 0x4f, ip_bad_header, 0);             /* 60 bytes: more than the total */
    BAD(3, 19, ip_bad_header, 1);               /* total shorter than the header */
    BAD(3, 47, ip_bad_header, 1);               /* total longer than the frame (46) */
    BAD(10, ip[10] ^ 1, ip_bad_checksum, 0);
#undef BAD
    /* An unknown protocol is answered with "protocol unreachable". */
    rig_clear(&r);
    n = b_frame_ip(f, PEER, OUR, 99, "abcdefghij", 10, 1, 0);
    rig_in(&r, f, n);
    CHECK(r.ntx == 1 && r.tx[0].f[34] == 3 && r.tx[0].f[35] == 2);
    /* TTL 0 and 1 are accepted by a host (RFC 1122 3.2.1.7). */
    for (int ttl = 0; ttl < 2; ttl++) {
        n = echo(f, PEER, OUR);
        f[22] = (uint8_t)ttl;
        b_ip_fix(f + 14);
        rig_clear(&r);
        rig_in(&r, f, n);
        CHECK(r.ntx == 1 && r.tx[0].f[22] == 64);
    }
    rig_done(&r);
}

/* An echo request with option bytes (opts, a multiple of 4). */
static size_t echo_opts(uint8_t *f, const uint8_t *opts, size_t n)
{
    uint8_t m[64];
    size_t ml = b_icmp(m, 8, 0, 0x12340001, "ping-c2o", 8);
    b_eth(f, MAC_OUR, MAC_PEER, 0x0800);
    uint8_t *ip = f + 14;
    b_ip(ip, PEER, OUR, 1, NULL, 0, 1, 0);
    ip[0] = (uint8_t)(0x40 | (20 + n) / 4);
    w16(ip + 2, (unsigned)(20 + n + ml));
    memcpy(ip + 20, opts, n);
    memcpy(ip + 20 + n, m, ml);
    b_ip_fix(ip);
    return 14 + 20 + n + ml;
}

static void test_options(void)
{
    static struct rig r;
    uint8_t f[256];
    ready(&r);
    static const struct { uint8_t o[8]; int ok, route; } t[] = {
        { { 1, 1, 1, 0 }, 1, 0 },                   /* no-ops and the end */
        { { 7, 7, 4, 0, 0, 0, 0, 0 }, 1, 0 },       /* record route: passed over */
        { { 148, 4, 0, 0 }, 1, 0 },                 /* router alert */
        { { 0, 7, 0, 0 }, 1, 0 },                   /* nothing counts after the end */
        { { 7, 0, 0, 0 }, 0, 0 },                   /* length 0: a loop for the careless */
        { { 7, 1, 0, 0 }, 0, 0 },
        { { 7, 5, 0, 0 }, 0, 0 },                   /* longer than the header */
        { { 1, 1, 1, 7 }, 0, 0 },                   /* no length byte */
        { { 131, 7, 4, 10, 0, 0, 2, 0 }, 0, 1 },    /* loose source route */
        { { 1, 137, 7, 4, 10, 0, 0, 2 }, 0, 1 },    /* strict source route */
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        size_t len = (i == 1 || i >= 8) ? 8 : 4;
        size_t n = echo_opts(f, t[i].o, len);
        struct net_stats a = rig_stats(&r);
        rig_clear(&r);
        rig_in(&r, f, n);
        CHECK(r.ntx == t[i].ok);
        CHECK(rig_stats(&r).ip_bad_option - a.ip_bad_option == (uint64_t)(!t[i].ok && !t[i].route));
        CHECK(rig_stats(&r).ip_source_route - a.ip_source_route == (uint64_t)t[i].route);
        if (t[i].ok)
            CHECK(r.tx[0].f[14] == 0x45 && !memcmp(r.tx[0].f + 42, "ping-c2o", 8));
    }
    /* 40 bytes of options. */
    uint8_t o[40];
    memset(o, 1, 40);
    rig_clear(&r);
    rig_in(&r, f, echo_opts(f, o, 40));
    CHECK(r.ntx == 1);
    rig_done(&r);
}

static void test_addresses(void)
{
    static struct rig r;
    uint8_t f[128];
    ready(&r);
#define TRY(src, dst, edst, field, replies) do { size_t n_ = echo(f, src, dst); memcpy(f, edst, 6); \
        struct net_stats a_ = rig_stats(&r); rig_clear(&r); rig_in(&r, f, n_); \
        CHECK(r.ntx == (replies)); CHECK(rig_stats(&r).field == a_.field + 1); } while (0)
    TRY(IPA(224, 0, 0, 1), OUR, MAC_OUR, ip_martian, 0);
    TRY(0xffffffffu, OUR, MAC_OUR, ip_martian, 0);
    TRY(IPA(240, 0, 0, 1), OUR, MAC_OUR, ip_martian, 0);
    TRY(IPA(0, 1, 2, 3), OUR, MAC_OUR, ip_martian, 0);
    TRY(0, OUR, MAC_OUR, ip_martian, 0);                    /* 0.0.0.0 only to the broadcast */
    TRY(IPA(127, 0, 0, 1), OUR, MAC_OUR, ip_martian, 0);
    TRY(PEER, IPA(127, 0, 0, 1), MAC_OUR, ip_martian, 0);
    TRY(PEER, IPA(0, 0, 0, 0), MAC_OUR, ip_martian, 0);
    TRY(IPA(10, 0, 0, 255), OUR, MAC_OUR, ip_martian, 0);   /* from the subnet's broadcast */
    TRY(OUR, OUR, MAC_OUR, ip_spoofed, 0);                  /* our own address from outside */
    TRY(IPA(10, 7, 0, 2), OUR, MAC_OUR, ip_spoofed, 0);     /* no route back through this interface */
    TRY(PEER, IPA(10, 0, 0, 9), MAC_OUR, ip_not_ours, 0);
    TRY(PEER, IPA(224, 0, 0, 9), MAC_OUR, ip_not_ours, 0);
    TRY(PEER, OUR, MAC_ALL, ip_not_ours, 0);                /* unicast in a link broadcast */
    TRY(PEER, OUR, MAC_EVIL, rx_not_for_us, 0);
    TRY(PEER, 0xffffffffu, MAC_ALL, icmp_ignored, 0);       /* no answer to a broadcast ping */
    TRY(PEER, IPA(10, 0, 0, 255), MAC_ALL, icmp_ignored, 0);
    static const uint8_t allhosts[6] = { 1, 0, 0x5e, 0, 0, 1 };
    TRY(PEER, IPA(224, 0, 0, 1), allhosts, icmp_ignored, 0);
#undef TRY
    /* A multicast Ethernet source is no host's. */
    size_t n = echo(f, PEER, OUR);
    f[6] |= 1;
    rig_clear(&r);
    rig_in(&r, f, n);
    CHECK(r.ntx == 0 && rig_stats(&r).rx_bad_frame == 1);
    /* Another type. */
    n = echo(f, PEER, OUR);
    w16(f + 12, 0x86dd);
    rig_in(&r, f, n);
    CHECK(r.ntx == 0 && rig_stats(&r).rx_other_type == 1);
    /* A default route: now the far source is fine. */
    struct net_route def = { .gateway = PEER, .ifindex = (uint8_t)r.ifi };
    CHECK(net_route_add(r.s, &def) == NET_OK);
    rig_clear(&r);
    rig_in(&r, f, echo(f, IPA(10, 7, 0, 2), OUR));
    CHECK(r.ntx == 1 && !memcmp(r.tx[0].f, MAC_PEER, 6) && r32(r.tx[0].f + 30) == IPA(10, 7, 0, 2));
    rig_done(&r);
}

/* The way back must be the interface it came in on, unless the interface is loose. */
static void test_reverse_path(void)
{
    static struct rig r;
    uint8_t f[128];
    for (int loose = 0; loose < 2; loose++) {
        rig_ifflags = loose ? NET_IF_RPF_LOOSE : 0;
        rig_init(&r);
        rig_ifflags = 0;
        struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
        memcpy(c.mac, MAC_OUR, 6);
        c.mac[5] = 9;
        int b = net_if_add(r.s, &c);
        CHECK(net_if_set_up(r.s, b, 1, r.now) == NET_OK);
        CHECK(net_addr_add(r.s, b, IPA(172, 16, 0, 1), 24, r.now) == NET_OK);
        /* From interface b's subnet, arriving on b and then on the first. */
        size_t n = echo(f, IPA(172, 16, 0, 2), IPA(172, 16, 0, 1));
        memcpy(f, c.mac, 6);
        struct pbuf *p = pb_alloc(net_pool(r.s), 0, (uint32_t)n, 0);
        memcpy(p->data, f, n);
        net_input(r.s, b, p, r.now);
        CHECK(rig_stats(&r).ip_spoofed == 0 && rig_stats(&r).icmp_echo_replied == 1);
        struct net_sock *k = rig_udp(&r, 7);
        struct net_msg m;
        char buf[16];
        rig_in(&r, f, b_frame_udp(f, IPA(172, 16, 0, 2), OUR, 5, 7, "x", 1));
        CHECK(rig_stats(&r).ip_spoofed == (uint64_t)!loose);
        CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == (loose ? 1 : NET_EAGAIN));
        rig_done(&r);
    }
}

static void test_down_and_bare(void)
{
    static struct rig r;
    uint8_t f[128], buf[64];
    struct net_msg m;
    ready(&r);
    CHECK(net_if_set_up(r.s, r.ifi, 0, r.now) == NET_OK);
    rig_clear(&r);
    uint64_t heard = rig_stats(&r).rx_frames;
    rig_in(&r, f, echo(f, PEER, OUR));
    CHECK(r.ntx == 0 && rig_stats(&r).rx_frames == heard);
    struct net_sock *k = rig_udp(&r, 9);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_sock_send(r.s, k, "x", 1, &to, 9, r.now) == NET_ENETUNREACH);
    rig_done(&r);

    /* No address yet (DHCP): broadcast from 0.0.0.0, take the answer. */
    rig_bare(&r, 1500);
    k = rig_udp(&r, 68);
    struct net_addr all = net_addr4(0xffffffffu);
    CHECK(net_sock_send(r.s, k, "dis", 3, &all, 67, r.now) == NET_EACCES);
    CHECK(net_sock_set(r.s, k, NET_OPT_BROADCAST, 1) == NET_OK);
    CHECK(net_sock_send(r.s, k, "dis", 3, &all, 67, r.now) == NET_ENETUNREACH);
    CHECK(net_sock_set(r.s, k, NET_OPT_IFINDEX, r.ifi) == NET_OK);
    CHECK(net_sock_send(r.s, k, "dis", 3, &all, 67, r.now) == NET_OK);
    CHECK(r.ntx == 1 && !memcmp(r.tx[0].f, MAC_ALL, 6) && r32(r.tx[0].f + 26) == 0
          && r32(r.tx[0].f + 30) == 0xffffffffu);
    rig_clear(&r);
    /* The offer comes to the address we do not have yet. */
    rig_in(&r, f, b_frame_udp(f, PEER, IPA(10, 0, 0, 50), 67, 68, "offer", 5));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 5);
    rig_in(&r, f, b_frame_udp(f, PEER, 0xffffffffu, 67, 68, "ack", 3));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 3);
    /* But only for sockets tied to that interface, and no errors go out. */
    struct net_sock *o = rig_udp(&r, 70);
    rig_in(&r, f, b_frame_udp(f, PEER, IPA(10, 0, 0, 50), 67, 70, "no", 2));
    CHECK(net_sock_recv(r.s, o, buf, sizeof(buf), &m) == NET_EAGAIN);
    rig_in(&r, f, b_frame_udp(f, PEER, IPA(10, 0, 0, 50), 67, 71, "no", 2));
    rig_in(&r, f, echo(f, PEER, IPA(10, 0, 0, 50)));
    CHECK(r.ntx == 0 && rig_stats(&r).ip_not_ours == 1);          /* only UDP gets in */
    rig_done(&r);
}

static void test_rate(void)
{
    static struct rig r;
    uint8_t f[128];
    ready(&r);
    rig_clear(&r);
    for (int i = 0; i < 100; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(r.ntx == NET_ERR_DEST_BURST);
    CHECK(rig_stats(&r).icmp_rate_limited == 100 - NET_ERR_DEST_BURST);
    r.now += 1000;
    rig_clear(&r);
    for (int i = 0; i < 100; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(r.ntx == NET_ERR_DEST_RATE);
    r.now += 100000;            /* no saving up beyond the burst */
    rig_peer(&r, PEER, MAC_PEER);
    for (int i = 0; i < 100; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(r.ntx == NET_ERR_DEST_BURST);
    /* Echo replies have their own, larger bucket. */
    rig_clear(&r);
    for (int i = 0; i < 300; i++)
        rig_in(&r, f, echo(f, PEER, OUR));
    CHECK(r.ntx == NET_ECHO_BURST);
    r.now += 500;
    rig_clear(&r);
    for (int i = 0; i < 300; i++)
        rig_in(&r, f, echo(f, PEER, OUR));
    CHECK(r.ntx == NET_ECHO_RATE / 2);
    rig_done(&r);
}

/* Errors are never about errors, broadcasts or later fragments. */
static void test_never(void)
{
    static struct rig r;
    uint8_t f[128], m[64], u[64];
    ready(&r);
    rig_clear(&r);
    /* To a broadcast, or by link broadcast: nobody answers "port unreachable". */
    size_t n = b_frame_udp(f, PEER, IPA(10, 0, 0, 255), 4000, 9, "x", 1);
    memcpy(f, MAC_ALL, 6);
    rig_in(&r, f, n);
    n = b_frame_udp(f, PEER, 0xffffffffu, 4000, 9, "x", 1);
    rig_in(&r, f, n);
    CHECK(r.ntx == 0 && rig_stats(&r).udp_no_port == 2);
    /* A broken ICMP error, an unknown ICMP type: nothing comes back. */
    size_t ml = b_icmp(m, 3, 3, 0, "short", 5);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, ml, 1, 0));
    ml = b_icmp(m, 200, 0, 0, "short", 5);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, ml, 1, 0));
    CHECK(r.ntx == 0);
    /* Bad ICMP checksum, and an ICMP too short. */
    ml = b_icmp(m, 8, 0, 1, "data", 4);
    m[ml - 1] ^= 1;
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, ml, 1, 0));
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, 7, 1, 0));
    CHECK(r.ntx == 0 && rig_stats(&r).icmp_bad == 2);
    /* A UDP length or checksum that does not fit. */
    size_t ul = b_udp(u, PEER, OUR, 1, 9, "abc", 3);
    w16(u + 4, (unsigned)ul + 1);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, u, ul, 1, 0));
    w16(u + 4, 7);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, u, ul, 1, 0));
    CHECK(rig_stats(&r).udp_bad == 2);
    b_udp(u, PEER, OUR, 1, 9, "abc", 3);
    u[8] ^= 1;
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, u, ul, 1, 0));
    CHECK(rig_stats(&r).udp_bad_checksum == 1 && r.ntx == 0);
    b_udp(u, PEER, OUR, 1, 0, "abc", 3);            /* to port 0 */
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, u, ul, 1, 0));
    CHECK(rig_stats(&r).udp_bad == 3 && r.ntx == 0);
    /* The quote is cut so that the error stays within 576 bytes. */
    static uint8_t big[1200];
    static uint8_t fb[1600];
    b_eth(fb, MAC_OUR, MAC_PEER, 0x0800);
    size_t bl = b_udp(fb + 34, PEER, OUR, 4000, 9, big, sizeof(big));
    size_t fl = 14 + b_ip(fb + 14, PEER, OUR, 17, fb + 34, bl, 5, 0);
    rig_in(&r, fb, fl);
    CHECK(r.ntx == 1 && r.tx[0].len == 14 + 576 && !memcmp(r.tx[0].f + 42, fb + 14, 548));
    CHECK(t_cksum(r.tx[0].f + 34, 556, 0) == 0);
    rig_done(&r);
}

static void test_no_memory(void)
{
    static struct rig r;
    uint8_t f[128];
    for (int after = 0; after < 4; after++) {
        ready(&r);
        rig_clear(&r);
        struct pbuf *b = pb_alloc(net_pool(r.s), 0, 60, 0);
        unhex(H_ECHOREQ, f);
        memcpy(b->data, f, 60);
        r.e.fail_after = after;
        net_input(r.s, r.ifi, b, r.now);
        CHECK(r.ntx == (after >= 2));
        CHECK(rig_stats(&r).no_memory == (after < 2));
        r.e.fail_after = -1;
        rig_done(&r);
    }
}

int main(void)
{
    test_frames();
    test_truncations();
    test_header();
    test_options();
    test_addresses();
    test_reverse_path();
    test_down_and_bare();
    test_rate();
    test_never();
    test_no_memory();
    CHECK_DONE("test_net_ip");
}
