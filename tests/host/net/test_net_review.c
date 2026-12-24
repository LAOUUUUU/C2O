/* The promises an independent review found broken: a hostile neighbour or a
 * stranger must not take our neighbours, our waiting room, our errors or our
 * sockets, nor learn what we will say next. Our own code. */
#include "net_test.h"

uint64_t net_siphash(const uint8_t key[16], const void *p, size_t n);

#define GW IPA(10, 0, 0, 254)
#define FAR IPA(203, 0, 113, 9)
static const uint8_t ZMAC[6];

static int state(struct rig *r, uint32_t ip) { return net_arp_state(r->s, r->ifi, ip, NULL); }
static int has_mac(struct rig *r, uint32_t ip, const uint8_t *m)
{
    uint8_t got[6] = { 0 };
    return net_arp_state(r->s, r->ifi, ip, got) > NET_ARP_INCOMPLETE && !memcmp(got, m, 6);
}
static int to_mac(struct rig *r, const uint8_t *m, unsigned type)
{
    int n = 0;
    for (int i = 0; i < r->ntx && i < TX_KEEP; i++)
        n += !memcmp(r->tx[i].f, m, 6) && r16(r->tx[i].f + 12) == type;
    return n;
}
static void ping(struct rig *r, uint32_t src, size_t len)
{
    static uint8_t f[1600], m[1500], d[1400];
    size_t n = b_icmp(m, 8, 0, 0x10001, d, len);
    rig_in(r, f, b_frame_ip(f, src, OUR, 1, m, n, 1, 0));
}
static void arp_from(struct rig *r, unsigned op, const uint8_t *edst, const uint8_t *mac, uint32_t ip, uint32_t tpa)
{
    uint8_t f[60];
    rig_in(r, f, b_arp(f, edst, op, mac, ip, op == 2 ? MAC_OUR : ZMAC, tpa));
}
static void answer(struct rig *r, const uint8_t *mac, uint32_t ip) { arp_from(r, 2, MAC_OUR, mac, ip, OUR); }
static void announce(struct rig *r, const uint8_t *mac, uint32_t ip) { arp_from(r, 1, MAC_ALL, mac, ip, ip); }
static int say(struct rig *r, struct net_sock *k, uint32_t ip, const void *d, size_t n)
{
    struct net_addr to = net_addr4(ip);
    return net_sock_send(r->s, k, d, n, &to, 9, r->now);
}
static void pass(struct rig *r, uint64_t ms)
{
    r->now += ms;
    net_tick(r->s, r->now);
}
static struct net_usage use(struct rig *r)
{
    struct net_usage u;
    net_usage_get(r->s, &u);
    return u;
}

/* 1: replies to strangers must not push out neighbours we use. */
static void test_stranger_entries(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    for (int i = 0; i < 300; i++) {
        r.now += 10;
        ping(&r, IPA(10, 0, 0, 3) + i % 240, 3);
    }
    CHECK(state(&r, GW) == NET_ARP_REACHABLE && has_mac(&r, GW, MAC_PEER));
    CHECK(use(&r).arp_strangers <= NET_ARP_STRANGERS);
    CHECK(use(&r).arp_entries <= NET_ARP_STRANGERS + 1);
    arp_from(&r, 1, MAC_OUR, MAC_EVIL, GW, OUR);
    rig_clear(&r);
    struct net_sock *k = rig_udp(&r, 5000);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    CHECK(to_mac(&r, MAC_PEER, 0x800) == 1 && to_mac(&r, MAC_EVIL, 0x800) == 0);
    rig_done(&r);

    /* A table full of our own: a stranger gets no place, and unanswered
     * questions of ours do not push out a neighbour that answered. */
    rig_bare(&r, 1500);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 16, r.now) == NET_OK);
    rig_peer(&r, GW, MAC_PEER);
    k = rig_udp(&r, 5000);
    for (int i = 0; i < 300; i++) {
        r.now++;
        CHECK(say(&r, k, IPA(10, 0, 8, 0) + i, "x", 1) == NET_OK);
    }
    CHECK(has_mac(&r, GW, MAC_PEER));
    CHECK(use(&r).arp_entries == NET_ARP_ENTRIES);
    uint64_t full = rig_stats(&r).arp_table_full;
    ping(&r, IPA(10, 0, 20, 20), 3);
    CHECK(state(&r, IPA(10, 0, 20, 20)) == NET_ARP_NONE && rig_stats(&r).arp_table_full == full + 1);
    CHECK(state(&r, IPA(10, 0, 8, 0) + 299) == NET_ARP_INCOMPLETE);
    /* ... and strangers' places go first when we need one. */
    rig_done(&r);
    rig_bare(&r, 1500);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 16, r.now) == NET_OK);
    k = rig_udp(&r, 5000);
    CHECK(say(&r, k, IPA(10, 0, 7, 7), "x", 1) == NET_OK);       /* the oldest, and ours */
    for (int i = 0; i < NET_ARP_STRANGERS; i++) {
        r.now++;
        ping(&r, IPA(10, 0, 9, 0) + i, 3);
    }
    for (int i = 0; i < NET_ARP_ENTRIES - 1; i++) {
        r.now++;
        CHECK(say(&r, k, IPA(10, 0, 8, 0) + i, "x", 1) == NET_OK);
    }
    CHECK(state(&r, IPA(10, 0, 7, 7)) == NET_ARP_INCOMPLETE);
    CHECK(use(&r).arp_strangers == 0 && use(&r).arp_entries == NET_ARP_ENTRIES);
    rig_done(&r);
}

/* The other reply to a stranger is an ICMP error: the same rules. And a
 * stranger we then write to ourselves is ours from there on. */
static void test_stranger_errors(void)
{
    static struct rig r;
    uint8_t f[128];
    rig_init(&r);
    for (int i = 0; i < 90; i++) {
        r.now += 100;
        rig_in(&r, f, b_frame_udp(f, IPA(10, 0, 0, 3) + i, OUR, 4000, 9, "x", 1));
    }
    CHECK(use(&r).arp_strangers > 0 && use(&r).arp_strangers == use(&r).arp_entries);
    rig_done(&r);

    rig_init(&r);
    uint32_t friend = IPA(10, 0, 0, 4);
    ping(&r, friend, 3);
    struct net_sock *k = rig_udp(&r, 5000);
    CHECK(say(&r, k, friend, "hello", 5) == NET_OK);
    answer(&r, MAC_EVIL, friend);
    CHECK(use(&r).arp_strangers == 0);
    for (int i = 0; i < 200; i++) {
        r.now++;
        ping(&r, IPA(10, 0, 0, 10) + i, 3);
    }
    CHECK(has_mac(&r, friend, MAC_EVIL));
    rig_done(&r);
}

/* 10: other destinations do not give an exhausted one a new start. */
static void test_error_table(void)
{
    static struct rig r;
    uint8_t f[128];
    rig_init(&r);
    for (int i = 0; i < 40; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    for (int i = 0; i < 40; i++)
        rig_in(&r, f, b_frame_udp(f, IPA(10, 0, 0, 10) + i, OUR, 4000, 9, "x", 1));
    uint64_t was = rig_stats(&r).icmp_errors_sent;
    rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(rig_stats(&r).icmp_errors_sent == was);
    rig_done(&r);
}

/* A scanner spoofs a probe from our resolver at one port and watches its own
 * errors: whether the port was open must not show. */
static int errors_for(struct rig *r, uint32_t src, unsigned port)
{
    uint8_t f[128];
    uint64_t before = rig_stats(r).icmp_errors_sent;
    rig_in(r, f, b_frame_udp(f, src, OUR, 53, port, "x", 1));
    return (int)(rig_stats(r).icmp_errors_sent - before);
}

static void test_scan(void)
{
    int right = 0, n = 400;
    for (int t = 0; t < n; t++) {
        static struct rig r;
        rig_init(&r);
        r.e.rng = (uint64_t)t * 77 + 1;
        struct net_route d = { .gateway = GW, .ifindex = 2 };
        CHECK(net_route_add(r.s, &d) == NET_OK);
        struct net_addr dns = net_addr4(IPA(8, 8, 8, 8));
        struct net_sock *k = net_sock_open(r.s, NET_SOCK_UDP);
        CHECK(net_sock_bind(r.s, k, NULL, 40000) == NET_OK && net_sock_connect(r.s, k, &dns, 53) == NET_OK);
        uint32_t a = IPA(203, 0, 113, 1);
        int open = t & 1;
        for (int i = 0; i < 40; i++)
            errors_for(&r, a, 9);
        r.now++;
        for (int i = 0; i < 31; i++)
            errors_for(&r, IPA(203, 0, 114, 1) + i, 9);
        r.now++;
        errors_for(&r, dns.u.v4, open ? 40000 : 40001);
        r.now += 50;
        int got = 0;
        for (int i = 0; i < 3; i++)
            got |= errors_for(&r, a, 9);
        right += (got == 0) == open;
        rig_done(&r);
    }
    CHECK(right > n * 35 / 100 && right < n * 65 / 100);        /* no better than a coin */
}

/* 2: nor fill the room our own datagrams wait in. */
static void test_stranger_budget(void)
{
    static struct rig r;
    static uint8_t big[60000];
    rig_init(&r);
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 60; i++) {
            r.now++;
            ping(&r, IPA(10, 0, 0, 20) + i, 1400);
        }
    CHECK(use(&r).arp_pending_strangers > 0 && use(&r).arp_pending_strangers <= NET_ARP_PEND_STRANGERS);
    CHECK(use(&r).arp_pending_bytes == use(&r).arp_pending_strangers);
    struct net_sock *k = rig_udp(&r, 5000);
    CHECK(say(&r, k, GW, big, 1400) == NET_OK);
    rig_clear(&r);
    answer(&r, MAC_PEER, GW);
    CHECK(to_mac(&r, MAC_PEER, 0x800) == 1);
    /* One of them is found: its reply leaves, and its room is free again. */
    uint32_t before = use(&r).arp_pending_strangers;
    rig_clear(&r);
    answer(&r, MAC_PEER, IPA(10, 0, 0, 20));
    CHECK(to_mac(&r, MAC_PEER, 0x800) >= 1 && use(&r).arp_pending_strangers < before);
    CHECK(use(&r).arp_pending_bytes == use(&r).arp_pending_strangers);
    /* Our own large ones take the strangers' room before they are dropped. */
    uint32_t strangers = use(&r).arp_pending_strangers;
    CHECK(strangers > 16u * 1024);
    static const size_t size[8] = { 60000, 60000, 60000, 60000, 60000, 60000, 60000, 60000 };
    static const int frames[8] = { 41, 41, 41, 41, 41, 41, 41, 41 };
    for (int i = 0; i < 8; i++)
        CHECK(say(&r, k, IPA(10, 0, 0, 200) + i, big, size[i]) == NET_OK);
    CHECK(use(&r).arp_pending_bytes <= NET_ARP_PEND_ALL);
    CHECK(use(&r).arp_pending_strangers < strangers);
    for (int i = 0; i < 8; i++) {
        rig_clear(&r);
        answer(&r, MAC_PEER, IPA(10, 0, 0, 200) + i);
        CHECK(r.ntx == frames[i]);
    }
    for (int i = 0; i < 4; i++)
        pass(&r, 1000);
    CHECK(use(&r).arp_pending_bytes == 0 && use(&r).arp_pending_strangers == 0);
    /* In one entry's queue too, ours push the stranger's reply out, not the other way. */
    CHECK(say(&r, k, IPA(10, 0, 0, 30), "one", 3) == NET_OK);
    ping(&r, IPA(10, 0, 0, 30), 3);
    CHECK(say(&r, k, IPA(10, 0, 0, 30), "two", 3) == NET_OK);
    CHECK(say(&r, k, IPA(10, 0, 0, 30), "three", 5) == NET_OK);
    ping(&r, IPA(10, 0, 0, 30), 3);
    rig_clear(&r);
    answer(&r, MAC_EVIL, IPA(10, 0, 0, 30));
    CHECK(r.ntx == 3);
    for (int i = 0; i < r.ntx; i++)
        CHECK(r.tx[i].f[23] == 17);
    CHECK(!memcmp(r.tx[0].f + 42, "one", 3));
    rig_done(&r);
}

/* 3: what a request claims is not used; a conflicting claim is polled for. */
static void test_claims(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_sock *k = rig_udp(&r, 5000);
    arp_from(&r, 1, MAC_OUR, MAC_EVIL, GW, OUR);
    CHECK(r.ntx == 1 && state(&r, GW) == NET_ARP_NONE);      /* answered, not remembered */
    rig_clear(&r);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    CHECK(to_mac(&r, MAC_ALL, 0x806) == 1 && to_mac(&r, MAC_EVIL, 0x800) == 0 && r.ntx == 1);
    answer(&r, MAC_PEER, GW);

    /* The old address speaks: a conflict, over at once; the entry stays. */
    rig_clear(&r);
    announce(&r, MAC_EVIL, GW);
    CHECK(r.ntx == 2 && to_mac(&r, MAC_ALL, 0x806) == 1 && to_mac(&r, MAC_PEER, 0x806) == 1);
    announce(&r, MAC_EVIL, GW);
    CHECK(r.ntx == 2);                                          /* one attempt at a time */
    answer(&r, MAC_EVIL, GW);
    answer(&r, MAC_PEER, GW);
    CHECK(has_mac(&r, GW, MAC_PEER) && state(&r, GW) == NET_ARP_REACHABLE);
    CHECK(rig_stats(&r).arp_conflict == 1);
    rig_clear(&r);
    announce(&r, MAC_EVIL, GW);
    CHECK(r.ntx == 0);                          /* the next attempt no sooner than two seconds */

    /* The old address stays silent for every round: a card that was changed.
     * Meanwhile the old address is used. */
    pass(&r, 5000);
    rig_clear(&r);
    announce(&r, MAC_EVIL, GW);
    CHECK(to_mac(&r, MAC_ALL, 0x806) == 1);
    answer(&r, MAC_EVIL, GW);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    CHECK(to_mac(&r, MAC_PEER, 0x800) == 1);
    for (int i = 1; i < NET_ARP_TRIES; i++) {
        rig_clear(&r);
        pass(&r, 1000);
        CHECK(to_mac(&r, MAC_ALL, 0x806) == 1 && to_mac(&r, MAC_PEER, 0x806) == 1);
    }
    pass(&r, 999);
    CHECK(has_mac(&r, GW, MAC_PEER));
    pass(&r, 1);
    CHECK(has_mac(&r, GW, MAC_EVIL) && state(&r, GW) == NET_ARP_REACHABLE);

    /* Nobody answers, and replies that are not to us: nothing changes. */
    pass(&r, 5000);
    announce(&r, MAC_PEER, GW);
    arp_from(&r, 2, MAC_ALL, MAC_PEER, GW, IPA(10, 0, 0, 7));
    for (int i = 0; i < NET_ARP_TRIES; i++)
        pass(&r, 1000);
    CHECK(has_mac(&r, GW, MAC_EVIL));

    /* Two new answers and silence from the old one: forget and ask again. */
    static const uint8_t other[6] = { 2, 0, 0, 0, 0, 7 };
    pass(&r, 5000);
    announce(&r, MAC_PEER, GW);
    answer(&r, MAC_PEER, GW);
    answer(&r, other, GW);
    for (int i = 0; i < NET_ARP_TRIES; i++)
        pass(&r, 1000);
    CHECK(state(&r, GW) == NET_ARP_NONE);

    /* The race for the first answer can be lost. It heals when the other
     * side stops answering: the next claim by the true host asks again. */
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    answer(&r, MAC_EVIL, GW);
    CHECK(has_mac(&r, GW, MAC_EVIL));
    answer(&r, MAC_PEER, GW);                                   /* the true host's answer comes late */
    answer(&r, MAC_PEER, GW);
    answer(&r, MAC_EVIL, GW);
    CHECK(has_mac(&r, GW, MAC_EVIL));                           /* the holder speaks: kept */
    pass(&r, 5000);
    announce(&r, MAC_PEER, GW);
    answer(&r, MAC_PEER, GW);
    for (int i = 0; i < NET_ARP_TRIES; i++)
        pass(&r, 1000);
    CHECK(has_mac(&r, GW, MAC_PEER));
    rig_done(&r);
}

/* The holder sees what was sent since the last call and answers in time,
 * but not every question: never NET_ARP_TRIES in a row go unanswered. */
static void holder(struct rig *r, int skip, int *missed)
{
    int asked = to_mac(r, MAC_PEER, 0x806) + to_mac(r, MAC_ALL, 0x806);
    rig_clear(r);
    if (!asked)
        return;
    if (skip && *missed < NET_ARP_TRIES - 1) {
        (*missed)++;
    } else {
        answer(r, MAC_PEER, GW);
        *missed = 0;
    }
}

/* One lost answer, or a question that never left, must not cost the holder
 * its place. */
static void test_claim_loss(void)
{
    static struct rig r;
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    struct net_sock *k = rig_udp(&r, 5000);
    /* A claim and a forged answer every second. */
    int missed = 0;
    for (int t = 0; t < 1200; t++) {
        rig_clear(&r);
        CHECK(say(&r, k, GW, "x", 1) == NET_OK);
        announce(&r, MAC_EVIL, GW);
        answer(&r, MAC_EVIL, GW);
        holder(&r, t % 3 != 2, &missed);
        pass(&r, 1000);
        answer(&r, MAC_EVIL, GW);
        holder(&r, t % 5 != 4, &missed);
        CHECK(has_mac(&r, GW, MAC_PEER));
        if (check_failures)
            break;
    }
    rig_done(&r);

    /* A probe of our own that was running does not end the entry while the
     * claim is being checked. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    k = rig_udp(&r, 5000);
    pass(&r, NET_ARP_REACH_MS);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK && state(&r, GW) == NET_ARP_PROBE);
    pass(&r, 1000);
    pass(&r, 500);
    announce(&r, MAC_EVIL, GW);
    pass(&r, 500);
    pass(&r, 1000);
    answer(&r, MAC_EVIL, GW);
    CHECK(has_mac(&r, GW, MAC_PEER));
    pass(&r, 500);
    answer(&r, MAC_PEER, GW);
    CHECK(has_mac(&r, GW, MAC_PEER) && state(&r, GW) == NET_ARP_REACHABLE);
    rig_done(&r);

    /* The question could not be made: an answer to it is not one. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    r.e.fail_after = 2;             /* the received frame, not the questions */
    announce(&r, MAC_EVIL, GW);
    r.e.fail_after = -1;
    CHECK(r.ntx == 0);
    answer(&r, MAC_EVIL, GW);
    /* That round does not count: NET_ARP_TRIES real ones still follow. */
    for (int i = 0; i < NET_ARP_TRIES; i++) {
        rig_clear(&r);
        pass(&r, 1000);
        CHECK(to_mac(&r, MAC_ALL, 0x806) == 1 && has_mac(&r, GW, MAC_PEER));
    }
    pass(&r, 1000);
    CHECK(has_mac(&r, GW, MAC_PEER));           /* and the forged answer was not kept */
    /* While nothing can be sent at all, the attempt is given up, not won. */
    pass(&r, 5000);
    announce(&r, MAC_EVIL, GW);
    answer(&r, MAC_EVIL, GW);
    for (int i = 0; i < 10; i++) {
        r.e.fail_after = 0;
        pass(&r, 1000);
        r.e.fail_after = -1;
    }
    CHECK(net_tick(r.s, r.now) > r.now + 1000);     /* nothing left to do soon */
    rig_done(&r);

    /* Nor does a probe of our own end an entry over questions never made. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    k = rig_udp(&r, 5000);
    pass(&r, NET_ARP_REACH_MS);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK && state(&r, GW) == NET_ARP_PROBE);
    for (int i = 0; i < 10; i++) {
        r.e.fail_after = 0;
        pass(&r, 1000);
        r.e.fail_after = -1;
    }
    CHECK(state(&r, GW) == NET_ARP_PROBE && has_mac(&r, GW, MAC_PEER));
    for (int i = 0; i < NET_ARP_TRIES; i++)
        pass(&r, 1000);
    CHECK(state(&r, GW) == NET_ARP_NONE);      /* real ones, unanswered: gone */
    rig_done(&r);

    /* Rounds that could not be asked decide nothing, whatever was answered
     * before them. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    announce(&r, MAC_EVIL, GW);
    answer(&r, MAC_EVIL, GW);
    for (int i = 0; i < 10; i++) {
        r.e.fail_after = 0;
        pass(&r, 1000);
        r.e.fail_after = -1;
    }
    CHECK(has_mac(&r, GW, MAC_PEER));
    rig_done(&r);

    /* An announcement by the holder, to everybody, ends the attempt too. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    announce(&r, MAC_EVIL, GW);
    answer(&r, MAC_EVIL, GW);
    announce(&r, MAC_PEER, GW);
    for (int i = 0; i < 6; i++)
        pass(&r, 1000);
    CHECK(has_mac(&r, GW, MAC_PEER) && rig_stats(&r).arp_conflict == 1);
    rig_done(&r);

    /* The holder heard by a frame alone: our probe, all its questions asked,
     * starts over instead of ending at once. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    k = rig_udp(&r, 5000);
    pass(&r, NET_ARP_REACH_MS);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    pass(&r, 1000);
    pass(&r, 1000);
    pass(&r, 500);
    announce(&r, MAC_EVIL, GW);
    pass(&r, 600);
    {
        uint8_t f[128];
        rig_in(&r, f, b_frame_udp(f, FAR, OUR, 1, 9, "from the router", 15));
    }
    pass(&r, 100);
    CHECK(state(&r, GW) == NET_ARP_PROBE && has_mac(&r, GW, MAC_PEER));
    rig_done(&r);

    /* A first resolution whose questions cannot be made still ends. */
    rig_init(&r);
    k = rig_udp(&r, 5000);
    CHECK(say(&r, k, GW, "x", 1) == NET_OK);
    for (int i = 0; i < 5; i++) {
        r.e.fail_after = 0;
        pass(&r, 1000);
        r.e.fail_after = -1;
    }
    CHECK(state(&r, GW) == NET_ARP_NONE);
    rig_done(&r);

    /* Any frame for us from the old address ends the attempt. */
    rig_init(&r);
    rig_peer(&r, GW, MAC_PEER);
    announce(&r, MAC_EVIL, GW);
    answer(&r, MAC_EVIL, GW);
    uint8_t f[128];
    rig_in(&r, f, b_frame_udp(f, FAR, OUR, 1, 9, "from the router", 15));
    for (int i = 0; i < 6; i++)
        pass(&r, 1000);
    CHECK(has_mac(&r, GW, MAC_PEER));
    rig_done(&r);
}

/* N-C: our own unanswered questions go before anything that was ever answered. */
static void test_eviction_order(void)
{
    static struct rig r;
    for (int probe = 0; probe < 2; probe++) {
        rig_bare(&r, 1500);
        CHECK(net_addr_add(r.s, r.ifi, OUR, 16, r.now) == NET_OK);
        rig_peer(&r, GW, MAC_PEER);
        struct net_sock *k = rig_udp(&r, 5000);
        pass(&r, NET_ARP_REACH_MS);
        if (probe)
            CHECK(say(&r, k, GW, "x", 1) == NET_OK && state(&r, GW) == NET_ARP_PROBE);
        else
            CHECK(state(&r, GW) == NET_ARP_STALE);
        for (int i = 0; i < 2 * NET_ARP_ENTRIES; i++) {
            r.now++;
            CHECK(say(&r, k, IPA(10, 0, 8, 0) + i, "x", 1) == NET_OK);
        }
        CHECK(has_mac(&r, GW, MAC_PEER));
        rig_done(&r);
    }
}

/* A disputed entry is not given up for room, however long unused. */
static void test_eviction_disputed(void)
{
    static struct rig r;
    rig_bare(&r, 1500);
    CHECK(net_addr_add(r.s, r.ifi, OUR, 16, r.now) == NET_OK);
    rig_peer(&r, GW, MAC_PEER);
    struct net_sock *k = rig_udp(&r, 5000);
    for (int i = 0; i < NET_ARP_ENTRIES - 1; i++) {
        r.now++;
        CHECK(say(&r, k, IPA(10, 0, 8, 0) + i, "x", 1) == NET_OK);
        answer(&r, MAC_EVIL, IPA(10, 0, 8, 0) + i);
    }
    pass(&r, NET_ARP_REACH_MS);
    CHECK(state(&r, GW) == NET_ARP_STALE && use(&r).arp_entries == NET_ARP_ENTRIES);
    announce(&r, MAC_EVIL, GW);
    CHECK(say(&r, k, IPA(10, 0, 9, 9), "x", 1) == NET_OK);
    CHECK(has_mac(&r, GW, MAC_PEER));
    rig_done(&r);
}

/* N-D: a datagram too big to wait does not empty the queue on its way out.
 * It takes an allocator that asks four times the size: with the kernel's the
 * largest one fits, at any MTU. */
static size_t dear(void *ctx, size_t n) { (void)ctx; return 4 * n; }
static void test_oversize_wait(void)
{
    static struct rig r;
    static uint8_t big[60000];
    rig_size = dear;
    rig_bare(&r, 1500);
    rig_size = NULL;
    CHECK(net_addr_add(r.s, r.ifi, OUR, 24, r.now) == NET_OK);
    struct net_sock *k = rig_udp(&r, 5000);
    CHECK(say(&r, k, GW, "one", 3) == NET_OK && say(&r, k, GW, "two", 3) == NET_OK);
    CHECK(say(&r, k, GW, big, sizeof(big)) == NET_OK);
    rig_clear(&r);
    answer(&r, MAC_PEER, GW);
    CHECK(r.ntx == 2 && rig_stats(&r).arp_pend_dropped == 1);
    rig_done(&r);
}

/* 4: the reverse path, with a default route. */
static void test_reverse_default(void)
{
    static struct rig r;
    uint8_t f[128], buf[8];
    struct net_msg m;
    rig_init(&r);
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    c.mac[5] = 9;
    int b = net_if_add(r.s, &c);
    CHECK(net_if_set_up(r.s, b, 1, r.now) == NET_OK);
    CHECK(net_addr_add(r.s, b, IPA(192, 168, 5, 1), 24, r.now) == NET_OK);
    struct net_route d = { .gateway = GW, .ifindex = (uint8_t)r.ifi };
    CHECK(net_route_add(r.s, &d) == NET_OK);
    struct net_sock *k = rig_udp(&r, 5000);
    rig_in(&r, f, b_frame_udp(f, IPA(192, 168, 5, 7), OUR, 1, 5000, "lan", 3));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == NET_EAGAIN && rig_stats(&r).ip_spoofed == 1);
    rig_in(&r, f, b_frame_udp(f, FAR, OUR, 1, 5000, "far", 3));
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 3);
    /* The far source does not come in through the other card... */
    size_t n = b_frame_udp(f, FAR, IPA(192, 168, 5, 1), 1, 5000, "far", 3);
    memcpy(f, c.mac, 6);
    struct pbuf *p = pb_alloc(net_pool(r.s), 0, (uint32_t)n, 0);
    memcpy(p->data, f, n);
    net_input(r.s, b, p, r.now);
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == NET_EAGAIN && rig_stats(&r).ip_spoofed == 2);
    /* ... until that card has a route that is as good. */
    struct net_route d2 = { .gateway = IPA(192, 168, 5, 254), .ifindex = (uint8_t)b, .metric = 5 };
    CHECK(net_route_add(r.s, &d2) == NET_OK);
    p = pb_alloc(net_pool(r.s), 0, (uint32_t)n, 0);
    memcpy(p->data, f, n);
    net_input(r.s, b, p, r.now);
    CHECK(net_sock_recv(r.s, k, buf, sizeof(buf), &m) == 3 && m.ifindex == b);
    rig_done(&r);
}

/* 5 and 9: an ICMP error is about a datagram that left from where the error
 * arrives. */
static void icmp_about(struct rig *r, uint32_t qsrc, uint32_t qdst, unsigned sport, unsigned dport)
{
    uint8_t q[64], u[16], m[96], f[200];
    size_t n = b_ip(q, qsrc, qdst, 17, u, b_udp(u, qsrc, qdst, sport, dport, NULL, 0), 1, 0);
    n = b_icmp(m, 3, 3, 0, q, n);
    rig_in(r, f, b_frame_ip(f, PEER, OUR, 1, m, n, 1, 0));
}

static void test_error_origin(void)
{
    static struct rig r;
    rig_init(&r);
    struct net_sock *k = net_sock_open(r.s, NET_SOCK_UDP), *sv = net_sock_open(r.s, NET_SOCK_UDP);
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1));
    CHECK(net_sock_bind(r.s, sv, &lo, 53) == NET_OK && net_sock_bind(r.s, k, &lo, 5000) == NET_OK);
    CHECK(net_sock_connect(r.s, k, &lo, 53) == NET_OK);
    icmp_about(&r, IPA(127, 0, 0, 1), IPA(127, 0, 0, 1), 5000, 53);
    CHECK(net_sock_send(r.s, k, "x", 1, NULL, 0, r.now) == NET_OK);
    /* Another of our addresses than the one the error came to. */
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 0, 1, 1), 24, r.now) == NET_OK);
    struct net_sock *u = rig_udp(&r, 6000);
    struct net_sock_err e;
    icmp_about(&r, IPA(10, 0, 1, 1), PEER, 6000, 9);
    CHECK(net_sock_error(r.s, u, &e) == 0);
    icmp_about(&r, OUR, PEER, 6000, 9);
    CHECK(net_sock_error(r.s, u, &e) == 1 && e.err == NET_ECONNREFUSED);
    rig_done(&r);

    /* A socket tied to one interface is not told of another's. */
    rig_init(&r);
    struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    c.mac[5] = 9;
    int b = net_if_add(r.s, &c);
    CHECK(net_if_set_up(r.s, b, 1, r.now) == NET_OK);
    CHECK(net_addr_add(r.s, b, IPA(192, 168, 5, 1), 24, r.now) == NET_OK);
    struct net_sock *a1 = net_sock_open(r.s, NET_SOCK_UDP), *a2 = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_set(r.s, a1, NET_OPT_IFINDEX, r.ifi) == NET_OK && net_sock_set(r.s, a2, NET_OPT_IFINDEX, b) == NET_OK);
    CHECK(net_sock_bind(r.s, a2, NULL, 68) == NET_OK && net_sock_bind(r.s, a1, NULL, 68) == NET_OK);
    icmp_about(&r, OUR, PEER, 68, 9);
    CHECK(net_sock_error(r.s, a2, &e) == 0);
    CHECK(net_sock_error(r.s, a1, &e) == 1);
    /* The same for a neighbour that never answers. */
    struct net_addr to = net_addr4(IPA(10, 0, 0, 77));
    CHECK(net_sock_send(r.s, a1, "x", 1, &to, 9, r.now) == NET_OK);
    for (int i = 0; i < 3; i++)
        pass(&r, 1000);
    CHECK(net_sock_error(r.s, a2, &e) == 0 && net_sock_error(r.s, a1, &e) == 1 && e.err == NET_EHOSTUNREACH);
    rig_done(&r);
}

/* 6: identification from a keyed function (SipHash-2-4; the vector is the
 * paper's, appendix A). */
static unsigned last_id;
static int id_xmit(void *ctx, struct pbuf *b)
{
    (void)ctx;
    if (r16(b->data + 12) == 0x800)
        last_id = r16(b->data + 18);
    pb_free(b);
    return 0;
}

static void test_identification(void)
{
    uint8_t key[16], msg[15];
    for (int i = 0; i < 16; i++)
        key[i] = (uint8_t)i;
    for (int i = 0; i < 15; i++)
        msg[i] = (uint8_t)i;
    CHECK(net_siphash(key, msg, 15) == 0xa129ca6149be45e5u);
    static struct rig r;
    rig_bare(&r, 1500);
    rig_done(&r);
    struct tenv e;
    tenv_init(&e);
    e.rng = 12345;
    struct net_stack *s = net_new(&e.env, NULL);
    struct net_ifconf c = { .mtu = 1500, .xmit = id_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    int i = net_if_add(s, &c);
    CHECK(net_if_set_up(s, i, 1, 1) == NET_OK && net_addr_add(s, i, OUR, 24, 1) == NET_OK);
    struct net_route d = { .gateway = GW, .ifindex = (uint8_t)i };
    CHECK(net_route_add(s, &d) == NET_OK);
    struct net_sock *k = net_sock_open(s, NET_SOCK_UDP), *p = net_sock_open(s, NET_SOCK_ECHO);
    struct net_addr victim = net_addr4(IPA(9, 9, 9, 9));
    CHECK(net_sock_send(s, k, "x", 1, &victim, 53, 1) == NET_OK);
    struct pbuf *b = pb_alloc(net_pool(s), 0, 60, 0);
    b_arp(b->data, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR);
    net_input(s, i, b, 1);
    CHECK(net_sock_send(s, k, "x", 1, &victim, 53, 1) == NET_OK);
    unsigned first = last_id;
    CHECK(net_sock_send(s, k, "x", 1, &victim, 53, 1) == NET_OK);
    CHECK(last_id == ((first + 1) & 0xffff));
    /* A stranger who has its own id can not tell the next one to the victim. */
    int hit = 0;
    for (int a = 1; a < 255; a++) {
        struct net_addr t = net_addr4(IPA(203, 0, 113, a));
        net_sock_send(s, k, "x", 1, &t, 1, 1);
        unsigned mine = last_id;
        net_sock_send(s, k, "x", 1, &victim, 53, 1);
        hit += last_id == ((mine + 1) & 0xffff);
    }
    CHECK(hit == 0);
    net_sock_send(s, k, "x", 1, &victim, 53, 1);
    unsigned udp = last_id;
    net_sock_send(s, p, "x", 1, &victim, 1, 1);
    CHECK(last_id != ((udp + 1) & 0xffff));             /* by protocol, too */
    net_free(s);
    CHECK(e.blocks == 0);
}

/* 7: an echo reply goes to the socket that has the address it was sent to. */
static void test_echo_address(void)
{
    static struct rig r;
    uint8_t m[64], f[200], o[8];
    rig_init(&r);
    CHECK(net_addr_add(r.s, r.ifi, IPA(10, 0, 1, 1), 24, r.now) == NET_OK);
    struct net_sock *a = net_sock_open(r.s, NET_SOCK_ECHO), *b = net_sock_open(r.s, NET_SOCK_ECHO);
    struct net_addr x = net_addr4(OUR), y = net_addr4(IPA(10, 0, 1, 1));
    CHECK(net_sock_bind(r.s, a, &x, 7) == NET_OK && net_sock_bind(r.s, b, &y, 7) == NET_OK);
    size_t n = b_icmp(m, 0, 0, 0x70001, "abc", 3);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, n, 1, 0));
    CHECK(net_sock_recv(r.s, b, o, sizeof(o), NULL) == NET_EAGAIN);
    CHECK(net_sock_recv(r.s, a, o, sizeof(o), NULL) == 3);
    rig_done(&r);
}

/* 10: errors are limited per destination, and how many all together is not
 * to be foretold. */
static unsigned burst_of_errors(uint64_t seed)
{
    static struct rig r;
    uint8_t f[128];
    rig_init(&r);
    r.e.rng = seed;
    unsigned sent = 0;
    for (int i = 0; i < 200; i++) {
        uint32_t src = IPA(10, 0, 0, 2 + i);
        rig_in(&r, f, b_frame_udp(f, src, OUR, 4000, 9, "x", 1));
        sent = (unsigned)rig_stats(&r).icmp_errors_sent;
    }
    rig_done(&r);
    return sent;
}

static void test_error_slot(void)
{
    unsigned lo = 1000, hi = 0;
    for (uint64_t seed = 1; seed <= 8; seed++) {
        static struct rig r;
        uint8_t f[128];
        rig_init(&r);
        r.e.rng = seed * 1237;
        for (int i = 0; i < 60; i++)
            rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
        unsigned n = (unsigned)rig_stats(&r).icmp_errors_sent;
        CHECK(n >= NET_ERR_DEST_BURST / 3 && n <= NET_ERR_DEST_BURST);
        lo = n < lo ? n : lo;
        hi = n > hi ? n : hi;
        rig_done(&r);
    }
    CHECK(hi > lo);
}

static void test_error_limits(void)
{
    static struct rig r;
    uint8_t f[128];
    rig_init(&r);
    for (int i = 0; i < 100; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(rig_stats(&r).icmp_errors_sent == NET_ERR_DEST_BURST);
    for (int i = 0; i < 5; i++)
        rig_in(&r, f, b_frame_udp(f, IPA(10, 0, 0, 3), OUR, 4000, 9, "x", 1));
    CHECK(rig_stats(&r).icmp_errors_sent == NET_ERR_DEST_BURST + 5);       /* one does not use up another's */
    r.now += 500;
    for (int i = 0; i < 100; i++)
        rig_in(&r, f, b_frame_udp(f, PEER, OUR, 4000, 9, "x", 1));
    CHECK(rig_stats(&r).icmp_errors_sent == NET_ERR_DEST_BURST + 5 + NET_ERR_DEST_RATE / 2);
    rig_done(&r);
    unsigned lo = 1000, hi = 0;
    for (uint64_t seed = 1; seed <= 8; seed++) {
        unsigned n = burst_of_errors(seed * 991);
        CHECK(n >= NET_ERR_BURST / 3 && n <= NET_ERR_BURST);
        lo = n < lo ? n : lo;
        hi = n > hi ? n : hi;
    }
    CHECK(hi > lo);
}

/* A socket that has no port yet is nobody's: a forged error about port 0,
 * or an unasked reply with identifier 0, doesn't find it (N1's review). */
static void test_unbound(void)
{
    static struct rig r;
    uint8_t f[256], ip[64], m[128];
    struct net_sock_err e;
    rig_init(&r);
    struct net_sock *u = net_sock_open(r.s, NET_SOCK_UDP), *g = net_sock_open(r.s, NET_SOCK_ECHO);
    size_t n = b_ip(ip, OUR, IPA(10, 0, 0, 3), 17, "\0\0\0\x35\0\x08\0\0", 8, 1, 0);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, b_icmp(m, 3, 3, 0, ip, n), 5, 0));
    CHECK(rig_stats(&r).icmp_errors_rx == 1 && !net_sock_error(r.s, u, &e));
    n = b_ip(ip, OUR, IPA(10, 0, 0, 3), 1, "\x08\0\0\0\0\0\0\x01", 8, 1, 0);
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, b_icmp(m, 3, 1, 0, ip, n), 6, 0));
    CHECK(rig_stats(&r).icmp_errors_rx == 2 && !net_sock_error(r.s, g, &e));
    rig_in(&r, f, b_frame_ip(f, PEER, OUR, 1, m, b_icmp(m, 0, 0, 1, "evil", 4), 7, 0));
    CHECK(rig_stats(&r).icmp_rx == 3 && net_sock_recv(r.s, g, f, sizeof(f), NULL) == NET_EAGAIN);
    net_sock_close(r.s, u);
    net_sock_close(r.s, g);
    rig_done(&r);
}

int main(void)
{
    test_unbound();
    test_stranger_entries();
    test_stranger_errors();
    test_stranger_budget();
    test_error_table();
    test_scan();
    test_claims();
    test_claim_loss();
    test_eviction_order();
    test_eviction_disputed();
    test_oversize_wait();
    test_reverse_default();
    test_error_origin();
    test_identification();
    test_echo_address();
    test_error_limits();
    test_error_slot();
    CHECK_DONE("test_net_review");
}
