/* What the network core's host tests share: an environment that counts
 * every allocation, a stack with one Ethernet interface that keeps what it
 * sends, and builders for frames. Our own code. */
#ifndef C2O_NET_TEST_H
#define C2O_NET_TEST_H
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "net.h"

struct tenv {
    struct net_env env;
    long blocks;                /* allocations not yet freed */
    size_t bytes;
    int fail_after;             /* -1: never; else allocations that still succeed */
    int fail_for;               /* then so many fail, and all is well again; 0: they fail for ever */
    uint64_t rng;               /* 0: random bytes are all zero */
    int locked;
    const uint64_t *us;         /* TCP's clock, for the tests that build it ... */
    uint64_t us_off;            /* ... and how far it is ahead, which chooses sequence numbers */
};

/* Where the memory comes from: a test may put the kernel's heap here. */
static void *(*t_raw_alloc)(size_t) = malloc;
static void (*t_raw_free)(void *) = free;

static void *t_alloc(void *ctx, size_t n)
{
    struct tenv *e = ctx;
    if (e->fail_after == 0) {
        if (e->fail_for && !--e->fail_for)
            e->fail_after = -1;
        return NULL;
    }
    if (e->fail_after > 0)
        e->fail_after--;
    void *p = t_raw_alloc(n);
    if (p) {
        memset(p, 0xa5, n);     /* the core must not rely on zeroed memory */
        e->blocks++;
        e->bytes += n;
    }
    return p;
}
static void t_free(void *ctx, void *p, size_t n)
{
    struct tenv *e = ctx;
    e->blocks--;
    e->bytes -= n;
    t_raw_free(p);
}
static inline uint64_t t_next(uint64_t *s)      /* splitmix64 */
{
    uint64_t z = (*s += 0x9e3779b97f4a7c15u);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9u;
    z = (z ^ z >> 27) * 0x94d049bb133111ebu;
    return z ^ z >> 31;
}
static void t_random(void *ctx, void *buf, size_t n)
{
    struct tenv *e = ctx;
    uint8_t *p = buf;
    for (size_t i = 0; i < n; i++)
        p[i] = e->rng ? (uint8_t)t_next(&e->rng) : 0;
}
/* Taken once and given back, or the test stops there. */
static void t_lock(void *ctx)
{
    struct tenv *e = ctx;
    if (e->locked++) {
        fprintf(stderr, "the stack's lock was taken twice\n");
        abort();
    }
}
static void t_unlock(void *ctx)
{
    struct tenv *e = ctx;
    if (--e->locked) {
        fprintf(stderr, "the stack's lock was given back twice\n");
        abort();
    }
}
static inline void tenv_init(struct tenv *e)
{
    memset(e, 0, sizeof(*e));
    e->fail_after = -1;
    e->env = (struct net_env){ .ctx = e, .alloc = t_alloc, .free = t_free, .random = t_random,
                              .lock = t_lock, .unlock = t_unlock };
}

/* ---- the rig ---- */
#define IPA(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define OUR IPA(10, 0, 0, 1)
#define PEER IPA(10, 0, 0, 2)
static const uint8_t MAC_OUR[6] = { 2, 0, 0, 0, 0, 1 };
static const uint8_t MAC_PEER[6] = { 2, 0, 0, 0, 0, 2 };
static const uint8_t MAC_EVIL[6] = { 2, 0, 0, 0, 0, 0x66 };
static const uint8_t MAC_ALL[6] = { 255, 255, 255, 255, 255, 255 };

#define TX_KEEP 512
static size_t (*rig_size)(void *, size_t);     /* what an allocation costs, for the stacks rig_bare makes */
static const struct net_config *rig_cfg;      /* and their limits; NULL: the defaults */
static uint32_t rig_ifflags;          /* for the interfaces rig_bare makes from now on */
struct rig {
    struct tenv e;
    struct net_stack *s;
    int ifi;
    struct { uint8_t f[1600]; uint32_t len; } tx[TX_KEEP];
    int ntx;                    /* frames sent since rig_clear */
    uint64_t now;
};

static int rig_xmit(void *ctx, struct pbuf *b)
{
    struct rig *r = ctx;
    if (r->ntx < TX_KEEP && b->len <= sizeof(r->tx[0].f)) {
        memcpy(r->tx[r->ntx].f, b->data, b->len);
        r->tx[r->ntx].len = b->len;
    }
    r->ntx++;
    pb_free(b);
    return 0;
}
static inline void rig_clear(struct rig *r) { r->ntx = 0; }

/* An interface that is up, without an address. */
static inline void rig_bare(struct rig *r, unsigned mtu)
{
    memset(r, 0, sizeof(*r));
    tenv_init(&r->e);
    r->e.env.size = rig_size;
    r->now = 1000;
    r->s = net_new(&r->e.env, rig_cfg);
    CHECK(r->s != NULL);
    struct net_ifconf c = { .mtu = (uint16_t)mtu, .flags = rig_ifflags, .ctx = r, .xmit = rig_xmit };
    memcpy(c.mac, MAC_OUR, 6);
    r->ifi = net_if_add(r->s, &c);
    CHECK(r->ifi == 2);
    CHECK(net_if_set_up(r->s, r->ifi, 1, r->now) == NET_OK);
}
/* ... with 10.0.0.1/24. */
static inline void rig_init(struct rig *r)
{
    rig_bare(r, 1500);
    CHECK(net_addr_add(r->s, r->ifi, OUR, 24, r->now) == NET_OK);
    rig_clear(r);
}
static inline void rig_done(struct rig *r)
{
    net_free(r->s);
    CHECK(r->e.blocks == 0);
    CHECK(r->e.bytes == 0);
}
static inline void rig_in(struct rig *r, const void *f, size_t n)
{
    struct pbuf *b = pb_alloc(net_pool(r->s), 0, (uint32_t)n, 0);
    CHECK(b != NULL);
    if (!b)
        return;
    memcpy(b->data, f, n);
    net_input(r->s, r->ifi, b, r->now);
}
static inline struct net_stats rig_stats(struct rig *r)
{
    struct net_stats st;
    net_stats_get(r->s, &st);
    return st;
}

#ifdef C2O_NET_TCP
#include "net_tcp.h"
/* A handle for tests that are not about owners. */
static inline struct net_tcp *t_open(struct net_stack *s, uint64_t now)
{
    struct net_tcp *c;
    net_tcp_open(s, NET_TCP_NO_OWNER, &c, now);
    return c;
}
#endif

/* ---- hex and builders ---- */
static inline size_t unhex(const char *h, uint8_t *out)
{
    size_t n = 0;
    for (; h[0] && h[1]; h += 2) {
        unsigned v;
        sscanf(h, "%2x", &v);
        out[n++] = (uint8_t)v;
    }
    return n;
}
static inline void w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void w32(uint8_t *p, uint32_t v) { w16(p, v >> 16); w16(p + 2, v & 0xffff); }
static inline unsigned r16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static inline uint32_t r32(const uint8_t *p) { return (uint32_t)r16(p) << 16 | r16(p + 2); }

/* The tests' own checksum (not the core's). */
static inline uint16_t t_cksum(const uint8_t *p, size_t n, uint32_t sum)
{
    for (size_t i = 0; i < n; i++)
        sum += (i & 1) ? p[i] : (uint32_t)p[i] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

static inline size_t b_eth(uint8_t *f, const uint8_t *dst, const uint8_t *src, unsigned type)
{
    memcpy(f, dst, 6);
    memcpy(f + 6, src, 6);
    w16(f + 12, type);
    return 14;
}
static inline size_t b_arp(uint8_t *f, const uint8_t *edst, unsigned op, const uint8_t *sha, uint32_t spa,
                           const uint8_t *tha, uint32_t tpa)
{
    b_eth(f, edst, sha, 0x0806);
    uint8_t *a = f + 14;
    w16(a, 1);
    w16(a + 2, 0x0800);
    a[4] = 6;
    a[5] = 4;
    w16(a + 6, op);
    memcpy(a + 8, sha, 6);
    w32(a + 14, spa);
    memcpy(a + 18, tha, 6);
    w32(a + 24, tpa);
    memset(f + 42, 0, 18);
    return 60;
}
/* An IPv4 header (no options) around payload already at ip + 20. */
static inline void b_ip_fix(uint8_t *ip)
{
    w16(ip + 10, 0);
    w16(ip + 10, t_cksum(ip, (size_t)(ip[0] & 15) * 4, 0));
}
static inline size_t b_ip(uint8_t *ip, uint32_t src, uint32_t dst, unsigned proto, const void *pl, size_t n,
                          unsigned id, unsigned frag)
{
    if (n)
        memmove(ip + 20, pl, n);
    ip[0] = 0x45;
    ip[1] = 0;
    w16(ip + 2, (unsigned)(20 + n));
    w16(ip + 4, id);
    w16(ip + 6, frag);
    ip[8] = 64;
    ip[9] = (uint8_t)proto;
    w32(ip + 12, src);
    w32(ip + 16, dst);
    b_ip_fix(ip);
    return 20 + n;
}
static inline size_t b_udp(uint8_t *u, uint32_t src, uint32_t dst, unsigned sp, unsigned dp, const void *d, size_t n)
{
    if (n)
        memmove(u + 8, d, n);
    w16(u, sp);
    w16(u + 2, dp);
    w16(u + 4, (unsigned)(8 + n));
    w16(u + 6, 0);
    uint16_t c = t_cksum(u, 8 + n, (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + 17 + (uint32_t)(8 + n));
    w16(u + 6, c ? c : 0xffff);
    return 8 + n;
}
static inline size_t b_icmp(uint8_t *m, unsigned type, unsigned code, uint32_t rest, const void *d, size_t n)
{
    if (n)
        memmove(m + 8, d, n);
    m[0] = (uint8_t)type;
    m[1] = (uint8_t)code;
    w16(m + 2, 0);
    w32(m + 4, rest);
    w16(m + 2, t_cksum(m, 8 + n, 0));
    return 8 + n;
}
/* A whole frame from the peer to us carrying an IP datagram. */
static inline size_t b_frame_ip(uint8_t *f, uint32_t src, uint32_t dst, unsigned proto, const void *pl, size_t n,
                                unsigned id, unsigned frag)
{
    uint8_t tmp[1600];
    memcpy(tmp, pl, n);
    b_eth(f, MAC_OUR, MAC_PEER, 0x0800);
    size_t len = 14 + b_ip(f + 14, src, dst, proto, tmp, n, id, frag);
    while (len < 60)
        f[len++] = 0;
    return len;
}
static inline size_t b_frame_udp(uint8_t *f, uint32_t src, uint32_t dst, unsigned sp, unsigned dp,
                                 const void *d, size_t n)
{
    uint8_t u[1500];
    return b_frame_ip(f, src, dst, 17, u, b_udp(u, src, dst, sp, dp, d, n), 77, 0);
}
/* The peer answers our ARP question, so that the entry is reachable. */
static inline void rig_peer(struct rig *r, uint32_t ip, const uint8_t *mac)
{
    uint8_t f[60];
    struct net_sock *k = net_sock_open(r->s, NET_SOCK_UDP);
    struct net_addr to = net_addr4(ip);
    CHECK(net_sock_send(r->s, k, "x", 1, &to, 9, r->now) == NET_OK);
    rig_in(r, f, b_arp(f, MAC_OUR, 2, mac, ip, MAC_OUR, OUR));
    CHECK(net_arp_state(r->s, r->ifi, ip, NULL) == NET_ARP_REACHABLE);
    net_sock_close(r->s, k);
    rig_clear(r);
}
static inline struct net_sock *rig_udp(struct rig *r, unsigned port)
{
    struct net_sock *k = net_sock_open(r->s, NET_SOCK_UDP);
    CHECK(k != NULL);
    CHECK(net_sock_bind(r->s, k, NULL, (uint16_t)port) == NET_OK);
    return k;
}
#endif
