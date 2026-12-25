/* The network core (milestone N0, decision 031, docs/modules/net.md):
 * packet buffers, Ethernet II, ARP, IPv4, ICMP, UDP, routes, interfaces
 * and loopback, as pure code. Nothing here calls the kernel: memory, the
 * lock and random bytes come from net_env, time is passed in as
 * milliseconds that never go back, frames leave through each interface's
 * xmit. There are no globals, so two stacks can run in one program.
 *
 * Sockets and lifetime: the lock does not keep a socket alive. Whoever calls
 * a net_sock_* function holds its own reference to the socket across the
 * call, and net_sock_close comes last, after every other call on that socket
 * has returned. The same for net_free and every call on the stack.
 *
 * Rules for the host: env's alloc and free must be safe from any thread
 * that frees a pbuf; a frame handed to net_input is one buffer (no frag
 * chain); every pbuf from net_pool is freed before net_free.
 *
 * Addresses and ports are numbers in host order (10.0.0.1 is 0x0a000001).
 * Written from the RFCs (826, 791, 792, 768, 1071, 1122, 1624, 1812, 5227,
 * 5722, 6056, 6633, 7739, 8200 4.5), IEEE 802.3's frame layout and the
 * SipHash paper. Our own
 * code. */
#ifndef C2O_NET_H
#define C2O_NET_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Errors (negative). N1 maps them to system call codes. */
enum {
    NET_OK = 0, NET_EINVAL = -1, NET_ENOMEM = -2, NET_EAGAIN = -3, NET_EMSGSIZE = -4,
    NET_ENETUNREACH = -5, NET_EHOSTUNREACH = -6, NET_EADDRINUSE = -7, NET_EADDRNOTAVAIL = -8,
    NET_ECONNREFUSED = -9, NET_EACCES = -10, NET_ENODEV = -11, NET_ENOSPC = -12,
    NET_EDESTADDRREQ = -13, NET_ENETDOWN = -14, NET_EEXIST = -15, NET_ENOENT = -16, NET_EPROTO = -17,
};

#define NET_NEVER UINT64_MAX

/* What the core needs from its host. alloc may return NULL. lock and unlock
 * may be NULL (single threaded). */
struct net_env {
    void *ctx;
    void *(*alloc)(void *ctx, size_t n);
    void (*free)(void *ctx, void *p, size_t n);
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void (*random)(void *ctx, void *buf, size_t n);
    /* The memory an alloc(n) really costs the host, with what its allocator
     * rounds up or can't use for others. The pool's limit counts these
     * bytes, not the ones asked for. NULL: n. */
    size_t (*size)(void *ctx, size_t n);
    /* Microseconds, from the clock the ms of every call come from. TCP
     * measures round trips with it (RFC 8985 4 wants finer than a quarter of
     * the shortest). NULL: ms * 1000. */
    uint64_t (*usec)(void *ctx);
};

/* ---- Packet buffers ----
 * A pbuf is a view [data, data+len) of a reference-counted store. Rules:
 * pull and trim only move the view and are always allowed; push and put
 * change the store and are refused while it is shared; pb_clone shares the
 * store (both views are then read-only), pb_copy makes a private one.
 * Every byte of a new store is zero. */
struct net_pool {
    const struct net_env *env;
    size_t limit;               /* bytes */
    size_t used;                /* bytes charged (atomic) */
    uint32_t live;              /* pbufs not yet freed (atomic) */
    uint32_t failed;            /* refused allocations (atomic) */
};
struct pb_store;
struct pbuf {
    struct pbuf *next;          /* queue linkage, owned by whoever holds the pbuf */
    struct pbuf *frag;          /* more frames of the same datagram */
    uint8_t *data;
    uint32_t len;
    struct pb_store *store;
    /* Where a queued datagram came from. */
    uint32_t from;
    uint16_t from_port;
    uint8_t ifindex, ttl;
    uint8_t stranger;           /* waiting for ARP: a reply to somebody we did not address */
};
#define PB_MAX 0x11000u         /* largest store */

void pb_pool_init(struct net_pool *p, const struct net_env *env, size_t limit);
struct pbuf *pb_alloc(struct net_pool *p, uint32_t headroom, uint32_t len, uint32_t tailroom);
struct pbuf *pb_clone(struct pbuf *b);
struct pbuf *pb_copy(struct net_pool *p, const struct pbuf *b, uint32_t headroom);
/* The same, but only if keep bytes of the pool stay free after it: what
 * programs send leaves room for what arrives. */
struct pbuf *pb_alloc_keep(struct net_pool *p, uint32_t headroom, uint32_t len, uint32_t tailroom, size_t keep);
/* Copies n bytes from from behind b's and gives a view of them: many small
 * things in one store, freed one by one. b keeps the room: only b may be
 * carved, never a clone of it, and b is never trimmed: the next piece would
 * then overwrite one that is still in use. NULL: no room in b, or none in
 * the pool. */
struct pbuf *pb_carve(struct pbuf *b, const void *from, uint32_t n);
void pb_free(struct pbuf *b);           /* one pbuf; NULL is fine */
void pb_free_chain(struct pbuf *b);     /* it and its frag chain */
int pb_shared(const struct pbuf *b);
uint32_t pb_headroom(const struct pbuf *b);
uint32_t pb_tailroom(const struct pbuf *b);
size_t pb_charge(const struct pbuf *b); /* bytes it keeps from the pool (net_env.size) */
size_t pb_cost(const struct net_pool *p, uint32_t cap);     /* what a buffer with a store of cap bytes would keep */
size_t pb_view_cost(const struct net_pool *p);              /* one more view of a store (pb_clone, pb_carve) */
uint8_t *pb_push(struct pbuf *b, uint32_t n);   /* grow at the front; NULL if refused */
uint8_t *pb_put(struct pbuf *b, uint32_t n);    /* grow at the end; returns the new bytes */
int pb_pull(struct pbuf *b, uint32_t n);
int pb_trim(struct pbuf *b, uint32_t len);

/* ---- Checksums (RFC 1071, 1624) ----
 * ck_add sums big-endian words; only the last piece of a message may have
 * an odd length. ck_finish folds and inverts: the value to store with its
 * high byte first. A message with a good checksum sums to 0. */
uint32_t ck_add(uint32_t sum, const void *p, size_t n);
uint16_t ck_finish(uint32_t sum);
uint16_t ck_of(const void *p, size_t n);
uint16_t ck_update16(uint16_t ck, uint16_t oldw, uint16_t neww);
uint16_t ck_update32(uint16_t ck, uint32_t oldv, uint32_t newv);
uint32_t ck_pseudo4(uint32_t src, uint32_t dst, uint8_t proto, uint16_t len);

/* ---- Limits ---- */
#define NET_HEADROOM       64
#define NET_MAX_IF         8       /* loopback included */
#define NET_MAX_ADDR       8       /* per interface */
#define NET_MAX_ROUTE      64
#define NET_ARP_ENTRIES    128
#define NET_ARP_STRANGERS  64      /* of those, made by our replies to strangers */
#define NET_ARP_PEND       3       /* datagrams waiting per entry */
/* The byte limits below count what buffers cost (net_env.size): on the
 * kernel's heap a whole page and a little for a full Ethernet frame, 128 KiB
 * for the largest datagram in one piece. It waits for ARP in one piece, so
 * one always fits, whatever the MTU. */
#define NET_ARP_PEND_BYTES (192u * 1024)    /* per entry */
#define NET_ARP_PEND_ALL   (512u * 1024)    /* or NET_POOL_16THS of a small pool */
#define NET_ARP_PEND_STRANGERS (64u * 1024)  /* of that, replies to strangers */
#define NET_ARP_TRIES      3
#define NET_ARP_RETRY_MS   1000
#define NET_ARP_REACH_MS   30000
#define NET_ARP_STALE_MS   600000
#define NET_REASS_MAX      16      /* datagrams being reassembled */
#define NET_REASS_PER_SRC  4
#define NET_REASS_FRAGS    128     /* fragments of one datagram */
#define NET_REASS_BYTES    (512u * 1024)    /* or NET_POOL_16THS of a small pool */
#define NET_REASS_STORE    4040    /* fragments are packed into stores of so many bytes: a page of the kernel's heap,
                                    * with its header and the store's. Larger ones stay as they came */
#define NET_REASS_MS       30000
#define NET_LOOP_MAX       64      /* packets waiting on the loopback */
#define NET_LOOP_BUDGET    256     /* handled per call into the stack */
#define NET_SOCK_MAX       256
#define NET_RQ_PACKETS     64      /* per socket */
#define NET_RQ_BYTES       (400u * 1024)    /* three of the largest datagrams */
/* Every queue may always hold one buffer of this size, however full the
 * others are: a datagram that fills an Ethernet frame, in the roomiest
 * buffer we make for one (a program's, with room for headers and padding). */
#define NET_RQ_MIN         (NET_HEADROOM + 8 + 1472 + 60)
#define NET_POOL_DEFAULT   (4u * 1024 * 1024)
#define NET_POOL_RQ        2       /* all socket queues together: 1/2 of the pool */
#define NET_POOL_MIN_16THS 5       /* of that, for the queues' own minimums: at most 5/16 of the pool; what these
                                    * don't need is shared. Fewer sockets when it isn't enough for all */
#define NET_POOL_16THS     3       /* waiting for ARP: at most 3/16 of the pool; being reassembled: the same */
#define NET_POOL_KEEP      8       /* what programs send leaves 1/8 of the pool free */
#define NET_ERR_RATE       100     /* ICMP error tokens per second, all together */
#define NET_ERR_BURST      100     /* each error costs 1 to 3 of them, at random */
#define NET_ERR_DESTS      128     /* destination slots, by keyed hash */
#define NET_ERR_DEST_RATE  20      /* tokens per second of one slot, 1 to 3 per error */
#define NET_ERR_DEST_BURST 20
#define NET_ECHO_RATE      100     /* echo replies per second */
#define NET_ECHO_BURST     100
#define NET_EPHEMERAL_LO   1024    /* RFC 6056 3.2 */
#define NET_MTU_MIN        68
#define NET_UDP_MAX        65507

/* ---- Stack and interfaces ---- */
struct net_stack;

struct net_config {             /* 0 = the default */
    size_t pool_limit;
    size_t tcp_limit;           /* TCP's part, on top of pool_limit: what the others were promised stays theirs */
    uint32_t tcp_owner_conns, tcp_owner_small;  /* one owner's limits, see net_tcp.h */
    size_t tcp_owner_bytes;
    uint32_t tcp_reserve;       /* 1/n of TCP's full blocks are for net_tcp_open_reserved only; 0: none */
};

#define NET_IF_RPF_LOOSE 1      /* accept a source any route reaches (default: only through this interface) */

struct net_ifconf {
    uint8_t mac[6];
    uint16_t mtu;               /* NET_MTU_MIN..65535 */
    uint32_t flags;
    void *ctx;
    /* Takes the frame. Called with the stack's lock held: must not call
     * back into the stack. Returns 0, or an error (the frame is dropped;
     * xmit still frees it). */
    int (*xmit)(void *ctx, struct pbuf *frame);
};

#define NET_LOOPBACK 1          /* the loopback's ifindex; 0 means "any" */

struct net_stack *net_new(const struct net_env *env, const struct net_config *cfg);
void net_free(struct net_stack *s);
struct net_pool *net_pool(struct net_stack *s);   /* drivers take receive buffers here */

int net_if_add(struct net_stack *s, const struct net_ifconf *c);    /* ifindex (2..) or an error; starts down */
int net_if_set_up(struct net_stack *s, int ifindex, int up, uint64_t now);
/* The cable was out: neighbours, what waits for them and half datagrams are
 * forgotten, the addresses announced again. In one step: nobody finds the
 * interface down meanwhile. One that is off stays off. */
int net_if_renew(struct net_stack *s, int ifindex, uint64_t now);
int net_if_set_mtu(struct net_stack *s, int ifindex, unsigned mtu);
/* prefix 1..32. Adds the connected route and announces the address. */
int net_addr_add(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix, uint64_t now);
int net_addr_del(struct net_stack *s, int ifindex, uint32_t addr);
/* An address, a default route by gateway (0: none), and the interface
 * switched on: all of it, or an error and nothing changed. */
int net_if_setup(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix, uint32_t gateway, uint64_t now);

struct net_if_info {
    uint8_t mac[6];
    uint8_t up, loopback;
    uint32_t mtu;
    int naddr;
    struct { uint32_t addr; uint8_t prefix; } addr[NET_MAX_ADDR];
};
int net_if_info(struct net_stack *s, int ifindex, struct net_if_info *out);

/* ---- Routes: longest prefix, then lowest metric ---- */
struct net_route {
    uint32_t dst, gateway;      /* gateway 0: on link */
    uint8_t prefix;
    uint8_t ifindex;
    uint16_t metric;
};
int net_route_add(struct net_stack *s, const struct net_route *r);
int net_route_del(struct net_stack *s, uint32_t dst, unsigned prefix, int ifindex);
/* ifindex 0: any interface that is up. */
int net_route_lookup(struct net_stack *s, uint32_t dst, int ifindex, struct net_route *out);
/* The nth route in use, for listings: NET_ENOENT past the last. */
int net_route_at(struct net_stack *s, unsigned n, struct net_route *out, int *connected);

/* ---- Input and time ----
 * net_input takes the frame (always). net_tick runs what is due and
 * returns when it next wants to run (NET_NEVER: nothing waits). Call it
 * again after any other call when a sooner time may have appeared. */
void net_input(struct net_stack *s, int ifindex, struct pbuf *frame, uint64_t now);
uint64_t net_tick(struct net_stack *s, uint64_t now);
uint64_t net_next(struct net_stack *s);     /* when net_tick wants to run (0: now), running nothing */

/* ---- Sockets (UDP, and ICMP echo) ----
 * NET_SOCK_ECHO: the "port" bound is the echo identifier; the port given
 * to send and returned by recv is the sequence number. */
enum { NET_SOCK_UDP = 1, NET_SOCK_ECHO = 2 };
enum { NET_AF_INET4 = 4 };      /* IPv6 will be 6 */
struct net_addr {
    uint8_t family;
    union { uint32_t v4; uint8_t v6[16]; } u;
};
struct net_sock;
struct net_msg {
    struct net_addr from;
    uint16_t port;              /* UDP source port, or echo sequence */
    uint8_t ifindex, ttl;
    uint32_t len;               /* full length, even when cut to the buffer */
};
struct net_sock_err {
    int err;                    /* NET_E* */
    struct net_addr dst;        /* where the failed datagram went */
    uint16_t port;
    uint8_t icmp_type, icmp_code;   /* 0, 0 when it is not from ICMP */
    uint16_t mtu;               /* fragmentation needed: the next hop's MTU */
};
enum { NET_OPT_TTL = 1, NET_OPT_BROADCAST = 2, NET_OPT_IFINDEX = 3 };

struct net_sock *net_sock_open(struct net_stack *s, int type);      /* NULL: limit or memory */
unsigned net_sock_max(const struct net_stack *s);   /* how many there can be: NET_SOCK_MAX, fewer with a small pool */
void net_sock_close(struct net_stack *s, struct net_sock *k);
/* ready is called, with the stack's lock held, when something can be read:
 * it may only wake. */
void net_sock_notify(struct net_stack *s, struct net_sock *k, void (*ready)(void *), void *ctx);
/* NET_OPT_IFINDEX: NET_EADDRINUSE when another socket could then match the
 * same datagram (at most one socket ever matches). */
int net_sock_set(struct net_stack *s, struct net_sock *k, int opt, int value);
int net_sock_bind(struct net_stack *s, struct net_sock *k, const struct net_addr *a, uint16_t port);
int net_sock_connect(struct net_stack *s, struct net_sock *k, const struct net_addr *a, uint16_t port);
/* to == NULL: the connected peer (port is then ignored for UDP). */
int net_sock_send(struct net_stack *s, struct net_sock *k, const void *buf, size_t len,
                  const struct net_addr *to, uint16_t port, uint64_t now);
/* Bytes copied, NET_EAGAIN when empty, or, on a connected socket, the
 * pending error (which it clears). */
long net_sock_recv(struct net_stack *s, struct net_sock *k, void *buf, size_t cap, struct net_msg *m);
/* The same two without copying. net_sock_buf: a buffer for len bytes, data
 * points at them; NULL when len is over NET_UDP_MAX or there is no room.
 * net_sock_send_buf takes it, whatever it returns. net_sock_take: NET_OK
 * and the first datagram, the caller's to free, or an error as recv's.
 * later: the caller has results to give before any error (a batch behind
 * its first message). A connected socket's pending error then stays where
 * it is, for the next call or until connect forgets it, and this one does
 * nothing and says NET_EAGAIN. */
struct pbuf *net_sock_buf(struct net_stack *s, uint32_t len);
int net_sock_send_buf(struct net_stack *s, struct net_sock *k, struct pbuf *b, const struct net_addr *to,
                      uint16_t port, int later, uint64_t now);
int net_sock_take(struct net_stack *s, struct net_sock *k, struct pbuf **out, struct net_msg *m, int later);
int net_sock_ready(struct net_stack *s, struct net_sock *k);    /* 1: recv has a datagram or an error */
int net_sock_error(struct net_stack *s, struct net_sock *k, struct net_sock_err *e);   /* 1 and cleared, or 0 */
int net_sock_name(struct net_stack *s, struct net_sock *k, struct net_addr *a, uint16_t *port);
struct net_sock_info {
    struct net_addr laddr, raddr;
    uint16_t lport, rport;
    uint8_t connected, broadcast, ttl, ifindex;
    uint8_t error;              /* the next send or recv will give an error */
};
void net_sock_info(struct net_stack *s, struct net_sock *k, struct net_sock_info *out);

static inline struct net_addr net_addr4(uint32_t v4)
{
    struct net_addr a = { .family = NET_AF_INET4, .u = { .v4 = v4 } };
    return a;
}

/* ---- Looking inside ---- */
enum { NET_ARP_NONE = 0, NET_ARP_INCOMPLETE, NET_ARP_REACHABLE, NET_ARP_STALE, NET_ARP_PROBE };
int net_arp_state(struct net_stack *s, int ifindex, uint32_t ip, uint8_t mac[6]);

#define NET_STATS(X) \
    X(rx_frames) X(rx_bad_frame) X(rx_other_type) X(rx_not_for_us) X(tx_frames) X(tx_failed) \
    X(arp_rx) X(arp_bad) X(arp_conflict) X(arp_protected) X(arp_table_full) X(arp_pend_dropped) X(arp_failed) \
    X(ip_rx) X(ip_bad_header) X(ip_bad_checksum) X(ip_bad_option) X(ip_source_route) X(ip_martian) \
    X(ip_spoofed) X(ip_not_ours) X(ip_unknown_proto) \
    X(frag_rx) X(reass_done) X(reass_bad) X(reass_overlap) X(reass_timeout) X(reass_limit) \
    X(icmp_rx) X(icmp_bad) X(icmp_ignored) X(icmp_echo_replied) X(icmp_errors_sent) X(icmp_errors_rx) \
    X(icmp_rate_limited) \
    X(udp_rx) X(udp_bad) X(udp_bad_checksum) X(udp_no_port) X(rq_full) \
    X(loop_dropped) X(no_memory)
struct net_stats {
#define X(n) uint64_t n;
    NET_STATS(X)
#undef X
};
void net_stats_get(struct net_stack *s, struct net_stats *out);
/* What is held now, for limits and leak checks. */
struct net_usage {
    uint32_t arp_strangers, arp_pending_strangers;
    uint32_t arp_entries, arp_pending_bytes, reass_contexts, reass_bytes, loop_queued, socks;
    size_t pool_used;
    size_t sock_bytes;          /* in all socket queues */
};
void net_usage_get(struct net_stack *s, struct net_usage *out);
#ifdef __cplusplus
}
#endif
#endif
