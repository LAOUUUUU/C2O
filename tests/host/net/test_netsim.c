/* Two and three stacks over simulated links: UDP and ping arrive whole or
 * not at all, never changed, whatever the link does; runs repeat exactly.
 * With an argument, also writes a capture there for tcpdump. Our own code. */
#include "netsim.h"

#define A IPA(10, 0, 0, 1)
#define B IPA(10, 0, 0, 2)
#define C IPA(10, 0, 0, 3)

/* Datagram i: its number, then bytes that follow from number and length. */
static void fill(uint8_t *d, size_t n, uint32_t i)
{
    w32(d, i);
    w32(d + 4, (uint32_t)n);
    uint64_t s = i * 1000003ull + n;
    uint64_t v = 0;
    for (size_t k = 8; k < n; k++) {
        if ((k & 7) == 0)
            v = t_next(&s);
        d[k] = (uint8_t)(v >> ((k & 7) * 8));
    }
}

static uint64_t rig_conflicts(struct net_stack *s)
{
    struct net_stats st;
    net_stats_get(s, &st);
    return st.arp_conflict;
}

struct result { unsigned sent, got, dups, pings, echoed; uint64_t hash; };

static void mix(struct result *res, const void *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        res->hash = (res->hash ^ ((const uint8_t *)p)[i]) * 0x100000001b3u;
}

static struct result run(uint64_t seed, const struct sim_link *l, unsigned mtu, unsigned count,
                         size_t maxlen, const char *pcap)
{
    static struct sim m;
    static uint8_t d[9000], want[9000], buf[9000];
    static uint8_t seen[2000], sentlen_ok[2000];
    static uint32_t len[2000];
    struct result res = { .hash = 0xcbf29ce484222325u };
    memset(seen, 0, sizeof(seen));
    memset(sentlen_ok, 0, sizeof(sentlen_ok));
    sim_init(&m, seed);
    m.link[0] = *l;
    if (pcap)
        CHECK(sim_pcap(&m, pcap) == 0);
    int a = sim_node(&m), b = sim_node(&m);
    sim_attach(&m, a, 0, A, 24, mtu);
    sim_attach(&m, b, 0, B, 24, mtu);
    struct net_sock *ta = net_sock_open(m.node[a].s, NET_SOCK_UDP);
    struct net_sock *tb = net_sock_open(m.node[b].s, NET_SOCK_UDP);
    struct net_sock *pa = net_sock_open(m.node[a].s, NET_SOCK_ECHO);
    CHECK(net_sock_bind(m.node[b].s, tb, NULL, 7) == NET_OK);
    struct net_addr to = net_addr4(B);
    /* Resolve both ways first (B asks for A before it can answer): what
     * ARP's short queue drops is test_net_arp's matter. */
    for (int i = 0, back = 0; i < 100 && !back; i++) {
        struct net_msg w;
        if (i % 10 == 0)
            CHECK(net_sock_send(m.node[a].s, pa, "warm-up!", 8, &to, 60000, m.now) == NET_OK
                  || net_sock_error(m.node[a].s, pa, &(struct net_sock_err){ 0 }));
        sim_run(&m, 100);
        back = net_sock_recv(m.node[a].s, pa, buf, sizeof(buf), &w) >= 0;
    }
    uint64_t pick = seed ^ 0x55;
    for (unsigned i = 0; i < count + 50; i++) {
        if (i < count) {
            len[i] = (uint32_t)(8 + t_next(&pick) % (t_next(&pick) % 4 ? 200 : maxlen - 8));
            fill(d, len[i], i);
            int rc = net_sock_send(m.node[a].s, ta, d, len[i], &to, 7, m.now);
            CHECK(rc == NET_OK);
            sentlen_ok[i] = 1;
            res.sent++;
            if (i % 5 == 0) {
                CHECK(net_sock_send(m.node[a].s, pa, d, len[i] < 1000 ? len[i] : 1000, &to,
                                    (uint16_t)i, m.now) == NET_OK);
                res.pings++;
            }
        }
        sim_run(&m, 20);
        struct net_msg msg;
        long n;
        while ((n = net_sock_recv(m.node[b].s, tb, buf, sizeof(buf), &msg)) >= 0) {
            uint32_t j = r32(buf);
            CHECK(n >= 8 && j < count && sentlen_ok[j] && (uint32_t)n == len[j] && msg.len == (uint32_t)n);
            if (n < 8 || j >= count)
                continue;
            fill(want, len[j], j);
            CHECK(!memcmp(buf, want, len[j]));
            CHECK(msg.from.u.v4 == A);
            res.dups += seen[j];
            res.got += !seen[j];
            seen[j] = 1;
            mix(&res, buf, (size_t)n);
        }
        while ((n = net_sock_recv(m.node[a].s, pa, buf, sizeof(buf), &msg)) >= 0) {
            uint32_t j = msg.port;
            if (j == 60000)
                continue;
            CHECK(j < count && j % 5 == 0);
            size_t pl = len[j] < 1000 ? len[j] : 1000;
            fill(want, len[j], j);
            CHECK((size_t)n == pl && !memcmp(buf, want, pl) && msg.from.u.v4 == B);
            res.echoed++;
            mix(&res, buf, (size_t)n);
        }
    }
    /* Then everything settles and nothing is held. */
    sim_run(&m, 700000);
    for (int i = 0; i < 2; i++) {
        struct net_usage u;
        net_usage_get(m.node[i].s, &u);
        CHECK(u.reass_contexts == 0 && u.arp_pending_bytes == 0 && u.loop_queued == 0);
    }
    mix(&res, &m.delivered, sizeof(m.delivered));
    sim_free(&m);
    return res;
}

static void test_impairments(void)
{
    static const struct { const char *name; struct sim_link l; unsigned mtu; size_t max; } t[] = {
        { "clean", { .delay_ms = 2 }, 1500, 6000 },
        { "loss", { .loss = 150, .delay_ms = 2 }, 1500, 6000 },
        { "dup", { .dup = 300, .delay_ms = 2, .jitter_ms = 3 }, 1500, 6000 },
        { "reorder", { .reorder = 300, .reorder_ms = 90, .delay_ms = 1, .jitter_ms = 30 }, 1500, 6000 },
        { "delay", { .delay_ms = 400, .jitter_ms = 200 }, 1500, 3000 },
        { "slow", { .bits_per_s = 800000, .queue = 20, .delay_ms = 5 }, 1500, 6000 },
        { "small-mtu", { .delay_ms = 2, .jitter_ms = 2 }, 296, 4000 },
        { "corrupt", { .corrupt = 200, .delay_ms = 2 }, 1500, 4000 },
        { "all", { .loss = 80, .dup = 80, .reorder = 100, .corrupt = 50, .delay_ms = 3, .jitter_ms = 25,
                   .bits_per_s = 20000000 }, 576, 8000 },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        unsigned sent = 0, got = 0, dups = 0, pings = 0, echoed = 0;
        for (uint64_t seed = 1; seed <= 20; seed++) {
            struct result r = run(seed * 7919 + i, &t[i].l, t[i].mtu, 100, t[i].max, NULL);
            sent += r.sent;
            got += r.got;
            dups += r.dups;
            pings += r.pings;
            echoed += r.echoed;
            if (check_failures) {
                fprintf(stderr, "impairment %s, seed %llu\n", t[i].name, (unsigned long long)seed);
                return;
            }
        }
        printf("  %-9s udp %4u/%u (+%u copies), ping %3u/%u\n", t[i].name, got, sent, dups, echoed, pings);
        if (i == 0)
            CHECK(got == sent && dups == 0 && echoed == pings);
        else if (i == 4 || i == 6)
            CHECK(got == sent && echoed >= pings * 9 / 10);
        else
            CHECK(got > sent / 3 && echoed > pings / 4);
        if (i == 1)
            CHECK(got < sent);
        if (i == 2)
            CHECK(dups > 0);
    }
}

static void test_repeatable(void)
{
    static const struct sim_link l = { .loss = 100, .dup = 100, .reorder = 100, .delay_ms = 3, .jitter_ms = 9 };
    struct result a = run(42, &l, 1500, 200, 6000, NULL);
    struct result b = run(42, &l, 1500, 200, 6000, NULL);
    struct result c = run(43, &l, 1500, 200, 6000, NULL);
    CHECK(a.hash == b.hash && a.got == b.got && a.echoed == b.echoed);
    CHECK(a.hash != c.hash);
}

/* Three hosts on one wire, and a host with two wires: each stack keeps to
 * its own. */
static void test_three(void)
{
    static struct sim m;
    char buf[64];
    struct net_msg msg;
    sim_init(&m, 5);
    int a = sim_node(&m), b = sim_node(&m), c = sim_node(&m);
    sim_attach(&m, a, 0, A, 24, 1500);
    sim_attach(&m, b, 0, B, 24, 1500);
    sim_attach(&m, c, 0, C, 24, 1500);
    sim_attach(&m, c, 1, IPA(10, 0, 1, 3), 24, 1500);
    int d = sim_node(&m);
    sim_attach(&m, d, 1, IPA(10, 0, 1, 4), 24, 1500);
    struct net_sock *k[4];
    for (int i = 0; i < 4; i++) {
        k[i] = net_sock_open(m.node[i].s, NET_SOCK_UDP);
        CHECK(net_sock_bind(m.node[i].s, k[i], NULL, 7) == NET_OK);
    }
    struct net_addr to = net_addr4(C), all = net_addr4(IPA(10, 0, 0, 255)), dd = net_addr4(IPA(10, 0, 1, 4));
    CHECK(net_sock_send(m.node[a].s, k[a], "to c", 4, &to, 7, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_recv(m.node[c].s, k[c], buf, sizeof(buf), &msg) == 4);
    CHECK(net_sock_recv(m.node[b].s, k[b], buf, sizeof(buf), &msg) == NET_EAGAIN);
    CHECK(net_sock_set(m.node[a].s, k[a], NET_OPT_BROADCAST, 1) == NET_OK);
    CHECK(net_sock_send(m.node[a].s, k[a], "all", 3, &all, 7, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_recv(m.node[b].s, k[b], buf, sizeof(buf), &msg) == 3);
    CHECK(net_sock_recv(m.node[c].s, k[c], buf, sizeof(buf), &msg) == 3);
    CHECK(net_sock_recv(m.node[d].s, k[d], buf, sizeof(buf), &msg) == NET_EAGAIN);
    CHECK(net_sock_send(m.node[c].s, k[c], "to d", 4, &dd, 7, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_recv(m.node[d].s, k[d], buf, sizeof(buf), &msg) == 4 && msg.from.u.v4 == IPA(10, 0, 1, 3));
    /* C is not a router. */
    struct net_route via = { .gateway = C, .ifindex = 2 };
    CHECK(net_route_add(m.node[a].s, &via) == NET_OK);
    CHECK(net_sock_send(m.node[a].s, k[a], "far", 3, &dd, 7, m.now) == NET_OK);
    sim_run(&m, 100);
    CHECK(net_sock_recv(m.node[d].s, k[d], buf, sizeof(buf), &msg) == NET_EAGAIN);
    sim_free(&m);
}

/* A third host takes B's address and claims it again and again while the
 * link loses frames: B, which answers, is never replaced. */
static void test_claims_with_loss(void)
{
    for (uint64_t seed = 1; seed <= 20; seed++) {
        static struct sim m;
        sim_init(&m, seed * 131);
        int a = sim_node(&m), b = sim_node(&m), c = sim_node(&m);
        sim_attach(&m, a, 0, A, 24, 1500);
        sim_attach(&m, b, 0, B, 24, 1500);
        struct net_sock *k = net_sock_open(m.node[a].s, NET_SOCK_UDP);
        struct net_addr to = net_addr4(B);
        CHECK(net_sock_send(m.node[a].s, k, "hello", 5, &to, 7, m.now) == NET_OK);
        sim_run(&m, 100);
        uint8_t mac[6], want[6] = { 2, 0, 0, 0, (uint8_t)b, 2 };
        CHECK(net_arp_state(m.node[a].s, 2, B, mac) == NET_ARP_REACHABLE && !memcmp(mac, want, 6));
        sim_attach(&m, c, 0, B, 24, 1500);                          /* the claimant */
        m.link[0].loss = 100;
        m.link[0].delay_ms = 2;
        for (int i = 0; i < 100; i++) {
            net_if_set_up(m.node[c].s, 2, 0, m.now);
            net_if_set_up(m.node[c].s, 2, 1, m.now);                /* announces B as its own */
            net_sock_send(m.node[a].s, k, "x", 1, &to, 7, m.now);
            sim_run(&m, 4000);
            int st = net_arp_state(m.node[a].s, 2, B, mac);
            CHECK(st > NET_ARP_INCOMPLETE && !memcmp(mac, want, 6));
            if (check_failures)
                break;
        }
        CHECK(rig_conflicts(m.node[a].s) > 10);
        sim_free(&m);
        if (check_failures) {
            fprintf(stderr, "claims with loss, seed %llu\n", (unsigned long long)seed);
            return;
        }
    }
}

/* One capture with everything the core can put on a wire. */
static void capture(const char *path)
{
    static struct sim m;
    static uint8_t big[5000];
    char buf[64];
    struct net_msg msg;
    sim_init(&m, 11);
    CHECK(sim_pcap(&m, path) == 0);
    int a = sim_node(&m), b = sim_node(&m);
    sim_attach(&m, a, 0, A, 24, 1500);
    sim_attach(&m, b, 0, B, 24, 1500);
    struct net_stack *sa = m.node[a].s;
    struct net_sock *u = net_sock_open(sa, NET_SOCK_UDP), *p = net_sock_open(sa, NET_SOCK_ECHO);
    struct net_sock *srv = net_sock_open(m.node[b].s, NET_SOCK_UDP);
    CHECK(net_sock_bind(m.node[b].s, srv, NULL, 7777) == NET_OK);
    struct net_addr to = net_addr4(B), nobody = net_addr4(IPA(10, 0, 0, 99)), all = net_addr4(IPA(10, 0, 0, 255));
    for (size_t n = 0; n < 40; n++) {       /* every small and odd length */
        CHECK(net_sock_send(sa, u, big, n, &to, 7777, m.now) == NET_OK);
        sim_run(&m, 5);
    }
    CHECK(net_sock_send(sa, p, "ping-c2o", 8, &to, 1, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_send(sa, u, "closed", 6, &to, 9999, m.now) == NET_OK);
    sim_run(&m, 10);
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (uint8_t)i;
    CHECK(net_sock_send(sa, u, big, sizeof(big), &to, 7777, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_send(sa, p, big, 2001, &to, 2, m.now) == NET_OK);
    sim_run(&m, 10);
    CHECK(net_sock_set(sa, u, NET_OPT_BROADCAST, 1) == NET_OK);
    CHECK(net_sock_send(sa, u, "all", 3, &all, 7777, m.now) == NET_OK);
    CHECK(net_sock_send(sa, u, "nobody", 6, &nobody, 7, m.now) == NET_OK);
    sim_run(&m, 5000);
    /* A fragment whose brothers are lost: "time exceeded". */
    uint8_t f[1600];
    static uint8_t part[1000];
    b_udp(part, A, B, 4000, 7777, part + 8, 992);        /* what the quote shows */
    w16(part + 4, 2000);
    size_t n = b_frame_ip(f, A, B, 17, part, 1000, 4321, 0x2000);
    memcpy(f, (uint8_t[]){ 2, 0, 0, 0, 1, 2 }, 6);
    memcpy(f + 6, (uint8_t[]){ 2, 0, 0, 0, 0, 2 }, 6);
    struct pbuf *pb = pb_alloc(net_pool(m.node[b].s), 0, (uint32_t)n, 0);
    memcpy(pb->data, f, n);
    net_input(m.node[b].s, 2, pb, m.now);
    sim_run(&m, 40000);
    CHECK(net_sock_recv(m.node[b].s, srv, buf, sizeof(buf), &msg) >= 0);
    sim_free(&m);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        capture(argv[1]);
        CHECK_DONE("test_netsim (capture)");
    }
    test_impairments();
    test_repeatable();
    test_three();
    test_claims_with_loss();
    CHECK(sim_failed() == 0);
    CHECK_DONE("test_netsim");
}
