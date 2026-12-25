/* Shared by the files of the network core; nobody else includes it.
 * Every function here runs with the stack's lock held. Our own code. */
#ifndef C2O_NET_INTERNAL_H
#define C2O_NET_INTERNAL_H
#include "net.h"
#include "net_tcp.h"

/* The kernel has these in kernel/lib/string.c; the host in libc. */
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);

#define ETH_HLEN     14
#define ETH_MIN      60         /* without the FCS */
#define ETH_IPV4     0x0800
#define ETH_ARP      0x0806
#define IP_HLEN      20
#define IP_ICMP      1
#define IP_TCP       6
#define IP_UDP       17
#define IP_DF        0x4000
#define IP_MF        0x2000
#define IP_OFFMASK   0x1fff
#define UDP_HLEN     8
#define ICMP_HLEN    8
#define ICMP_QUOTE   548        /* so that an error is at most 576 bytes (RFC 1812 4.3.2.3) */
#define IP_BCAST     0xffffffffu
#define IP_ALL_HOSTS 0xe0000001u    /* 224.0.0.1 */

static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }
static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)(v >> 16)); put16(p + 2, (uint16_t)v); }

static inline int ip_is_loop(uint32_t a) { return a >> 24 == 127; }
static inline int ip_is_multicast(uint32_t a) { return a >> 28 == 0xe; }
/* One host's address: not "this network", multicast or reserved/broadcast. */
static inline int ip_is_host(uint32_t a) { return a >> 24 != 0 && a >> 28 < 0xe; }
static inline uint32_t ip_mask(unsigned prefix) { return prefix ? 0xffffffffu << (32 - prefix) : 0; }

struct netif {
    int used, up;
    int loopback;
    uint8_t mac[6];
    uint32_t mtu, flags;
    void *ctx;
    int (*xmit)(void *ctx, struct pbuf *frame);
    struct { uint32_t addr; uint8_t prefix, used; } addr[NET_MAX_ADDR];
};

struct arp_entry {
    uint8_t state;              /* NET_ARP_*; NONE: free */
    uint8_t ifindex, tries;
    uint8_t stranger;           /* made by a reply to somebody we did not address */
    uint8_t mac[6];
    uint32_t ip;
    uint64_t expire, used_at;
    struct pbuf *pend;          /* datagrams, oldest first, linked by next */
    uint32_t npend, pend_bytes;
    /* Somebody claimed another hardware address: rounds of questions, the
     * present one until poll_until (0: no attempt runs). */
    uint64_t poll_until, poll_next;
    uint8_t poll_rounds, poll_asked, poll_sent;     /* counted, begun, this one left */
    uint8_t heard_new, heard_more;
    uint8_t poll_mac[6];
};

struct reass {
    uint8_t used, dead, proto, ifindex, l2bcast;
    uint8_t ecn;                /* which ECN codepoints its fragments had, a bit for each */
    uint16_t id;
    uint32_t src, dst;
    uint64_t deadline;
    uint64_t born;              /* order of arrival: many may share a millisecond */
    uint32_t total;             /* payload length, 0 until the last fragment came */
    uint32_t have, nfrags, bytes;
    struct pbuf *list;          /* whole IP packets, by offset, linked by next */
    struct pbuf *stores;        /* what most of them lie in, the one with room first */
};

struct bucket { uint64_t mtok, last; };     /* token bucket, in thousandths */

struct rtent { struct net_route r; uint8_t used, connected; };

struct net_sock {
    struct net_sock *next;
    uint8_t type, connected, broadcast, ttl, ifindex, has_err;
    uint8_t bound_addr;         /* laddr came from bind, not from connect */
    uint16_t lport, rport;      /* lport 0: not bound */
    uint32_t laddr, raddr;
    struct pbuf *rq_head, *rq_tail;
    uint32_t rq_n, rq_bytes;
    struct net_sock_err error;
    void (*ready)(void *);
    void *ready_ctx;
};

#define TCP_HASH 256
struct tcp_ep;
struct tcp_mini;
/* Blocks name their owner by its place here; a place without blocks is free. */
struct tcp_owner {
    uint32_t id;
    uint32_t conns, closed, syns, tws;
    size_t bytes;                       /* that count against the pool */
    size_t shared;                      /* of them, what buffers take beyond the minimums */
};
struct tcp_stack {
    size_t max;                         /* bytes of the pool */
    size_t used;                        /* control blocks, small blocks and buffers */
    size_t shared, shared_max;          /* what buffers take beyond the minimum each connection has for itself */
    uint32_t conns, conn_max;           /* full blocks, each with its minimums set aside */
    uint32_t reserve;                   /* of them, for net_tcp_open_reserved only */
    uint32_t syns, syn_max, tws, tw_max;
    struct tcp_ep *hash[TCP_HASH];
    struct net_tcp *all, *listeners;
    struct tcp_owner owner[NET_TCP_OWNERS];
    uint32_t own_conns, own_small, own_syns;    /* limits of each */
    size_t own_bytes;
    size_t unit, small;                 /* what a full block with its minimums and a small one count */
    struct tcp_mini *syn_head, *syn_tail, *tw_head, *tw_tail;       /* oldest first */
    uint64_t next;                      /* nothing is due before this */
    uint8_t key[16];
    uint16_t port_next[16];             /* RFC 6056 3.3.4 */
    struct net_tcp_stats st;
};

struct net_stack {
    struct net_env env;
    struct net_pool pool;
    struct netif ifs[NET_MAX_IF];       /* index = ifindex - 1 */
    struct rtent routes[NET_MAX_ROUTE];
    struct arp_entry arp[NET_ARP_ENTRIES];
    uint32_t arp_pend_bytes, arp_pend_strangers;
    struct reass reass[NET_REASS_MAX];
    uint32_t reass_bytes;
    uint64_t reass_born;
    struct pbuf *loop_head, *loop_tail;
    uint32_t loop_n;
    struct net_sock *socks;
    uint32_t nsocks, sock_max;
    size_t rq_bytes;                    /* in all their queues */
    size_t rq_min;                      /* of each queue, these bytes are its own ... */
    size_t rq_room, rq_shared;          /* ... and the rest is shared: how much there is, how much is used */
    uint32_t arp_max, reass_max;        /* bytes */
    size_t keep;                        /* what programs send leaves so much of the pool free, see net_keep */
    struct bucket err_bucket, echo_bucket;
    struct bucket err_dest[NET_ERR_DESTS];      /* by a keyed hash of the destination */
    uint8_t id_key[16];
    uint16_t id_next[64];               /* RFC 7739 5.3: counters with random starts */
    struct net_stats st;
    struct tcp_stack tcp;
};

/* What IPv4 input knows about a datagram it hands up. */
struct ip4_info {
    uint32_t src, dst;
    uint32_t hlen;
    uint8_t proto, ttl, ifindex;
    uint8_t l2bcast;            /* came in a link-layer broadcast or multicast */
    uint8_t bcast;              /* dst is a broadcast or multicast address */
    uint8_t unconfigured;       /* the interface has no address: bound sockets only */
    uint8_t ecn;                /* the header's last two bits (RFC 3168 5) */
};

/* How a datagram will leave. */
struct ip4_path {
    uint32_t src, nexthop;
    int ifindex;
    int bcast;
    int stranger;               /* a reply to somebody who wrote to us */
    uint8_t ecn;
    uint8_t df;                 /* routers must not cut it (RFC 1191) */
};

/* stack.c */
struct netif *net_ifc(struct net_stack *s, int ifindex);
int net_is_local(struct net_stack *s, uint32_t a);      /* one of ours, on an interface that is up */
int net_if_has(const struct netif *n, uint32_t a);
int net_is_dbcast(const struct netif *n, uint32_t a);   /* a subnet's broadcast address */
int net_bucket_take(struct bucket *b, uint64_t now, uint32_t rate, uint32_t burst, uint32_t cost);

/* pbuf.c: memory of the pool that is no packet buffer, counted the same way. */
void *pb_raw_take(struct net_pool *p, size_t n, size_t keep);
void pb_raw_give(struct net_pool *p, void *m, size_t n);
size_t pb_raw_cost(const struct net_pool *p, size_t n);

/* What stays free of the pool when programs send: an eighth of what is not
 * TCP's part, and all that TCP has not taken of its own. So neither can take
 * what the other was promised. (Also without the lock: a moment's figure.) */
static inline size_t net_keep(const struct net_stack *s)
{
    return s->keep + (s->tcp.max - __atomic_load_n(&s->tcp.used, __ATOMIC_RELAXED));
}

/* siphash.c */
uint64_t net_siphash(const uint8_t key[16], const void *p, size_t n);
void net_lock(struct net_stack *s);
void net_unlock(struct net_stack *s);
void net_finish(struct net_stack *s, uint64_t now);     /* drains the loopback */

/* ether.c */
int eth_send(struct net_stack *s, int ifindex, const uint8_t dst[6], uint16_t type, struct pbuf *b);
void eth_send_chain(struct net_stack *s, int ifindex, const uint8_t dst[6], uint16_t type, struct pbuf *b);

/* arp.c */
void arp_seen(struct net_stack *s, int ifindex, const uint8_t mac[6], uint64_t now);
void arp_input(struct net_stack *s, int ifindex, struct pbuf *b, uint64_t now);
/* Takes b, a whole datagram with its IP header. NET_ENOMEM: it had to be cut
 * at once and there was no room for that. */
int arp_output(struct net_stack *s, int ifindex, uint32_t nexthop, struct pbuf *b, int stranger, uint64_t now);
void arp_announce(struct net_stack *s, int ifindex, uint32_t addr);
void arp_tick(struct net_stack *s, uint64_t now);
void arp_flush(struct net_stack *s, int ifindex);
uint64_t arp_deadline(struct net_stack *s);

/* route.c */
int route_find(struct net_stack *s, uint32_t dst, int ifindex, struct net_route *out);
int route_connected_add(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix);
void route_addr_removed(struct net_stack *s, int ifindex);

/* ipv4.c */
int ip4_path(struct net_stack *s, uint32_t dst, int bound_if, uint32_t bound_src, struct ip4_path *p);
/* b holds the transport message and has NET_HEADROOM; it is taken. */
int ip4_send(struct net_stack *s, struct pbuf *b, const struct ip4_path *p, uint32_t dst,
             uint8_t proto, uint8_t ttl, uint64_t now);
/* b, a whole datagram of ours with its header, as the interface takes it now:
 * b itself, or a chain of fragments (b stays the caller's), or NULL. */
struct pbuf *ip4_cut(struct net_stack *s, int ifindex, struct pbuf *b);
void ip4_input(struct net_stack *s, int ifindex, struct pbuf *b, int l2bcast, uint64_t now);
/* Room for the headers and padding. data: a program's, which leaves the
 * pool's reserve alone. */
struct pbuf *net_txbuf(struct net_stack *s, uint32_t len, int data);

/* reass.c: takes a fragment (a whole IP packet); the whole datagram, or NULL. */
struct pbuf *reass_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now);
void reass_tick(struct net_stack *s, uint64_t now);
void reass_flush(struct net_stack *s, int ifindex);
uint64_t reass_deadline(struct net_stack *s);

/* icmp.c: b is the datagram with its IP header; neither function takes it. */
void icmp_input(struct net_stack *s, const struct pbuf *b, const struct ip4_info *in, uint64_t now);
void icmp_send_error(struct net_stack *s, const struct pbuf *b, const struct ip4_info *in,
                     uint8_t type, uint8_t code, uint64_t now);

/* udp.c */
void udp_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now);  /* takes b */
/* A datagram of ours failed. ifindex is where it left from; arrived is the
 * address an ICMP error quoting it came to, or 0 when we never sent it. */
void sock_fail(struct net_stack *s, const uint8_t *ip, size_t len, const struct net_sock_err *e,
               uint32_t arrived, int ifindex);
void sock_deliver(struct net_stack *s, struct net_sock *k, struct pbuf *b);    /* takes b */
void sock_close_all(struct net_stack *s);
#endif
