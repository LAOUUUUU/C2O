/* The buffer pool on the kernel's real heap and page allocator: what the
 * pool's limit counts must be what the pages really lose, and the sizes of
 * net.h must hold with those costs, on the default pool and on a small
 * machine's. Our own code. */
#include "net_test.h"
#include "kmalloc.h"
#include "pmm.h"

#define MiB (1024ull * 1024)
#define SMALL_POOL (1280u * 1024)       /* a machine with 10 MiB (netk.c: 1/8) */
#define LEAST_POOL (1024u * 1024)       /* netk.c: POOL_MIN */

void panic(const char *fmt, ...)
{
    fprintf(stderr, "panic: %s\n", fmt);
    abort();
}

static void *h_alloc(void *ctx, size_t n) { (void)ctx; return kmalloc(n); }
static void h_free(void *ctx, void *p, size_t n) { (void)ctx; (void)n; kfree(p); }
static size_t h_size(void *ctx, size_t n) { (void)ctx; return kmalloc_share(n); }
static void h_random(void *ctx, void *buf, size_t n) { (void)ctx; memset(buf, 7, n); }
static const struct net_env env = { .alloc = h_alloc, .free = h_free, .random = h_random, .size = h_size };

static uint64_t taken(uint64_t before) { return (before - pmm_free_pages()) * PAGE_SIZE; }

/* Many buffers of one size: the charge against the pages gone. */
static void sizes(void)
{
    static struct pbuf *b[1000];
    static const uint32_t caps[] = { 0, 1, 16, 17, 48, 49, 100, 112, 113, 240, 241, 400, 496, 497, 700, 1008, 1009,
                                     1100, 1514, 1604, 2032, 2033, 3000, 4048, 4049, 8000, 8144, 8145, 32752, 32753, 65519,
                                     65600, PB_MAX };
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        struct net_pool p;
        pb_pool_init(&p, &env, 64 * MiB);
        uint64_t before = pmm_free_pages();
        int n = caps[i] > 8000 ? 100 : 1000;
        for (int k = 0; k < n; k++)
            CHECK((b[k] = pb_alloc(&p, 0, caps[i], 0)) != NULL);
        uint64_t real = taken(before);
        CHECK(p.used + 2 * PAGE_SIZE > real);           /* the last page of each of the two sizes */
        CHECK(p.used < real + (uint64_t)n * 32);        /* a page's header and rest, shared out and rounded up */
        CHECK(pb_charge(b[0]) == pb_cost(&p, caps[i]) && p.used == (uint64_t)n * pb_charge(b[0]));
        for (int k = 0; k < n; k++)
            pb_free(b[k]);
        CHECK(p.used == 0 && pmm_free_pages() == before);
    }
}

/* An object's share: as many of them as fill a page pay for it, and no byte
 * more than rounding up needs. */
static void shares(void)
{
    static void *o[600];
    for (size_t n = 16; n <= 2048; n *= 2) {
        uint64_t before = pmm_free_pages();
        size_t k = 0;
        while (taken(before) <= PAGE_SIZE)
            o[k++] = kmalloc(n);
        size_t per = k - 1, one = kmalloc_share(n);
        CHECK(per * one >= PAGE_SIZE && per * (one - 1) < PAGE_SIZE);
        CHECK(kmalloc_share(n / 2 + 1) == one);
        while (k)
            kfree(o[--k]);
    }
    CHECK(kmalloc_share(0) == 0 && kmalloc_share(2049) == PAGE_SIZE && kmalloc_share(4065) == 2 * PAGE_SIZE);
}

/* The limit is one of real bytes, and a refusal costs nothing. */
static void full(void)
{
    static struct pbuf *b[300];
    struct net_pool p;
    int n = 0;
    pb_pool_init(&p, &env, 1 * MiB);
    uint64_t before = pmm_free_pages();
    while (n < 300 && (b[n] = pb_alloc(&p, 0, 1514, 0)))
        n++;
    CHECK(n == (int)(1 * MiB / pb_cost(&p, 1514)));
    CHECK(p.used == (size_t)n * pb_cost(&p, 1514) && p.used <= p.limit);
    CHECK(taken(before) <= p.limit + PAGE_SIZE);
    while (n)
        pb_free(b[--n]);
    /* to the byte: what it costs is enough, a byte less is not */
    p.limit = pb_cost(&p, 1514);
    CHECK((b[0] = pb_alloc(&p, 0, 1514, 0)) != NULL);
    pb_free(b[0]);
    p.limit--;
    CHECK(pb_alloc(&p, 0, 1514, 0) == NULL);
    p.limit = pb_cost(&p, 1514) - sizeof(struct pbuf) - 1;
    CHECK(pb_alloc(&p, 0, 1514, 0) == NULL);
    CHECK(p.used == 0 && pmm_free_pages() == before);
}

struct host { struct net_stack *s; int ifi; };
/* What left: the datagram whose fragments went by, and the frames, held as a
 * busy card would hold them. */
static struct { uint8_t msg[65536]; size_t len; int frames, bad, ended; unsigned mtu; struct pbuf *held; } out;
static int h_xmit(void *ctx, struct pbuf *b)
{
    (void)ctx;
    const uint8_t *ip = b->data + 14;
    if (r16(b->data + 12) == 0x0800) {
        unsigned n = r16(ip + 2) - 20, fo = r16(ip + 6);
        out.bad += n + 20 > out.mtu || (fo & 0x1fff) * 8u != out.len || out.ended || out.len + n > sizeof(out.msg)
                   || (fo & 0x4000) || t_cksum(ip, 20, 0);
        if (!out.bad)
            memcpy(out.msg + out.len, ip + 20, n);
        out.len += n;
        out.ended = !(fo & 0x2000);
        out.frames++;
    }
    b->next = out.held;
    out.held = b;
    return 0;
}
static void sent(unsigned mtu)      /* the card is done with them; from here on it counts anew */
{
    while (out.held) {
        struct pbuf *b = out.held;
        out.held = b->next;
        pb_free(b);
    }
    out.len = 0;
    out.frames = out.bad = out.ended = 0;
    out.mtu = mtu;
}
static struct host host_mtu(size_t limit, unsigned mtu)
{
    struct net_config cfg = { .pool_limit = limit };
    struct host h = { .s = net_new(&env, &cfg) };
    struct net_ifconf c = { .mtu = (uint16_t)mtu, .xmit = h_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    h.ifi = net_if_add(h.s, &c);
    sent(mtu);
    CHECK(net_if_setup(h.s, h.ifi, OUR, 24, 0, 1) == NET_OK);
    sent(mtu);
    return h;
}
static struct host host(size_t limit) { return host_mtu(limit, 1500); }
static struct net_sock *bound(struct host *h, unsigned port)
{
    struct net_sock *k = net_sock_open(h->s, NET_SOCK_UDP);
    CHECK(k != NULL);
    CHECK(!k || net_sock_bind(h->s, k, NULL, (uint16_t)port) == NET_OK);
    return k;
}
/* n bytes for a port from the wire; 0 when the driver had no buffer. */
static int wire(struct host *h, unsigned port, size_t n)
{
    static uint8_t f[1600], d[1500];
    size_t len = b_frame_udp(f, PEER, OUR, 9, port, d, n);
    struct pbuf *b = pb_alloc(net_pool(h->s), 0, (uint32_t)len, 0);
    if (!b)
        return 0;
    memcpy(b->data, f, len);
    net_input(h->s, h->ifi, b, 1);
    return 1;
}

/* Everybody's queue is flooded and nobody reads. */
static void unread(size_t limit, size_t dlen)
{
    static uint8_t buf[2000];
    uint64_t start = pmm_free_pages();
    struct host h = host(limit);
    static struct net_sock *k[NET_SOCK_MAX];
    int max = (int)net_sock_max(h.s), n = max - max / 8;
    CHECK(max >= 64 && max <= NET_SOCK_MAX);
    for (int i = 0; i < n; i++)
        k[i] = bound(&h, 2000u + (unsigned)i);
    uint64_t before = pmm_free_pages();
    for (int round = 0; round < NET_RQ_PACKETS + 4; round++)
        for (int i = 0; i < n; i++)
            CHECK(wire(&h, 2000u + (unsigned)i, dlen));
    struct net_usage u;
    net_usage_get(h.s, &u);
    uint64_t real = taken(before);
    printf("  pool %4zu KiB, %3d unread sockets, %4zu bytes each: %4zu KiB charged, %4llu KiB taken\n", limit / 1024, n,
           dlen, u.sock_bytes / 1024, (unsigned long long)real / 1024);
    CHECK(real <= u.sock_bytes + 4 * PAGE_SIZE);
    CHECK(real <= limit / 2 + 4 * PAGE_SIZE);
    /* Whoever comes now gets a whole datagram, up to the last socket. */
    for (int i = n; i < max; i++)
        k[i] = bound(&h, 2000u + (unsigned)i);
    CHECK(net_sock_open(h.s, NET_SOCK_UDP) == NULL);
    for (int i = n; i < max; i++)
        CHECK(wire(&h, 2000u + (unsigned)i, 1472));
    int got = 0;
    for (int i = n; i < max; i++)
        got += net_sock_recv(h.s, k[i], buf, sizeof(buf), NULL) == 1472;
    CHECK(got == max - n);
    net_usage_get(h.s, &u);
    CHECK(u.sock_bytes <= limit / 2);
    /* and again over the loopback, whose buffers have more room around */
    struct net_addr lo = net_addr4(0x7f000001);
    CHECK(net_sock_send(h.s, k[n], buf, 1472, &lo, (uint16_t)(2000 + n), 1) == NET_OK);
    CHECK(net_sock_recv(h.s, k[n], buf, sizeof(buf), NULL) == 1472);
    for (int i = 0; i < max; i++)
        net_sock_close(h.s, k[i]);
    sent(0);
    net_usage_get(h.s, &u);
    CHECK(!u.sock_bytes && !u.pool_used);
    net_free(h.s);
    CHECK(pmm_free_pages() == start);
}

/* The largest datagram: waiting for an address, put together from the wire,
 * and in a queue. */
static void largest(size_t limit, int queued)
{
    static uint8_t big[NET_UDP_MAX], back[NET_UDP_MAX], f[1600];
    uint64_t start = pmm_free_pages();
    struct host h = host(limit);
    struct net_sock *k = bound(&h, 700);
    struct net_addr to = net_addr4(PEER), lo = net_addr4(0x7f000001);
    struct net_usage u;
    CHECK(net_sock_send(h.s, k, big, sizeof(big), &to, 9, 1) == NET_OK);
    net_usage_get(h.s, &u);
    CHECK(u.arp_pending_bytes > NET_UDP_MAX);
    static uint8_t ip[NET_UDP_MAX + 8];
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (uint8_t)(i * 7);
    size_t n = b_udp(ip, PEER, OUR, 9, 700, big, sizeof(big));
    for (size_t off = 0; off < n; off += 1480) {
        size_t part = n - off < 1480 ? n - off : 1480;
        unsigned frag = (unsigned)(off / 8) | (off + part < n ? 0x2000 : 0);
        size_t len = b_frame_ip(f, PEER, OUR, 17, ip + off, part, 5, frag);
        struct pbuf *b = pb_alloc(net_pool(h.s), 0, (uint32_t)len, 0);
        CHECK(b != NULL);
        if (!b)
            break;
        memcpy(b->data, f, len);
        net_input(h.s, h.ifi, b, 1);
    }
    CHECK(net_sock_recv(h.s, k, back, sizeof(back), NULL) == NET_UDP_MAX && !memcmp(big, back, sizeof(big)));
    int got = 0;
    for (int i = 0; i < queued + 2; i++)
        CHECK(net_sock_send(h.s, k, big, sizeof(big), &lo, 700, 1) == NET_OK);
    while (net_sock_recv(h.s, k, back, sizeof(back), NULL) == NET_UDP_MAX)
        got++;
    CHECK(got == queued);
    net_sock_close(h.s, k);
    sent(0);
    net_free(h.s);
    CHECK(pmm_free_pages() == start);
}

/* The same through an interface of any MTU: it waits for the address of a new
 * neighbour and leaves in fragments that fit, and one in the neighbour's
 * fragments of that size arrives. The price of a frame jumps with its size,
 * so a few MTUs prove nothing about the others (the review's finding: from
 * 900 to 1400 the largest datagram vanished on the way out). */
static void any_mtu(size_t limit, unsigned mtu)
{
    static uint8_t big[NET_UDP_MAX], back[NET_UDP_MAX], ip[NET_UDP_MAX + 8], f[66000];
    uint64_t start = pmm_free_pages();
    struct host h = host_mtu(limit, mtu);
    struct net_sock *k = bound(&h, 700);
    struct net_addr to = net_addr4(PEER);
    struct net_usage u;
    struct net_stats st;
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (uint8_t)(i * 7 + i / 253 + mtu);
    size_t n = b_udp(ip, OUR, PEER, 700, 9, big, sizeof(big));
    uint32_t most = 0;
    int was = check_failures;
    for (int resolved = 0; resolved < 2; resolved++) {
        CHECK(net_sock_send(h.s, k, big, sizeof(big), &to, 9, 1) == NET_OK);
        net_usage_get(h.s, &u);
        CHECK(resolved ? !u.arp_pending_bytes : u.arp_pending_bytes > sizeof(big) && !out.frames);
        if (!resolved) {
            struct pbuf *b = pb_alloc(net_pool(h.s), 0, 60, 0);
            b_arp(b->data, MAC_OUR, 2, MAC_PEER, PEER, MAC_OUR, OUR);
            net_input(h.s, h.ifi, b, 1);
        }
        CHECK(!out.bad && out.ended && out.len == n && !memcmp(out.msg, ip, n));
        sent(mtu);
    }
    n = b_udp(ip, PEER, OUR, 9, 700, big, sizeof(big));
    size_t each = (mtu - 20) & ~7u;
    for (size_t off = 0; off < n; off += each) {
        size_t part = n - off < each ? n - off : each;
        b_eth(f, MAC_OUR, MAC_PEER, 0x0800);
        unsigned frag = (unsigned)(off / 8) | (off + part < n ? 0x2000 : 0);
        size_t len = 14 + b_ip(f + 14, PEER, OUR, 17, ip + off, part, 5, frag);
        struct pbuf *b = pb_alloc(net_pool(h.s), 0, (uint32_t)len, 0);
        CHECK(b != NULL);
        if (!b)
            break;
        memcpy(b->data, f, len);
        net_input(h.s, h.ifi, b, 1);
        net_usage_get(h.s, &u);
        most = u.reass_bytes > most ? u.reass_bytes : most;
    }
    CHECK(net_sock_recv(h.s, k, back, sizeof(back), NULL) == NET_UDP_MAX && !memcmp(big, back, sizeof(big)));
    CHECK(most <= limit * 3 / 16);
    net_stats_get(h.s, &st);
    net_usage_get(h.s, &u);
    CHECK(!st.arp_pend_dropped && !st.reass_limit && !st.no_memory && !u.pool_used);
    if (check_failures != was)
        printf("  that was MTU %u, pool %zu KiB\n", mtu, limit / 1024);
    net_sock_close(h.s, k);
    sent(0);
    net_free(h.s);
    CHECK(pmm_free_pages() == start);
}
static void every_mtu(size_t limit)
{
    for (unsigned mtu = 576; mtu < 1500; mtu += 7)
        any_mtu(limit, mtu);
    for (unsigned mtu = 1500; mtu < 65535; mtu += 1777)
        any_mtu(limit, mtu);
    any_mtu(limit, 65535);
}

/* All that can wait does: every queue is full, unfinished datagrams come from
 * many hosts, ours wait for addresses nobody has. Frames still find room. */
static void everything(size_t limit)
{
    static uint8_t f[1600], big[30000];
    uint64_t start = pmm_free_pages();
    struct host h = host(limit);
    static struct net_sock *k[NET_SOCK_MAX];
    int n = (int)net_sock_max(h.s);
    for (int i = 0; i < n; i++)
        k[i] = bound(&h, 2000u + (unsigned)i);
    for (int round = 0; round < 40; round++)
        for (int i = 0; i < n; i++)
            CHECK(wire(&h, 2000u + (unsigned)i, 1472));
    for (unsigned i = 0; i < 30; i++) {
        struct net_addr to = net_addr4(IPA(10, 0, 0, 100) + i);
        net_sock_send(h.s, k[0], big, sizeof(big), &to, 9, 1);
    }
    for (unsigned i = 0; i < 40u * 20; i++) {
        size_t len = b_frame_ip(f, IPA(10, 0, 0, 50) + i / 40, OUR, 17, big, 1480, 5, (i % 40) * 185 | 0x2000);
        struct pbuf *b = pb_alloc(net_pool(h.s), 0, (uint32_t)len, 0);
        CHECK(b != NULL);
        if (!b)
            break;
        memcpy(b->data, f, len);
        net_input(h.s, h.ifi, b, 1);
    }
    struct net_usage u;
    net_usage_get(h.s, &u);
    CHECK(u.sock_bytes > limit * 7 / 16 && u.arp_pending_bytes > limit / 16 && u.reass_bytes > limit / 16);
    CHECK(u.arp_pending_bytes <= limit * 3 / 16 && u.reass_bytes <= limit * 3 / 16);
    CHECK(u.pool_used <= limit * 7 / 8);
    CHECK(wire(&h, 9, 1472));
    for (int i = 0; i < n; i++)
        net_sock_close(h.s, k[i]);
    sent(0);
    net_free(h.s);
    CHECK(pmm_free_pages() == start);
}

int main(void)
{
    uint8_t *arena = aligned_alloc(4 * MiB, 64 * MiB);
    struct mem_range ram = { (uint64_t)(uintptr_t)arena, 64 * MiB };
    CHECK(pmm_init(&ram, 1, 0, 0, 0, ~0ull) == 0);
    shares();
    sizes();
    full();
    static const size_t lens[] = { 18, 200, 800, 1000, 1472 };
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        unread(NET_POOL_DEFAULT, lens[i]);
        unread(SMALL_POOL, lens[i]);
        unread(LEAST_POOL, lens[i]);
    }
    everything(NET_POOL_DEFAULT);
    everything(SMALL_POOL);
    everything(LEAST_POOL);
    largest(NET_POOL_DEFAULT, 3);
    largest(SMALL_POOL, 1);
    largest(LEAST_POOL, 1);
    every_mtu(NET_POOL_DEFAULT);
    every_mtu(SMALL_POOL);
    every_mtu(LEAST_POOL);
    free(arena);
    CHECK_DONE("test_net_heap");
}
