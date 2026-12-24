/* ARP: the frames, the cache's states and times, its bounds. Our own code. */
#include "net_test.h"

static const uint8_t ZMAC[6];

static int state(struct rig *r, uint32_t ip) { return net_arp_state(r->s, r->ifi, ip, NULL); }
static int has_mac(struct rig *r, uint32_t ip, const uint8_t *m)
{
    uint8_t got[6] = { 0 };
    return net_arp_state(r->s, r->ifi, ip, got) > NET_ARP_INCOMPLETE && !memcmp(got, m, 6);
}
static int sent(struct rig *r, int i, const uint8_t *dst, unsigned type)
{
    return i < r->ntx && !memcmp(r->tx[i].f, dst, 6) && r16(r->tx[i].f + 12) == type;
}
static struct net_sock *send_to(struct rig *r, uint32_t ip, const char *d)
{
    static struct net_sock *k;
    static struct net_stack *of;
    if (of != r->s || !d) {
        k = d ? rig_udp(r, 5000) : NULL;
        of = d ? r->s : NULL;
    }
    struct net_addr to = net_addr4(ip);
    if (d)
        CHECK(net_sock_send(r->s, k, d, strlen(d), &to, 7, r->now) == NET_OK);
    return k;
}
static void run(struct rig *r, uint64_t ms)     /* time passes, tick when asked */
{
    uint64_t end = r->now + ms;
    for (;;) {
        uint64_t next = net_tick(r->s, r->now);
        CHECK(next > r->now);
        if (next > end || next <= r->now)
            break;
        r->now = next;
    }
    r->now = end;
    net_tick(r->s, r->now);
}

static void test_frames(void)
{
    static struct rig r;
    rig_bare(&r, 1500);
    uint8_t want[64], f[64];
    /* Announcement when an address is added. */
    CHECK(net_addr_add(r.s, r.ifi, OUR, 24, r.now) == NET_OK);
    unhex("ffffffffffff02000000000108060001080006040001"
          "0200000000010a000001" "0000000000000a000001"
          "000000000000000000000000000000000000", want);
    CHECK(r.ntx == 1 && r.tx[0].len == 60 && !memcmp(r.tx[0].f, want, 60));
    rig_clear(&r);
    /* The peer asks for us; we answer it alone. */
    unhex("ffffffffffff02000000000208060001080006040001"
          "0200000000020a000002" "0000000000000a000001"
          "000000000000000000000000000000000000", f);
    rig_in(&r, f, 60);
    unhex("02000000000202000000000108060001080006040002"
          "0200000000010a000001" "0200000000020a000002"
          "000000000000000000000000000000000000", want);
    CHECK(r.ntx == 1 && r.tx[0].len == 60 && !memcmp(r.tx[0].f, want, 60));
    CHECK(state(&r, PEER) == NET_ARP_NONE);                 /* answered, not remembered */

    /* Every truncation of that frame: no answer, nothing learned. */
    for (size_t n = 0; n < 42; n++) {
        rig_done(&r);
        rig_init(&r);
        rig_in(&r, f, n);
        CHECK(r.ntx == 0 && state(&r, PEER) == NET_ARP_NONE);
    }
    rig_in(&r, f, 42);
    CHECK(r.ntx == 1);
    /* Wrong fields. */
    static const struct { int at; uint8_t v; } bad[] = {
        { 15, 2 }, { 16, 9 }, { 18, 7 }, { 19, 16 }, { 21, 3 }, { 21, 0 },
        { 22, 1 },      /* a multicast sender */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        rig_done(&r);
        rig_init(&r);
        uint8_t g[60];
        memcpy(g, f, 60);
        g[bad[i].at] = bad[i].v;
        rig_in(&r, g, 60);
        CHECK(r.ntx == 0 && state(&r, PEER) == NET_ARP_NONE && rig_stats(&r).arp_bad == 1);
    }
    rig_done(&r);
    rig_init(&r);
    uint8_t g[60];
    b_arp(g, MAC_ALL, 1, ZMAC, PEER, ZMAC, OUR);
    memcpy(g + 6, MAC_PEER, 6);         /* a zero sender address inside */
    rig_in(&r, g, 60);
    b_arp(g, MAC_ALL, 1, MAC_PEER, IPA(224, 0, 0, 5), ZMAC, OUR);
    rig_in(&r, g, 60);
    b_arp(g, MAC_ALL, 1, MAC_PEER, 0xffffffffu, ZMAC, OUR);
    rig_in(&r, g, 60);
    b_arp(g, MAC_ALL, 1, MAC_PEER, IPA(127, 0, 0, 1), ZMAC, OUR);
    rig_in(&r, g, 60);
    CHECK(r.ntx == 0 && rig_stats(&r).arp_bad == 4);
    /* A probe (sender 0.0.0.0, RFC 5227) for our address is answered, not learned. */
    rig_in(&r, g, b_arp(g, MAC_ALL, 1, MAC_PEER, 0, ZMAC, OUR));
    CHECK(r.ntx == 1 && state(&r, 0) == NET_ARP_NONE);
    rig_clear(&r);
    /* A question for somebody else: silence, nothing learned. */
    rig_in(&r, g, b_arp(g, MAC_ALL, 1, MAC_PEER, PEER, ZMAC, IPA(10, 0, 0, 9)));
    CHECK(r.ntx == 0 && state(&r, PEER) == NET_ARP_NONE);
    /* A sender outside the subnet is answered but not kept. */
    rig_in(&r, g, b_arp(g, MAC_ALL, 1, MAC_PEER, IPA(10, 9, 0, 2), ZMAC, OUR));
    CHECK(r.ntx == 1 && state(&r, IPA(10, 9, 0, 2)) == NET_ARP_NONE);
    /* Somebody else claims our address. */
    rig_in(&r, g, b_arp(g, MAC_ALL, 2, MAC_EVIL, OUR, ZMAC, OUR));
    CHECK(rig_stats(&r).arp_conflict == 1 && state(&r, OUR) == NET_ARP_NONE);
    /* Our own question, come back to us. */
    rig_clear(&r);
    rig_in(&r, g, b_arp(g, MAC_ALL, 1, MAC_OUR, IPA(10, 0, 0, 7), ZMAC, OUR));
    CHECK(r.ntx == 0 && state(&r, IPA(10, 0, 0, 7)) == NET_ARP_NONE);
    rig_done(&r);
}

static void test_resolve(void)
{
    static struct rig r;
    rig_init(&r);
    uint8_t f[60], want[60];
    send_to(&r, PEER, "one");
    unhex("ffffffffffff02000000000108060001080006040001"
          "0200000000010a000001" "0000000000000a000002"
          "000000000000000000000000000000000000", want);
    CHECK(r.ntx == 1 && !memcmp(r.tx[0].f, want, 60));
    CHECK(state(&r, PEER) == NET_ARP_INCOMPLETE);
    send_to(&r, PEER, "two");
    send_to(&r, PEER, "three");
    send_to(&r, PEER, "four");
    CHECK(r.ntx == 1);                          /* one question, three wait */
    CHECK(rig_stats(&r).arp_pend_dropped == 1);
    rig_clear(&r);
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR));
    CHECK(state(&r, PEER) == NET_ARP_REACHABLE);
    CHECK(r.ntx == 3);                          /* the newest three, in order */
    CHECK(sent(&r, 0, MAC_PEER, 0x0800) && !memcmp(r.tx[0].f + 42, "two", 3));
    CHECK(sent(&r, 2, MAC_PEER, 0x0800) && !memcmp(r.tx[2].f + 42, "four", 4));
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.arp_pending_bytes == 0 && u.arp_entries == 1);
    rig_clear(&r);

    /* Reachable: 30 s; then stale; a use sends at once and asks that host alone. */
    run(&r, NET_ARP_REACH_MS - 1);
    CHECK(state(&r, PEER) == NET_ARP_REACHABLE);
    run(&r, 1);
    CHECK(state(&r, PEER) == NET_ARP_STALE && r.ntx == 0);
    send_to(&r, PEER, "five");
    CHECK(state(&r, PEER) == NET_ARP_PROBE && r.ntx == 2);
    CHECK(sent(&r, 0, MAC_PEER, 0x0806) && r16(r.tx[0].f + 20) == 1);
    CHECK(sent(&r, 1, MAC_PEER, 0x0800));
    send_to(&r, PEER, "six");
    CHECK(r.ntx == 3);                          /* no second question */
    rig_clear(&r);
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR));
    CHECK(state(&r, PEER) == NET_ARP_REACHABLE);
    /* Unused and stale for ten minutes: gone. */
    run(&r, NET_ARP_REACH_MS + NET_ARP_STALE_MS - 1);
    CHECK(state(&r, PEER) == NET_ARP_STALE);
    run(&r, 1);
    CHECK(state(&r, PEER) == NET_ARP_NONE && r.ntx == 0);

    /* A probe that nobody answers: three, a second apart, then forgotten. */
    send_to(&r, PEER, "a");
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR));
    run(&r, NET_ARP_REACH_MS);
    rig_clear(&r);
    send_to(&r, PEER, "b");
    run(&r, 999);
    CHECK(r.ntx == 2);
    run(&r, 1);
    CHECK(r.ntx == 3 && sent(&r, 2, MAC_PEER, 0x0806));
    run(&r, 1000);
    CHECK(r.ntx == 4 && state(&r, PEER) == NET_ARP_PROBE);
    run(&r, 1000);
    CHECK(r.ntx == 4 && state(&r, PEER) == NET_ARP_NONE);
    rig_done(&r);
}

/* The age is looked at on use, too: no tick is needed for that. */
static void test_lazy(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    r.now += NET_ARP_REACH_MS;
    send_to(&r, PEER, "late");
    CHECK(state(&r, PEER) == NET_ARP_PROBE && r.ntx == 2);
    rig_done(&r);
}

static void test_fail(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_sock *k = send_to(&r, PEER, "lost");
    uint64_t t0 = r.now;
    run(&r, 2999);
    CHECK(r.ntx == 3 && state(&r, PEER) == NET_ARP_INCOMPLETE);
    for (int i = 0; i < 3; i++)
        CHECK(sent(&r, i, MAC_ALL, 0x0806));
    struct net_sock_err e;
    CHECK(net_sock_error(r.s, k, &e) == 0);
    run(&r, 1);
    CHECK(r.now == t0 + 3000 && state(&r, PEER) == NET_ARP_NONE && r.ntx == 3);
    CHECK(net_sock_error(r.s, k, &e) == 1 && e.err == NET_EHOSTUNREACH && e.dst.u.v4 == PEER && e.port == 7);
    CHECK(e.icmp_type == 0);
    CHECK(net_sock_error(r.s, k, &e) == 0);
    CHECK(rig_stats(&r).arp_failed == 1);
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.arp_pending_bytes == 0);
    CHECK(net_tick(r.s, r.now) == NET_NEVER);
    rig_done(&r);
}

static void test_overwrite(void)
{
    static struct rig r;
    rig_init(&r);
    uint8_t f[60];
    rig_peer(&r, PEER, MAC_PEER);
    /* Gratuitous, unsolicited reply, and a question for us from another MAC:
     * the entry stays, and everybody is asked once. */
    rig_in(&r, f, b_arp(f, MAC_ALL, 1, MAC_EVIL, PEER, ZMAC, PEER));
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_EVIL, PEER, MAC_OUR, OUR));
    rig_in(&r, f, b_arp(f, MAC_ALL, 1, MAC_EVIL, PEER, ZMAC, OUR));
    CHECK(has_mac(&r, PEER, MAC_PEER) && state(&r, PEER) == NET_ARP_REACHABLE);
    CHECK(rig_stats(&r).arp_protected == 3);
    CHECK(r.ntx == 3 && sent(&r, 0, MAC_PEER, 0x0806) && sent(&r, 1, MAC_ALL, 0x0806));  /* and our reply */
    run(&r, 1000 * NET_ARP_TRIES);
    CHECK(has_mac(&r, PEER, MAC_EVIL));                     /* the old address never spoke, the new one did */
    rig_clear(&r);
    send_to(&r, PEER, "q");
    CHECK(r.ntx == 1 && sent(&r, 0, MAC_EVIL, 0x0800));
    /* Gratuitous ARP alone never makes an entry. */
    rig_in(&r, f, b_arp(f, MAC_ALL, 1, MAC_EVIL, IPA(10, 0, 0, 3), ZMAC, IPA(10, 0, 0, 3)));
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_EVIL, IPA(10, 0, 0, 4), MAC_OUR, OUR));
    CHECK(state(&r, IPA(10, 0, 0, 3)) == NET_ARP_NONE && state(&r, IPA(10, 0, 0, 4)) == NET_ARP_NONE);
    /* A reply that is not for us does not resolve what we wait for. */
    send_to(&r, IPA(10, 0, 0, 5), "t");
    rig_in(&r, f, b_arp(f, MAC_OUR, 2, MAC_EVIL, IPA(10, 0, 0, 5), MAC_OUR, IPA(10, 0, 0, 77)));
    CHECK(state(&r, IPA(10, 0, 0, 5)) == NET_ARP_INCOMPLETE);
    rig_done(&r);
}

static void test_flood(void)
{
    static struct rig r;
    rig_bare(&r, 1500);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 16, r.now) == NET_OK);
    uint8_t f[60];
    rig_peer(&r, PEER, MAC_PEER);
    uint32_t mine = IPA(10, 0, 0, 3);
    send_to(&r, mine, "waiting");
    /* 5000 strangers ask for us: each is answered, none is remembered. */
    for (unsigned i = 0; i < 5000; i++) {
        uint8_t m[6] = { 2, 1, 0, 0, (uint8_t)(i >> 8), (uint8_t)i };
        rig_in(&r, f, b_arp(f, MAC_ALL, 1, m, IPA(10, 0, 1, 0) + i, ZMAC, OUR));
        r.now++;
    }
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.arp_entries == 2);
    CHECK(has_mac(&r, PEER, MAC_PEER));         /* what we resolved stays */
    CHECK(state(&r, mine) == NET_ARP_INCOMPLETE);
    CHECK(state(&r, IPA(10, 0, 1, 0) + 4999) == NET_ARP_NONE);
    CHECK(state(&r, IPA(10, 0, 1, 0)) == NET_ARP_NONE);
    /* Our own sending to 1000 silent hosts stays within the bounds too. */
    for (unsigned i = 0; i < 1000; i++) {
        static char big[1400];
        memset(big, 'x', sizeof(big) - 1);
        for (int k = 0; k < NET_ARP_PEND; k++)
            send_to(&r, IPA(10, 0, 8, 0) + i, big);
    }
    net_usage_get(r.s, &u);
    CHECK(u.arp_entries == NET_ARP_ENTRIES);
    CHECK(u.arp_pending_bytes <= NET_ARP_PEND_ALL);
    CHECK(u.pool_used <= NET_ARP_PEND_ALL + 4096);
    CHECK(rig_stats(&r).arp_pend_dropped > 0);
    run(&r, 10000);
    net_usage_get(r.s, &u);
    CHECK(u.arp_pending_bytes == 0 && u.pool_used == 0);
    rig_done(&r);
}

static void test_down(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, PEER, MAC_PEER);
    send_to(&r, IPA(10, 0, 0, 3), "w");
    CHECK(net_if_set_up(r.s, r.ifi, 0, r.now) == NET_OK);
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.arp_entries == 0 && u.pool_used == 0);
    rig_clear(&r);
    CHECK(net_if_set_up(r.s, r.ifi, 1, r.now) == NET_OK);
    CHECK(r.ntx == 1 && sent(&r, 0, MAC_ALL, 0x0806));       /* announced again */
    rig_done(&r);
}

int main(void)
{
    test_frames();
    test_resolve();
    test_lazy();
    test_fail();
    test_overwrite();
    test_flood();
    test_down();
    CHECK_DONE("test_net_arp");
}
