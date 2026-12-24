/* Mutated frames into a configured stack with open sockets, under
 * ASan/UBSan: nothing may crash, and what the stack holds stays within its
 * bounds. Most mutants get their checksums repaired so that they reach the
 * code behind them. Two interfaces with a default route (every fifth round:
 * one, without an address), and after every frame the promises of
 * docs/modules/net.md are checked:
 *  - a datagram comes in only where the best route back to its source goes;
 *  - a socket tied to an interface or an address hears only that one;
 *  - nothing from the wire reaches a socket on the loopback;
 *  - one frame never removes or rewrites the gateway's ARP entry, and never
 *    gives an address a hardware address that we did not ask about;
 *  - a gateway that answers one question in NET_ARP_TRIES is never replaced,
 *    whatever others claim, and also when our own buffers run out;
 *  - strangers stay within their share of the ARP table and waiting room,
 *    also in the storms of spoofed pings every few thousand frames;
 *  - an ICMP error quoting another source than it came to reaches nobody.
 * Run: fuzz_net [frames] [seed]. Our own code. */
#include "net_test.h"

static uint64_t rng = 1;
static uint32_t rnd(uint32_t n) { return (uint32_t)(t_next(&rng) % n); }

#define SEEDS 40
#define GW IPA(10, 0, 0, 254)
#define LAN IPA(192, 168, 5, 7)
#define LAN_US IPA(192, 168, 5, 1)
static uint8_t corpus[SEEDS][1600];
static size_t clen[SEEDS];
static int nseed;

static void add(const uint8_t *f, size_t n)
{
    memcpy(corpus[nseed], f, n);
    clen[nseed++] = n;
}

static void make_corpus(void)
{
    static uint8_t f[1600], m[1500], q[1500];
    static const uint8_t z[6];
    uint32_t src = PEER;
    add(f, b_arp(f, MAC_ALL, 1, MAC_PEER, PEER, z, OUR));
    add(f, b_arp(f, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR));
    add(f, b_arp(f, MAC_ALL, 1, MAC_EVIL, IPA(10, 0, 0, 9), z, IPA(10, 0, 0, 9)));
    add(f, b_frame_udp(f, src, OUR, 4000, 7, "hello", 5));
    add(f, b_frame_udp(f, src, OUR, 4000, 9, "closed", 6));
    add(f, b_frame_udp(f, src, 0xffffffffu, 67, 68, "offer", 5));
    add(f, b_frame_udp(f, src, OUR, 4000, 7, m, 1200));
    add(f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, 8, 0, 0x12340001, "ping", 4), 1, 0));
    add(f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, 0, 0, 0x12340001, "pong", 4), 1, 0));
    /* Errors about our own datagrams, UDP and echo. */
    size_t ul = b_udp(m, OUR, PEER, 7, 4000, "x", 1);
    size_t ql = b_ip(q, OUR, PEER, 17, m, ul, 3, 0);
    add(f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, 3, 3, 0, q, ql), 2, 0));
    add(f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, 3, 4, 1400, q, ql), 2, 0));
    size_t el = b_icmp(m, 8, 0, 0x12340001, "x", 1);
    ql = b_ip(q, OUR, PEER, 1, m, el, 3, 0);
    add(f, b_frame_ip(f, src, OUR, 1, m, b_icmp(m, 11, 0, 0, q, ql), 2, 0));
    /* Fragments of one datagram. */
    static uint8_t big[3000];
    size_t bl = b_udp(big, PEER, OUR, 4000, 7, big + 8, 2000);
    add(f, b_frame_ip(f, src, OUR, 17, big, 1000, 500, 0x2000));
    add(f, b_frame_ip(f, src, OUR, 17, big + 1000, 800, 500, 0x2000 | 125));
    add(f, b_frame_ip(f, src, OUR, 17, big + 1800, bl - 1800, 500, 225));
    add(f, b_frame_ip(f, src, OUR, 17, big, 8, 501, 0x2000));
    add(f, b_frame_ip(f, src, OUR, 99, "abcdefgh", 8, 1, 0));
    /* With options. */
    size_t n = b_frame_udp(f, src, OUR, 4000, 7, "options!", 8);
    memmove(f + 42, f + 34, n - 34);
    memset(f + 34, 1, 8);
    f[14] = 0x47;
    w16(f + 16, (unsigned)r16(f + 16) + 8);
    b_ip_fix(f + 14);
    add(f, n + 8);
    /* The second link, the gateway, claims about it, and what only the
     * loopback or the other interface may hear. */
    add(f, b_frame_udp(f, LAN, LAN_US, 4000, 7, "lan", 3));
    add(f, b_frame_udp(f, LAN, LAN_US, 4000, 9000, "lan", 3));
    add(f, b_frame_udp(f, IPA(8, 8, 8, 8), OUR, 53, 7, "far", 3));
    add(f, b_arp(f, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR));
    add(f, b_arp(f, MAC_ALL, 1, MAC_EVIL, GW, z, GW));
    add(f, b_arp(f, MAC_OUR, 1, MAC_EVIL, GW, z, OUR));
    static const struct { uint32_t us, them; unsigned sport, dport; } q4[] = {
        { LAN_US, LAN, 9000, 4000 }, { OUR, PEER, 68, 67 }, { IPA(127, 0, 0, 1), IPA(127, 0, 0, 1), 5353, 53 },
        { LAN_US, LAN, 68, 67 },
    };
    for (unsigned i = 0; i < 4; i++) {
        ul = b_udp(m, q4[i].us, q4[i].them, q4[i].sport, q4[i].dport, "x", 1);
        ql = b_ip(q, q4[i].us, q4[i].them, 17, m, ul, 3, 0);
        add(f, b_frame_ip(f, q4[i].them == LAN ? LAN : PEER, q4[i].us == LAN_US ? LAN_US : OUR, 1, m,
                          b_icmp(m, 3, 3, 0, q, ql), 2, 0));
    }
    add(f, b_frame_ip(f, LAN, LAN_US, 1, m, b_icmp(m, 0, 0, 0x12340001, "pong", 4), 1, 0));
    add(f, b_frame_ip(f, PEER, OUR, 1, m, b_icmp(m, 8, 0, 0x12340001, "ping", 4), 1, 0));
}

/* Make the lengths' checksums right again, where the mutant still has a
 * shape in which that means something. */
static void repair(uint8_t *f, size_t n)
{
    if (n < 34 || f[12] != 8 || f[13] != 0)
        return;
    uint8_t *ip = f + 14;
    size_t hl = (size_t)(ip[0] & 15) * 4, total = r16(ip + 2);
    if (hl < 20 || 14 + hl > n)
        return;
    if (rnd(10))
        b_ip_fix(ip);
    if (total < hl || 14 + total > n || (r16(ip + 6) & 0x3fff))
        return;
    uint8_t *t = ip + hl;
    size_t tl = total - hl;
    if (ip[9] == 1 && tl >= 8) {
        if (tl >= 36 && rnd(2) && (t[8] & 15) == 5)
            b_ip_fix(t + 8);
        w16(t + 2, 0);
        w16(t + 2, t_cksum(t, tl, 0));
    } else if (ip[9] == 17 && tl >= 8) {
        size_t ul = r16(t + 4);
        if (ul >= 8 && ul <= tl) {
            w16(t + 6, 0);
            w16(t + 6, t_cksum(t, ul, r16(ip + 12) + r16(ip + 14) + r16(ip + 16) + r16(ip + 18) + 17
                               + (uint32_t)ul));
        }
    }
}

static size_t mutate(uint8_t *f, size_t n)
{
    static const uint16_t edge[] = { 0, 1, 7, 8, 19, 20, 27, 28, 0x1fff, 0x2000, 0x3fff, 0x7fff, 0x8000, 0xfff8,
                                     0xffff, 1480, 1500, 576, 68, 65515 };
    for (int k = 1 + (int)rnd(4); k > 0; k--) {
        switch (rnd(9)) {
        case 0:
            f[rnd((uint32_t)n)] ^= (uint8_t)(1 << rnd(8));
            break;
        case 1:
            f[rnd((uint32_t)n)] = (uint8_t)rnd(256);
            break;
        case 2:
            if (rnd(3) == 0 && n > 1)
                n = 1 + rnd((uint32_t)n - 1);
            break;
        case 3:
            if (n + 64 < 1600) {
                size_t more = rnd(64);
                memset(f + n, (int)rnd(256), more);
                n += more;
            }
            break;
        case 4: {       /* a length, offset, id or port field */
            static const int at[] = { 16, 18, 20, 36, 38, 34, 40, 20, 16 };
            int a = at[rnd(9)];
            if ((size_t)a + 1 < n)
                w16(f + a, rnd(2) ? edge[rnd(20)] : (rnd(2) ? r16(f + a) + rnd(17) - 8 : rnd(65536)));
            break;
        }
        case 5:         /* addresses */
            if (n >= 34) {
                static const uint32_t ips[] = { 0, OUR, PEER, IPA(10, 0, 0, 255), IPA(10, 0, 0, 9), 0xffffffffu,
                                                IPA(224, 0, 0, 1), IPA(127, 0, 0, 1), IPA(8, 8, 8, 8), GW, LAN,
                                                LAN_US };
                w32(f + (rnd(2) ? 26 : 30), rnd(4) ? ips[rnd(12)] : IPA(10, 0, 0, 2 + rnd(250)));
            }
            break;
        case 6:         /* the ICMP type and code, or the protocol */
            if (n >= 36) {
                if (rnd(2))
                    f[34] = (uint8_t)rnd(16), f[35] = (uint8_t)rnd(6);
                else
                    f[23] = rnd(2) ? 1 : 17;
            }
            break;
        case 7:         /* the header length */
            if (n > 14)
                f[14] = (uint8_t)(0x40 | rnd(16));
            break;
        default:        /* fragment fields */
            if (n >= 22) {
                w16(f + 20, (rnd(2) << 13) | (rnd(2) ? rnd(400) : rnd(8192)));
                w16(f + 18, 500 + rnd(8));
            }
        }
    }
    return n;
}

enum { K_ANY, K_DHCP, K_PING, K_CONN, K_LAN, K_PINGLAN, K_LO, NK };
static struct rig r;
static struct net_sock *k[NK];
static uint8_t buf[66000];
static int ifb, two_defaults;               /* the second interface, 0 in bare rounds */
static uint64_t delivered[NK], errors[NK], gw_checked, strays, claim_steps;

/* May a datagram from src come in on ifindex? The model of the routes. */
static int way_back(uint32_t src, int ifindex)
{
    if (!src)
        return 1;           /* 0.0.0.0, only ever to the broadcast */
    if (src >> 8 == OUR >> 8)
        return ifindex == r.ifi;
    if (src >> 8 == LAN_US >> 8)
        return ifindex == ifb;
    return ifindex == r.ifi || (two_defaults && ifindex == ifb);
}

/* Reads everything; `from` is the interface the last frame came in on, or 0
 * when something else happened. */
static void collect(int from)
{
    for (int w = 0; w < NK; w++) {
        struct net_msg m;
        struct net_sock_err e;
        while (net_sock_recv(r.s, k[w], buf, rnd(2) ? sizeof(buf) : rnd(40), &m) >= 0) {
            delivered[w]++;
            if (m.ifindex != NET_LOOPBACK && ifb) {
                CHECK(way_back(m.from.u.v4, m.ifindex));
                CHECK(w != K_LO);
                CHECK((w != K_DHCP && w != K_PING) || m.ifindex == r.ifi);
                CHECK((w != K_LAN && w != K_PINGLAN) || m.ifindex == ifb);
            }
        }
        if (net_sock_error(r.s, k[w], &e) && from && e.icmp_type) {
            errors[w]++;
            CHECK(w != K_LO);
            CHECK(w != K_DHCP || from == r.ifi);
            CHECK(w != K_LAN || from == ifb);
        }
    }
}

static void start(long i, long round)
{
    ifb = two_defaults = 0;
    memset(k, 0, sizeof(k));
    if (round % 5 == 0) {
        rig_bare(&r, 1500);             /* no address: the DHCP path */
    } else {
        rig_init(&r);
        struct net_ifconf c = { .mtu = 1500, .ctx = &r, .xmit = rig_xmit };
        memcpy(c.mac, MAC_OUR, 6);
        c.mac[5] = 9;
        ifb = net_if_add(r.s, &c);
        CHECK(net_if_set_up(r.s, ifb, 1, r.now) == NET_OK);
        CHECK(net_addr_add(r.s, ifb, LAN_US, 24, r.now) == NET_OK);
        struct net_route def = { .gateway = GW, .ifindex = (uint8_t)r.ifi };
        CHECK(net_route_add(r.s, &def) == NET_OK);
        if (round % 3 == 0) {
            struct net_route d2 = { .gateway = LAN, .ifindex = (uint8_t)ifb, .metric = 5 };
            CHECK(net_route_add(r.s, &d2) == NET_OK);
            two_defaults = 1;
        }
    }
    r.e.rng = (uint64_t)i + 1;
}

static void open_sockets(void)
{
    struct net_addr lo = net_addr4(IPA(127, 0, 0, 1)), us = net_addr4(OUR), lan = net_addr4(LAN_US);
    k[K_ANY] = rig_udp(&r, 7);
    k[K_DHCP] = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_set(r.s, k[K_DHCP], NET_OPT_IFINDEX, r.ifi) == NET_OK);
    CHECK(net_sock_set(r.s, k[K_DHCP], NET_OPT_BROADCAST, 1) == NET_OK);
    CHECK(net_sock_bind(r.s, k[K_DHCP], NULL, 68) == NET_OK);
    k[K_PING] = net_sock_open(r.s, NET_SOCK_ECHO);
    CHECK(net_sock_bind(r.s, k[K_PING], ifb ? &us : NULL, 0x1234) == NET_OK);
    k[K_CONN] = net_sock_open(r.s, NET_SOCK_UDP);
    k[K_LAN] = net_sock_open(r.s, NET_SOCK_UDP);
    k[K_PINGLAN] = net_sock_open(r.s, NET_SOCK_ECHO);
    if (ifb) {
        CHECK(net_sock_set(r.s, k[K_LAN], NET_OPT_IFINDEX, ifb) == NET_OK);
        CHECK(net_sock_bind(r.s, k[K_LAN], NULL, 9000) == NET_OK);
        CHECK(net_sock_bind(r.s, k[K_PINGLAN], &lan, 0x1234) == NET_OK);
    }
    k[K_LO] = net_sock_open(r.s, NET_SOCK_UDP);
    CHECK(net_sock_bind(r.s, k[K_LO], &lo, 5353) == NET_OK);
    CHECK(net_sock_connect(r.s, k[K_LO], &lo, 53) == NET_OK);     /* and never sends */
}

/* Many spoofed neighbours at once: they must take neither the gateway nor
 * the room our own datagrams wait in. */
static void storm(void)
{
    static uint8_t f[1600], m[1500], d[1400];
    struct net_addr far = net_addr4(IPA(9, 9, 9, 9)), near = net_addr4(IPA(10, 0, 0, 1));
    uint8_t g[60], mac[6];
    near.u.v4 = IPA(10, 0, 0, 252);
    net_if_set_up(r.s, r.ifi, 0, r.now);            /* an empty cache to start from */
    net_if_set_up(r.s, r.ifi, 1, r.now);
    r.now += 3000;
    net_sock_send(r.s, k[K_ANY], "own", 3, &far, 53, r.now);
    rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR));
    CHECK(net_arp_state(r.s, r.ifi, GW, NULL) == NET_ARP_REACHABLE);
    size_t len = rnd(2) ? 3 : 1400;
    for (int j = 0; j < 300; j++) {
        r.now += 10;
        size_t n = b_icmp(m, 8, 0, 0x10001, d, len);
        rig_in(&r, f, b_frame_ip(f, IPA(10, 0, 0, 2 + j % 240), OUR, 1, m, n, 1, 0));
        struct net_usage u;
        net_usage_get(r.s, &u);
        CHECK(u.arp_strangers <= NET_ARP_STRANGERS && u.arp_pending_strangers <= NET_ARP_PEND_STRANGERS);
        CHECK(net_arp_state(r.s, r.ifi, GW, mac) > NET_ARP_INCOMPLETE && !memcmp(mac, MAC_PEER, 6));
    }
    uint64_t dropped = rig_stats(&r).arp_pend_dropped;
    r.ntx = 0;
    CHECK(net_sock_send(r.s, k[K_ANY], d, 1400, &far, 53, r.now) == NET_OK);
    int out = 0;
    for (int j = 0; j < r.ntx && j < TX_KEEP; j++)
        out += !memcmp(r.tx[j].f, MAC_PEER, 6) && r.tx[j].f[23] == 17;
    CHECK(out == 1);                                /* at once, to the gateway */
    CHECK(net_sock_send(r.s, k[K_ANY], d, 1400, &near, 53, r.now) == NET_OK);
    CHECK(rig_stats(&r).arp_pend_dropped == dropped);
    r.ntx = 0;
}

/* How many questions for the gateway were sent to us, the holder (MAC_PEER),
 * since the last call. */
static int asked_holder(int *broadcast_seen)
{
    int asked = 0;
    for (int j = 0; j < r.ntx && j < TX_KEEP; j++) {
        const uint8_t *t = r.tx[j].f;
        if (r16(t + 12) != 0x0806 || r16(t + 20) != 1 || r32(t + 38) != GW)
            continue;
        int all = !memcmp(t, MAC_ALL, 6);
        *broadcast_seen |= all;
        asked |= all || !memcmp(t, MAC_PEER, 6);
    }
    r.ntx = 0;
    return asked;
}

/* Claims and forged answers for the gateway, while the holder's answers and
 * our own buffers get lost. The holder answers at least one question in
 * NET_ARP_TRIES: it must never be replaced. */
static void claims(void)
{
    struct net_addr far = net_addr4(IPA(9, 9, 9, 9));
    uint8_t g[60], mac[6];
    net_if_set_up(r.s, r.ifi, 0, r.now);
    net_if_set_up(r.s, r.ifi, 1, r.now);
    r.now += 3000;
    net_tick(r.s, r.now);
    net_sock_send(r.s, k[K_ANY], "own", 3, &far, 53, r.now);
    rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR));
    CHECK(net_arp_state(r.s, r.ifi, GW, NULL) == NET_ARP_REACHABLE);
    r.ntx = 0;
    int missed = 0;
    for (int t = 0; t < 40; t++) {
        r.now += rnd(8) ? 1000 : rnd(20000);
        if (rnd(6) == 0)
            r.e.fail_after = (int)rnd(3);
        net_tick(r.s, r.now);
        r.e.fail_after = -1;
        if (rnd(2))
            net_sock_send(r.s, k[K_ANY], "own", 3, &far, 53, r.now);
        if (rnd(2))
            rig_in(&r, g, b_arp(g, MAC_ALL, 1, MAC_EVIL, GW, MAC_OUR, rnd(2) ? GW : OUR));
        if (rnd(2))
            rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_EVIL, GW, MAC_OUR, OUR));
        /* The holder looks, and again after a late forged answer: that one
         * may open a new attempt, which has its questions too. */
        for (int look = 0; look < 2; look++) {
            int round = 0;
            if (asked_holder(&round)) {
                if (missed < NET_ARP_TRIES - 1 && rnd(4)) {
                    missed++;
                } else {
                    rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR));
                    missed = 0;
                }
            }
            if (!look && rnd(2))
                rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_EVIL, GW, MAC_OUR, OUR));
        }
        CHECK(net_arp_state(r.s, r.ifi, GW, mac) > NET_ARP_INCOMPLETE && !memcmp(mac, MAC_PEER, 6));
        claim_steps++;
        if (check_failures)
            break;
    }
    r.ntx = 0;
}

int main(int argc, char **argv)
{
    long total = argc > 1 ? atol(argv[1]) : 2000000;
    rng = argc > 2 ? strtoull(argv[2], NULL, 0) : 12345;
    make_corpus();
    CHECK(nseed <= SEEDS);
    static uint8_t f[1700];
    struct net_stats sum = { 0 };
    long rounds = 0;
    for (long i = 0; i < total; i++) {
        if (i % 20000 == 0) {
            if (i) {
                struct net_stats st = rig_stats(&r);
                uint64_t *a = (uint64_t *)&sum, *b = (uint64_t *)&st;
                for (size_t j = 0; j < sizeof(st) / 8; j++)
                    a[j] += b[j];
                rig_done(&r);
            }
            start(i, ++rounds);
            open_sockets();
        }
        int s = (int)rnd((uint32_t)nseed);
        size_t n = clen[s];
        memcpy(f, corpus[s], n);
        /* Which card: mostly the one the addresses belong to. */
        int in = r.ifi;
        int lan_frame = n >= 42 && (r32(f + 30) == LAN_US);
        if (ifb && (lan_frame ? rnd(10) != 0 : rnd(10) == 0)) {
            in = ifb;
            if (!memcmp(f, MAC_OUR, 6))
                f[5] = 9;
        }
        if (rnd(20)) {
            n = mutate(f, n);
            if (rnd(10) < 7)
                repair(f, n);
        }
        r.now += rnd(50) ? rnd(3) : rnd(40000);
        net_tick(r.s, r.now);           /* nothing is due while the frame is handled */
        collect(0);
        /* An error whose quoted source is not where it came to is nobody's. */
        int stray = n >= 70 && f[12] == 8 && f[13] == 0 && f[14] == 0x45 && f[23] == 1
                    && (f[34] == 3 || f[34] == 11 || f[34] == 12) && f[42] == 0x45 && r32(f + 30) != r32(f + 54);
        /* What the frame must not do to ARP. */
        uint8_t gm[6], gm2[6];
        int gs = net_arp_state(r.s, r.ifi, GW, gm);
        uint32_t who = n >= 42 && f[12] == 8 ? (f[13] == 6 ? r32(f + 28) : r32(f + 26)) : PEER;
        int ws = net_arp_state(r.s, in, who, NULL);
        struct pbuf *b = pb_alloc(net_pool(r.s), rnd(3) * 32, (uint32_t)n, 0);
        if (b) {
            memcpy(b->data, f, n);              /* exactly n bytes: ASan sees any step past them */
            if (rnd(200) == 0)
                r.e.fail_after = (int)rnd(4);
            net_input(r.s, in, b, r.now);
            r.e.fail_after = -1;
        }
        if (gs > NET_ARP_INCOMPLETE) {
            gw_checked++;
            CHECK(net_arp_state(r.s, r.ifi, GW, gm2) > NET_ARP_INCOMPLETE && !memcmp(gm, gm2, 6));
        }
        if (ws == NET_ARP_NONE)
            CHECK(net_arp_state(r.s, in, who, NULL) <= NET_ARP_INCOMPLETE);
        if (stray) {
            struct net_sock_err e;
            for (int w = 0; w < NK; w++) {
                CHECK(!net_sock_error(r.s, k[w], &e) || !e.icmp_type);
                strays++;
            }
        }
        collect(in);
        if (ifb && i % 7000 == 3500)
            storm();
        if (ifb && i % 5000 == 1200)
            claims();
        /* Our own traffic: the gateway is used and answers. */
        if (ifb && rnd(50) == 0) {
            struct net_addr to = net_addr4(IPA(9, 9, 9, 9));
            net_sock_send(r.s, k[K_ANY], "own", 3, &to, 53, r.now);
            if (net_arp_state(r.s, r.ifi, GW, NULL) != NET_ARP_REACHABLE) {
                uint8_t g[60];
                rig_in(&r, g, b_arp(g, MAC_OUR, 2, MAC_PEER, GW, MAC_OUR, OUR));
            }
        }
        if (rnd(8) == 0) {
            struct net_addr to = net_addr4(rnd(4) == 0 ? IPA(10, 0, 0, 1 + rnd(20))
                                           : rnd(3) == 0 ? IPA(127, 0, 0, 1) : rnd(2) ? LAN : rnd(2) ? 0xffffffffu
                                           : PEER);
            int w = (int)rnd(K_LO);
            if (rnd(200) == 0)
                r.e.fail_after = (int)rnd(8);
            net_sock_send(r.s, k[w], buf, rnd(30) ? rnd(100) : rnd(5000), &to, (uint16_t)(rnd(2) ? 4000 : 7), r.now);
            r.e.fail_after = -1;
        }
        if (rnd(3000) == 0) {
            struct net_addr to = net_addr4(PEER);
            if (rnd(2)) {
                net_sock_connect(r.s, k[K_CONN], &to, 4000);
            } else {
                net_if_set_up(r.s, r.ifi, 0, r.now);
                net_if_set_up(r.s, r.ifi, 1, r.now);
            }
        }
        if (i % 97 == 0) {
            struct net_usage u;
            net_usage_get(r.s, &u);
            CHECK(u.arp_entries <= NET_ARP_ENTRIES && u.arp_pending_bytes <= NET_ARP_PEND_ALL);
            CHECK(u.arp_strangers <= NET_ARP_STRANGERS && u.arp_pending_strangers <= NET_ARP_PEND_STRANGERS);
            CHECK(u.arp_pending_strangers <= u.arp_pending_bytes);
            CHECK(u.reass_contexts <= NET_REASS_MAX && u.reass_bytes <= NET_REASS_BYTES);
            CHECK(u.loop_queued <= NET_LOOP_MAX && u.pool_used <= NET_POOL_DEFAULT
                  && u.sock_bytes <= NET_POOL_DEFAULT / NET_POOL_RQ);
        }
        if (check_failures) {
            fprintf(stderr, "frame %ld, seed %d\n", i, s);
            break;
        }
        r.ntx = 0;
    }
    struct net_stats st = rig_stats(&r);
    uint64_t *a = (uint64_t *)&sum, *b = (uint64_t *)&st;
    for (size_t j = 0; j < sizeof(st) / 8; j++)
        a[j] += b[j];
    rig_done(&r);
    /* The mutants must have got deep, and the checks had something to check. */
    if (!check_failures) {
        CHECK(sum.udp_rx > (uint64_t)total / 40 && sum.reass_done > 100 && sum.icmp_errors_rx > 100);
        CHECK(sum.reass_overlap > 100 && sum.ip_bad_option > 10 && sum.icmp_echo_replied > 100);
        CHECK(sum.ip_spoofed > 100 && sum.arp_protected > 100 && gw_checked > (uint64_t)total / 10);
        CHECK(delivered[K_ANY] > 100 && delivered[K_DHCP] > 10 && delivered[K_LAN] > 100);
        CHECK(delivered[K_PING] > 10 && delivered[K_PINGLAN] > 10);
        CHECK(errors[K_DHCP] > 10 && errors[K_LAN] > 10 && strays > 100 && claim_steps > 2000);
    }
    printf("fuzz_net: %ld frames: udp %llu, reassembled %llu, overlaps %llu, icmp errors in %llu, echo %llu, "
           "spoofed %llu, gateway checks %llu\n",
           total, (unsigned long long)sum.udp_rx, (unsigned long long)sum.reass_done,
           (unsigned long long)sum.reass_overlap, (unsigned long long)sum.icmp_errors_rx,
           (unsigned long long)sum.icmp_echo_replied, (unsigned long long)sum.ip_spoofed,
           (unsigned long long)gw_checked);
    CHECK_DONE("fuzz_net");
}
