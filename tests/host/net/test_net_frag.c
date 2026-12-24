/* Fragmentation and reassembly: bounds, overlaps, timeouts, and a model
 * that says for random fragment streams what must come out. Our own code. */
#include "net_test.h"

static uint8_t whole[66000];        /* the UDP message under test */

/* Fragment [off, off+len) of msg as a frame from src. */
static size_t frag_from(uint8_t *f, uint32_t src, unsigned id, const uint8_t *msg, size_t off, size_t len, int more)
{
    static uint8_t p[1600];
    memcpy(p, msg + off, len);
    return b_frame_ip(f, src, OUR, 17, p, len, id, (unsigned)(off / 8) | (more ? 0x2000 : 0));
}
static size_t make_msg(uint8_t *out, uint32_t src, size_t data, uint8_t seed)
{
    static uint8_t d[66000];
    for (size_t i = 0; i < data; i++)
        d[i] = (uint8_t)(i * 7 + seed + i / 251);
    return b_udp(out, src, OUR, 4000, 7, d, data);
}
static void ready(struct rig *r, struct net_sock **k)
{
    rig_init(r);
    rig_peer(r, PEER, MAC_PEER);
    *k = rig_udp(r, 7);
    rig_clear(r);
}
static long take(struct rig *r, struct net_sock *k, uint8_t *buf)
{
    struct net_msg m;
    return net_sock_recv(r->s, k, buf, 66000, &m);
}
static struct net_usage use(struct rig *r)
{
    struct net_usage u;
    net_usage_get(r->s, &u);
    return u;
}

static void test_send(void)
{
    static struct rig r;
    static uint8_t data[NET_UDP_MAX + 1], back[66000];
    struct net_sock *k;
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)(i ^ i >> 9);
    ready(&r, &k);
    struct net_addr to = net_addr4(PEER);
    CHECK(net_sock_send(r.s, k, data, NET_UDP_MAX + 1, &to, 9, r.now) == NET_EMSGSIZE);
    static const size_t sizes[] = { 1472, 1473, 2952, 2953, 8000, 65507 };
    static const int frames[] = { 1, 2, 2, 3, 6, 45 };
    unsigned lastid = 0xffffffff;
    for (int t = 0; t < 6; t++) {
        rig_clear(&r);
        CHECK(net_sock_send(r.s, k, data, sizes[t], &to, 9, r.now) == NET_OK);
        CHECK(r.ntx == frames[t]);
        size_t got = 0;
        unsigned id = r16(r.tx[0].f + 18);
        CHECK(id != lastid);
        lastid = id;
        for (int i = 0; i < r.ntx; i++) {
            const uint8_t *ip = r.tx[i].f + 14;
            unsigned fo = r16(ip + 6), total = r16(ip + 2);
            CHECK(t_cksum(ip, 20, 0) == 0 && r16(ip + 4) == id && total <= 1500);
            CHECK((fo & 0x1fff) * 8u == got);
            CHECK(!!(fo & 0x2000) == (i + 1 < r.ntx) && !(fo & 0x4000));
            if (i + 1 < r.ntx)
                CHECK((total - 20) % 8 == 0 && total - 20 == 1480);
            memcpy(whole + got, ip + 20, total - 20);
            got += total - 20;
        }
        CHECK(got == sizes[t] + 8 && !memcmp(whole + 8, data, sizes[t]));
        CHECK(t_cksum(whole, got, (OUR >> 16) + (OUR & 0xffff) + (PEER >> 16) + (PEER & 0xffff) + 17
                      + (uint32_t)got) == 0);
    }
    /* A smaller MTU. */
    CHECK(net_if_set_mtu(r.s, r.ifi, 68) == NET_OK);
    rig_clear(&r);
    CHECK(net_sock_send(r.s, k, data, 100, &to, 9, r.now) == NET_OK);
    CHECK(r.ntx == 3 && r.tx[0].len == 14 + 68 && r16(r.tx[1].f + 20) == (0x2000 | 6));
    CHECK(net_if_set_mtu(r.s, r.ifi, 67) == NET_EINVAL);
    /* No memory half-way: nothing at all goes out. */
    CHECK(net_if_set_mtu(r.s, r.ifi, 576) == NET_OK);
    for (int after = 0; after < 12; after += 2) {
        rig_clear(&r);
        r.e.fail_after = after;
        CHECK(net_sock_send(r.s, k, data, 4000, &to, 9, r.now) == NET_ENOMEM);
        CHECK(r.ntx == 0);
        r.e.fail_after = -1;
    }
    CHECK(net_sock_recv(r.s, k, back, sizeof(back), NULL) == NET_EAGAIN);
    rig_done(&r);
}

/* What waits for an address waits whole and is cut when the address is known,
 * for the MTU of that moment. */
static void test_wait(void)
{
    static struct rig r;
    static uint8_t data[4000];
    uint8_t f[60];
    struct net_usage u;
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)(i * 3 + i / 256);
    static const struct { unsigned then, now; size_t len; int frames; } t[] = {
        { 1500, 1500, 4000, 3 }, { 1500, 576, 4000, 8 }, { 576, 1500, 4000, 3 }, { 1500, 576, 1000, 2 },
        { 576, 1500, 1000, 1 }, { 1500, 1500, 1472, 1 }, { 1500, 1500, 1473, 2 },
    };
    for (size_t c = 0; c < sizeof(t) / sizeof(t[0]); c++) {
        rig_init(&r);
        struct net_sock *k = rig_udp(&r, 7);
        struct net_addr to = net_addr4(PEER);
        CHECK(net_sock_set(r.s, k, NET_OPT_TTL, 9) == NET_OK);
        CHECK(net_if_set_mtu(r.s, r.ifi, t[c].then) == NET_OK);
        CHECK(net_sock_send(r.s, k, data, t[c].len, &to, 9, r.now) == NET_OK);
        CHECK(net_sock_send(r.s, k, "after", 5, &to, 9, r.now) == NET_OK);
        CHECK(r.ntx == 1 && r16(r.tx[0].f + 12) == 0x0806);     /* only the question */
        CHECK(net_if_set_mtu(r.s, r.ifi, t[c].now) == NET_OK);
        rig_clear(&r);
        rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR));
        CHECK(r.ntx == t[c].frames + 1);
        size_t got = 0;
        for (int i = 0; i < t[c].frames; i++) {
            const uint8_t *ip = r.tx[i].f + 14;
            unsigned fo = r16(ip + 6), n = r16(ip + 2) - 20;
            CHECK(!memcmp(r.tx[i].f, MAC_PEER, 6) && t_cksum(ip, 20, 0) == 0 && n + 20 <= t[c].now);
            CHECK(ip[8] == 9 && ip[9] == 17 && r32(ip + 12) == OUR && r32(ip + 16) == PEER);
            CHECK(r16(ip + 4) == r16(r.tx[0].f + 18) && (fo & 0x1fff) * 8u == got && !(fo & 0x4000));
            CHECK(!!(fo & 0x2000) == (i + 1 < t[c].frames));
            memcpy(whole + got, ip + 20, n);
            got += n;
        }
        CHECK(got == t[c].len + 8 && !memcmp(whole + 8, data, t[c].len));
        CHECK(!memcmp(r.tx[t[c].frames].f + 42, "after", 5));   /* and in the order they were sent */
        net_usage_get(r.s, &u);
        CHECK(!u.arp_pending_bytes && !u.pool_used);
        net_sock_close(r.s, k);
        rig_done(&r);
    }
    /* A broadcast waits for nobody and is cut at once. */
    rig_init(&r);
    struct net_sock *k = rig_udp(&r, 7);
    struct net_addr all = net_addr4(IPA(10, 0, 0, 255)), to = net_addr4(PEER);
    CHECK(net_sock_send(r.s, k, data, 4000, &all, 9, r.now) == NET_EACCES);
    CHECK(net_sock_set(r.s, k, NET_OPT_BROADCAST, 1) == NET_OK);
    CHECK(net_sock_send(r.s, k, data, 4000, &all, 9, r.now) == NET_OK && r.ntx == 3);
    for (int i = 0; i < 3; i++)
        CHECK(!memcmp(r.tx[i].f, MAC_ALL, 6) && r32(r.tx[i].f + 30) == all.u.v4);
    rig_clear(&r);
    r.e.fail_after = 4;
    CHECK(net_sock_send(r.s, k, data, 4000, &all, 9, r.now) == NET_ENOMEM && !r.ntx);
    r.e.fail_after = 2;         /* one that just fits needs no other buffer */
    CHECK(net_sock_send(r.s, k, data, 1472, &all, 9, r.now) == NET_OK && r.ntx == 1);
    r.e.fail_after = -1;
    /* No memory for the pieces when the address comes: nothing goes, not even
     * a part, and the sender is told. What waited behind it still goes. */
    for (int after = 0; after < 6; after++) {
        struct net_sock_err e;
        struct net_sock *c = rig_udp(&r, 8);
        net_if_renew(r.s, r.ifi, r.now);
        CHECK(net_sock_send(r.s, c, data, 4000, &to, 9, r.now) == NET_OK);
        CHECK(net_sock_send(r.s, c, "small", 5, &to, 9, r.now) == NET_OK);
        struct pbuf *b = pb_alloc(net_pool(r.s), 0, 60, 0);
        b_arp(b->data, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR);
        rig_clear(&r);
        r.e.fail_after = after;
        net_input(r.s, r.ifi, b, r.now);
        r.e.fail_after = -1;
        CHECK(r.ntx == 1 && !memcmp(r.tx[0].f + 42, "small", 5));
        CHECK(net_sock_error(r.s, c, &e) == 1 && e.err == NET_ENOMEM && e.dst.u.v4 == PEER && e.port == 9);
        net_usage_get(r.s, &u);
        CHECK(!u.arp_pending_bytes && !u.pool_used);
        net_sock_close(r.s, c);
    }
    rig_done(&r);
}

static void test_receive(void)
{
    static struct rig r;
    static uint8_t msg[66000], got[66000];
    uint8_t f[1600];
    struct net_sock *k;
    ready(&r, &k);
    size_t n = make_msg(msg, PEER, 3000, 1);
    /* In order, backwards, the middle last. */
    static const int order[3][3] = { { 0, 1, 2 }, { 2, 1, 0 }, { 2, 0, 1 } };
    for (int o = 0; o < 3; o++) {
        for (int i = 0; i < 3; i++) {
            int j = order[o][i];
            CHECK(take(&r, k, got) == NET_EAGAIN);
            rig_in(&r, f, frag_from(f, PEER, 10 + o, msg, j * 1000, j == 2 ? n - 2000 : 1000, j != 2));
        }
        CHECK(take(&r, k, got) == 3000 && !memcmp(got, msg + 8, 3000));
        CHECK(use(&r).reass_contexts == 0 && use(&r).reass_bytes == 0);
    }
    CHECK(rig_stats(&r).reass_done == 3 && rig_stats(&r).frag_rx == 9);
    /* An exact copy of a fragment is passed over (RFC 8200 4.5 allows it). */
    rig_in(&r, f, frag_from(f, PEER, 20, msg, 0, 1000, 1));
    rig_in(&r, f, frag_from(f, PEER, 20, msg, 0, 1000, 1));
    rig_in(&r, f, frag_from(f, PEER, 20, msg, 2000, n - 2000, 0));
    rig_in(&r, f, frag_from(f, PEER, 20, msg, 2000, n - 2000, 0));
    rig_in(&r, f, frag_from(f, PEER, 20, msg, 1000, 1000, 1));
    CHECK(take(&r, k, got) == 3000 && rig_stats(&r).reass_overlap == 0);
    /* Late copies of fragments of datagrams already done do not shut the source out. */
    for (unsigned id = 60; id < 80; id++) {
        rig_in(&r, f, frag_from(f, PEER, id, msg, 0, 1000, 1));
        rig_in(&r, f, frag_from(f, PEER, id, msg, 1000, 1000, 1));
        rig_in(&r, f, frag_from(f, PEER, id, msg, 2000, n - 2000, 0));
        CHECK(take(&r, k, got) == 3000);
        rig_in(&r, f, frag_from(f, PEER, id, msg, 0, 1000, 1));
        r.now++;
    }
    CHECK(use(&r).reass_contexts == NET_REASS_PER_SRC);
    r.now += NET_REASS_MS;
    net_tick(r.s, r.now);
    /* Any other overlap ends the datagram, also what comes after. */
    struct { size_t off, len; int more, change; } ov[] = {
        { 0, 1000, 1, 1 },          /* same place, other bytes */
        { 0, 1008, 1, 0 },          /* longer */
        { 8, 992, 1, 0 },           /* inside */
        { 992, 16, 1, 0 },          /* over the end */
        { 1992, 16, 1, 0 },         /* over the start of a later one */
        { 2000, 1008, 1, 0 },       /* the last one, now claiming not to be */
    };
    for (size_t i = 0; i < sizeof(ov) / sizeof(ov[0]); i++) {
        unsigned id = 30 + (unsigned)i;
        uint64_t was = rig_stats(&r).reass_overlap;
        rig_in(&r, f, frag_from(f, PEER, id, msg, 0, 1000, 1));
        rig_in(&r, f, frag_from(f, PEER, id, msg, 2000, n - 2000, 0));
        if (ov[i].change)
            msg[100] ^= 1;
        rig_in(&r, f, frag_from(f, PEER, id, msg, ov[i].off, ov[i].len, ov[i].more));
        if (ov[i].change)
            msg[100] ^= 1;
        rig_in(&r, f, frag_from(f, PEER, id, msg, 1000, 1000, 1));
        rig_in(&r, f, frag_from(f, PEER, id, msg, 0, 1000, 1));
        CHECK(take(&r, k, got) == NET_EAGAIN);
        CHECK(rig_stats(&r).reass_overlap + rig_stats(&r).reass_bad > was);
        CHECK(use(&r).reass_bytes == 0);
        r.now += NET_REASS_MS;
        net_tick(r.s, r.now);
        CHECK(use(&r).reass_contexts == 0);
    }
    /* Nonsense: a middle fragment not in eights, empty, past 65535, two ends,
     * data past the end. */
    rig_clear(&r);
    uint64_t bad = rig_stats(&r).reass_bad;
    rig_in(&r, f, frag_from(f, PEER, 50, msg, 0, 1001, 1));
    rig_in(&r, f, frag_from(f, PEER, 51, msg, 8, 0, 1));
    memset(got, 0, 2000);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, got, 100, 52, 8189 | 0x2000));
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 17, got, 4, 53, 8189));
    CHECK(rig_stats(&r).reass_bad == bad + 4 && use(&r).reass_contexts == 0);
    rig_in(&r, f, frag_from(f, PEER, 54, msg, 2000, 100, 0));
    rig_in(&r, f, frag_from(f, PEER, 54, msg, 2104, 100, 0));
    rig_in(&r, f, frag_from(f, PEER, 55, msg, 2000, 100, 0));
    rig_in(&r, f, frag_from(f, PEER, 55, msg, 2104, 96, 1));
    rig_in(&r, f, frag_from(f, PEER, 56, msg, 2000, 96, 1));
    rig_in(&r, f, frag_from(f, PEER, 56, msg, 1000, 96, 0));
    CHECK(rig_stats(&r).reass_bad == bad + 7 && use(&r).reass_bytes == 0);
    CHECK(r.ntx == 0);
    rig_done(&r);
}

static void test_timeout(void)
{
    static struct rig r;
    static uint8_t msg[66000], got[66000];
    uint8_t f[1600];
    struct net_sock *k;
    ready(&r, &k);
    size_t n = make_msg(msg, PEER, 3000, 2);
    uint64_t t0 = r.now;
    rig_in(&r, f, frag_from(f, PEER, 1, msg, 0, 1000, 1));
    rig_in(&r, f, frag_from(f, PEER, 2, msg, 1000, 1000, 1));
    uint64_t next = net_tick(r.s, r.now);
    CHECK(next == t0 + NET_REASS_MS);
    r.now = t0 + NET_REASS_MS - 1;
    rig_in(&r, f, frag_from(f, PEER, 1, msg, 1000, 1000, 1));       /* does not push the time out */
    net_tick(r.s, r.now);
    CHECK(use(&r).reass_contexts == 2);
    rig_clear(&r);
    r.now = t0 + NET_REASS_MS;
    net_tick(r.s, r.now);
    CHECK(use(&r).reass_contexts == 0 && use(&r).reass_bytes == 0);
    CHECK(rig_stats(&r).reass_timeout == 2);
    /* "Time exceeded" only for the one whose first fragment we have
     * (the peer's entry went stale meanwhile: its probe is the other frame). */
    int errs = 0;
    for (int i = 0; i < r.ntx; i++)
        if (r16(r.tx[i].f + 12) == 0x0800) {
            errs++;
            CHECK(r.tx[i].f[34] == 11 && r.tx[i].f[35] == 1 && r16(r.tx[i].f + 46) == 1);
        }
    CHECK(errs == 1);
    rig_in(&r, f, frag_from(f, PEER, 1, msg, 2000, n - 2000, 0));
    CHECK(take(&r, k, got) == NET_EAGAIN);
    rig_done(&r);
}

/* About ICMP, "time exceeded" is said for an echo but not for an error. */
static void test_timeout_icmp(void)
{
    static struct rig r;
    uint8_t f[1600], m[128];
    struct net_sock *k;
    ready(&r, &k);
    static const struct { unsigned type; int answers; } t[] = { { 8, 1 }, { 0, 1 }, { 3, 0 }, { 11, 0 } };
    for (unsigned i = 0; i < 4; i++) {
        b_icmp(m, t[i].type, 0, 0, "0123456789abcdef", 16);
        rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, 24, 100 + i, 0x2000));
        uint64_t was = rig_stats(&r).icmp_errors_sent;
        r.now += NET_REASS_MS;
        net_tick(r.s, r.now);
        CHECK(rig_stats(&r).icmp_errors_sent == was + (unsigned)t[i].answers);
    }
    rig_done(&r);
}

static void test_bounds(void)
{
    static struct rig r;
    static uint8_t msg[66000], got[66000];
    uint8_t f[1600];
    struct net_sock *k;
    ready(&r, &k);
    make_msg(msg, PEER, 3000, 3);
    /* One source: four datagrams at once; a fifth takes its oldest's place. */
    for (unsigned id = 0; id < 20; id++)
        rig_in(&r, f, frag_from(f, PEER, id, msg, 0, 1000, 1));
    CHECK(use(&r).reass_contexts == NET_REASS_PER_SRC);
    CHECK(rig_stats(&r).reass_limit == 16);
    /* The newest four live: datagram 19 can be finished, datagram 0 is gone. */
    size_t len = make_msg(msg, PEER, 3000, 3);
    r.now++;
    rig_in(&r, f, frag_from(f, PEER, 19, msg, 1000, len - 1000 > 1400 ? 1400 : len - 1000, len - 1000 > 1400));
    rig_in(&r, f, frag_from(f, PEER, 19, msg, 2400, len - 2400, 0));
    CHECK(take(&r, k, got) == 3000);
    rig_in(&r, f, frag_from(f, PEER, 0, msg, 1000, 1400, 1));
    rig_in(&r, f, frag_from(f, PEER, 0, msg, 2400, len - 2400, 0));
    CHECK(take(&r, k, got) == NET_EAGAIN);
    /* Many sources: the oldest makes room, the bytes stay bounded. */
    for (unsigned i = 0; i < 2000; i++) {
        rig_in(&r, f, frag_from(f, IPA(10, 0, 0, 10) + i % 200, i, msg, 0, 1480, 1));
        r.now++;
        CHECK(use(&r).reass_contexts <= NET_REASS_MAX);
        CHECK(use(&r).reass_bytes <= NET_REASS_BYTES);
        CHECK(use(&r).pool_used <= NET_REASS_BYTES);
    }
    /* A new datagram still gets through the flood. */
    size_t n = make_msg(msg, IPA(10, 0, 0, 3), 3000, 4);
    rig_in(&r, f, frag_from(f, IPA(10, 0, 0, 3), 7, msg, 0, 1000, 1));
    rig_in(&r, f, frag_from(f, IPA(10, 0, 0, 3), 7, msg, 1000, 1000, 1));
    rig_in(&r, f, frag_from(f, IPA(10, 0, 0, 3), 7, msg, 2000, n - 2000, 0));
    CHECK(take(&r, k, got) == 3000 && !memcmp(got, msg + 8, 3000));
    r.now += NET_REASS_MS;
    net_tick(r.s, r.now);
    CHECK(use(&r).reass_contexts == 0 && use(&r).pool_used == use(&r).arp_pending_bytes);
    /* The byte budget: full-size datagrams, each nearly complete. */
    make_msg(msg, PEER, 65507, 5);
    for (unsigned s = 0; s < 8; s++)
        for (size_t off = 0; off < 63 * 1024; off += 1024) {
            rig_in(&r, f, frag_from(f, IPA(10, 0, 0, 20) + s, 1, msg, off, 1024, 1));
            CHECK(use(&r).reass_bytes <= NET_REASS_BYTES);
        }
    CHECK(rig_stats(&r).reass_limit > 16);
    CHECK(use(&r).reass_contexts >= 1);
    r.now += NET_REASS_MS;
    net_tick(r.s, r.now);
    /* Too many fragments for one datagram. What they cost is counted, all of
     * it: only our "time exceeded" waiting for addresses holds buffers too. */
    uint64_t lim = rig_stats(&r).reass_limit;
    for (unsigned i = 0; i <= NET_REASS_FRAGS; i++) {
        CHECK(use(&r).reass_bytes + use(&r).arp_pending_bytes == use(&r).pool_used && (!i || use(&r).reass_bytes));
        rig_in(&r, f, frag_from(f, PEER, 9, msg, i * 8, 8, 1));
    }
    CHECK(rig_stats(&r).reass_limit == lim + 1 && use(&r).reass_bytes == 0);
    r.now += NET_REASS_MS;
    net_tick(r.s, r.now);
    /* No memory for one of them, for the store or for the view: the datagram
     * is over, and what it held is free at once. */
    for (int after = 2; after < 4; after++) {
        uint64_t no = rig_stats(&r).no_memory;
        rig_in(&r, f, frag_from(f, PEER, 30 + (unsigned)after, msg, 0, 1480, 1));
        rig_in(&r, f, frag_from(f, PEER, 30 + (unsigned)after, msg, 1480, 1480, 1));
        CHECK(use(&r).reass_bytes > 2960);
        r.e.fail_after = after;         /* the frame's own buffer takes two */
        rig_in(&r, f, frag_from(f, PEER, 30 + (unsigned)after, msg, 2960, 1480, 1));
        r.e.fail_after = -1;
        CHECK(rig_stats(&r).no_memory == no + 1 && !use(&r).reass_bytes
              && use(&r).pool_used == use(&r).arp_pending_bytes);
    }
    r.now += NET_REASS_MS;
    net_tick(r.s, r.now);
    /* Exactly the most fragments is fine; the largest datagram too. */
    n = make_msg(msg, PEER, NET_REASS_FRAGS * 8 - 8, 6);
    for (unsigned i = 0; i < NET_REASS_FRAGS; i++)
        rig_in(&r, f, frag_from(f, PEER, 11, msg, i * 8, 8, i + 1 < NET_REASS_FRAGS));
    CHECK(take(&r, k, got) == (long)n - 8 && !memcmp(got, msg + 8, n - 8));
    n = make_msg(msg, PEER, NET_UDP_MAX, 7);
    for (size_t off = 0; off < n; off += 1480)
        rig_in(&r, f, frag_from(f, PEER, 12, msg, off, n - off < 1480 ? n - off : 1480, n - off > 1480));
    CHECK(take(&r, k, got) == NET_UDP_MAX && !memcmp(got, msg + 8, NET_UDP_MAX));
    /* Going down forgets what was half done. */
    rig_in(&r, f, frag_from(f, PEER, 13, msg, 0, 1000, 1));
    CHECK(use(&r).reass_contexts == 1);
    net_if_set_up(r.s, r.ifi, 0, r.now);
    CHECK(use(&r).reass_contexts == 0 && use(&r).pool_used == 0);
    rig_done(&r);
}

/* Random datagrams in random pieces, shuffled, repeated, sometimes with a
 * piece that overlaps. The model: it comes out, once and unchanged, exactly
 * when every byte was covered and no overlap arrived before that. */
static void test_model(void)
{
    static struct rig r;
    static uint8_t msg[4][9000], got[66000];
    uint8_t f[1600];
    struct net_sock *k;
    ready(&r, &k);
    uint64_t seed = 99;
    unsigned nid = 100;
    int delivered = 0, spoiled_total = 0;
    for (int round = 0; round < 1500; round++) {
        struct piece { size_t off, len; int more, d, bad; } p[200];
        int np = 0, nd = 1 + (int)(t_next(&seed) % 3);
        size_t len[4];
        for (int d = 0; d < nd; d++) {
            len[d] = make_msg(msg[d], PEER, 1 + t_next(&seed) % 6000, (uint8_t)t_next(&seed));
            size_t off = 0;
            int first = np;
            while (off < len[d]) {
                size_t l = (1 + t_next(&seed) % 180) * 8;
                if (l > len[d] - off)
                    l = len[d] - off;
                p[np].off = off;
                p[np].len = l;
                p[np].more = off + l < len[d];
                p[np].d = d;
                p[np++].bad = 0;
                off += l;
            }
            if (np - first < 2) {       /* one piece is not a fragment: cut it */
                if (len[d] <= 8) {
                    np = first;
                    len[d] = 0;
                    continue;
                }
                p[first].len = 8;
                p[first].more = 1;
                p[np].off = 8;
                p[np].len = len[d] - 8;
                p[np].more = 0;
                p[np].d = d;
                p[np++].bad = 0;
            }
            if (t_next(&seed) % 3 == 0) {       /* an overlap */
                size_t o = (t_next(&seed) % (len[d] / 8)) * 8;
                size_t l = 8 * (1 + t_next(&seed) % 20);
                if (o + l < len[d]) {
                    p[np].off = o;
                    p[np].len = l;
                    p[np].more = 1;
                    p[np].d = d;
                    p[np].bad = 1;
                    for (int i = first; i < np; i++)    /* an exact copy of a piece is no overlap */
                        if (p[i].off == o && p[i].len == l && p[i].more)
                            p[np].bad = 0;
                    np++;
                }
            }
            for (int i = first; i < np && t_next(&seed) % 2; i++)
                if (t_next(&seed) % 4 == 0)
                    p[np++] = p[i];     /* sent twice */
        }
        for (int i = np - 1; i > 0; i--) {
            int j = (int)(t_next(&seed) % (uint64_t)(i + 1));
            struct piece t = p[i];
            p[i] = p[j];
            p[j] = t;
        }
        static uint8_t covered[4][1200];
        int dead[4] = { 0 }, since[4] = { 0 };
        size_t have[4] = { 0 };
        memset(covered, 0, sizeof(covered));
        for (int i = 0; i < np; i++) {
            int d = p[i].d;
            rig_in(&r, f, frag_from(f, PEER, nid + d, msg[d], p[i].off, p[i].len, p[i].more));
            /* The model. */
            int expect = 0;
            if (!dead[d]) {
                size_t a = p[i].off / 8, b = (p[i].off + p[i].len + 7) / 8, set = 0;
                for (size_t x = a; x < b; x++)
                    set += covered[d][x];
                int exact = 0;
                for (int j = since[d]; j < i; j++)
                    if (p[j].d == d && p[j].off == p[i].off && p[j].len == p[i].len && p[j].more == p[i].more)
                        exact = 1;
                if (set && !exact) {
                    dead[d] = 1;
                    spoiled_total++;
                } else if (!set) {
                    for (size_t x = a; x < b; x++)
                        covered[d][x] = 1;
                    have[d] += p[i].len;
                    if (have[d] == len[d]) {     /* copies from here on start anew */
                        expect = 1;
                        have[d] = 0;
                        since[d] = i + 1;
                        memset(covered[d], 0, sizeof(covered[d]));
                    }
                }
            }
            long n = take(&r, k, got);
            if (expect) {
                delivered++;
                CHECK(n == (long)len[d] - 8 && !memcmp(got, msg[d] + 8, len[d] - 8));
            } else {
                CHECK(n == NET_EAGAIN);
            }
        }
        nid += 4;
        r.now += NET_REASS_MS;          /* forget copies that started something new */
        net_tick(r.s, r.now);
        CHECK(use(&r).reass_contexts == 0 && use(&r).pool_used == use(&r).arp_pending_bytes);
        if (round % 100 == 0)
            rig_clear(&r);
        if (check_failures)
            break;
    }
    CHECK(delivered > 1000 && spoiled_total > 300);
    rig_done(&r);
}

/* RFC 3168 5.3: a mark (CE, 3) on any fragment is one on the whole, unless
 * another says that it can't be marked (0): then there is no whole. The
 * header still lies in front of what a socket gets. */
static void test_marks(void)
{
    static const struct { uint8_t e[3]; int want; } v[] = {     /* want: -1 dropped */
        { { 0, 0, 0 }, 0 }, { { 1, 1, 1 }, 1 }, { { 2, 2, 2 }, 2 }, { { 3, 3, 3 }, 3 }, { { 2, 2, 3 }, 3 },
        { { 2, 3, 2 }, 3 }, { { 3, 1, 2 }, 3 }, { { 0, 0, 3 }, -1 }, { { 3, 0, 2 }, -1 }, { { 2, 3, 0 }, -1 },
    };
    static const uint8_t order[][3] = { { 0, 1, 2 }, { 2, 1, 0 }, { 1, 2, 0 } };
    size_t n = make_msg(whole, PEER, 3000, 1);
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++)
        for (int o = 0; o < 3; o++) {
            struct rig r;
            struct net_sock *k;
            ready(&r, &k);
            for (int j = 0; j < 3; j++) {
                uint8_t f[1600], x = order[o][j];
                size_t off = x * 1480u, len = x == 2 ? n - off : 1480;
                size_t fl = frag_from(f, PEER, 9, whole, off, len, x != 2);
                f[15] = (uint8_t)(0xb8 | v[i].e[x]);            /* the service class stays as it is */
                b_ip_fix(f + 14);
                rig_in(&r, f, fl);
            }
            struct pbuf *b;
            struct net_msg m;
            int e = net_sock_take(r.s, k, &b, &m, 0);
            CHECK(e == (v[i].want < 0 ? NET_EAGAIN : NET_OK));
            if (!e) {
                const uint8_t *ip = b->data - 28;
                CHECK(pb_headroom(b) >= 28 && ip[0] == 0x45 && ip[1] == (0xb8 | v[i].want) && t_cksum(ip, 20, 0) == 0);
                CHECK(b->len == 3000 && !memcmp(b->data, whole + 8, 3000));
                pb_free(b);
            } else {
                CHECK(rig_stats(&r).reass_bad == 1);
            }
            net_sock_close(r.s, k);
            rig_done(&r);
        }
}

int main(void)
{
    test_send();
    test_wait();
    test_receive();
    test_timeout();
    test_timeout_icmp();
    test_bounds();
    test_model();
    test_marks();
    CHECK_DONE("test_net_frag");
}
