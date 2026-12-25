/* TCP in the network core (milestone N2a, decision 036, docs/modules/net.md):
 * the interface of the kernel's stream sockets (kernel/net/stream.c, decision
 * 037). Pure code like the rest of the core: memory, lock, time and random
 * bytes come from net_env, nothing here waits.
 *
 * Handles and lifetime are those of net.h's sockets: whoever calls a
 * net_tcp_* function holds its own reference across the call, and
 * net_tcp_close comes last: also from a get to its put, during which the
 * lock is not held, and for a call that another thread is still in. What close leaves to do (send the rest, FIN,
 * TIME-WAIT) the core does by itself, within bounds.
 *
 * Waiting: every call returns at once. NET_EAGAIN means "wait until
 * net_tcp_events shows the bit"; the notify function is called, with the
 * stack's lock held, whenever a bit may have come up, and may only wake.
 *
 * Written from RFC 9293, 7323, 6298, 2018, 2883, 8985, 9438, 9406, 9937,
 * 5681, 5961, 6582, 6928, 3168, 1191, 4821, 5927, 4987, 6056 and 6191.
 * Our own code. */
#ifndef C2O_NET_TCP_H
#define C2O_NET_TCP_H
#include "net.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    NET_EINPROGRESS = -18, NET_EALREADY = -19, NET_EISCONN = -20, NET_ENOTCONN = -21,
    NET_ECONNRESET = -22, NET_ETIMEDOUT = -23, NET_EPIPE = -24, NET_EDQUOT = -25,
};

/* ---- Limits ---- */
#define NET_TCP_DEFAULT     (4u * 1024 * 1024)  /* TCP's bytes of the pool, on top of net_config.pool_limit */
#define NET_TCP_MIN         (128u * 1024)       /* below this there is no TCP */
#define NET_TCP_CONNS       1024    /* full control blocks, whatever the memory */
#define NET_TCP_BUF_MAX     (254u * 4064)       /* one direction's buffer: 1008 KiB */
#define NET_TCP_BUF_MIN     4064u
#define NET_TCP_BACKLOG_MAX 128
#define NET_TCP_SEGS        1024    /* segments on their way, per connection */
#define NET_TCP_RANGES      61      /* separate pieces waiting behind a gap, per connection */
#define NET_TCP_MSS_MAX     16128   /* what fits, with all headers, in four pages of the heap */
#define NET_TCP_MSS_MIN     64      /* a smaller offer counts as this */
#define NET_TCP_BURST       32      /* segments one event sends; the rest a millisecond later */
#define NET_TCP_IW          10      /* RFC 6928: segments, at most 14600 bytes */
#define NET_TCP_MSL_MS      30000   /* TIME-WAIT lasts twice this */
#define NET_TCP_RTO_INIT_MS 1000    /* RFC 6298 2.1 */
#define NET_TCP_RTO_MIN_MS  1000    /* 2.4 */
#define NET_TCP_RTO_MAX_MS  60000   /* 2.5 */
#define NET_TCP_RTO_SYN_MS  3000    /* 5.7 */
#define NET_TCP_DELACK_MS   40
#define NET_TCP_PEER_DELACK_US 200000   /* RFC 8985's max_ack_delay: what we allow others */
#define NET_TCP_USER_MS     300000  /* RFC 9293 3.9.1.1: the default user timeout, 5 minutes */
#define NET_TCP_ORPHAN_MS   120000  /* a closed connection without progress for so long is given up */
#define NET_TCP_ORPHAN_LIFE_MS 300000   /* and in any case after so long (the default user timeout) ... */
#define NET_TCP_ORPHAN_RATE 61440   /* ... unless so many bytes were acknowledged in each minute, the last included */
#define NET_TCP_OWNERS      64      /* different owners that have blocks at one time */
#define NET_TCP_FIN2_MS     60000   /* a closed one waits so long for the peer's FIN */
#define NET_TCP_SYNACKS     5       /* times a SYN-ACK is sent again */
#define NET_TCP_IDLE_S      7200    /* RFC 9293 MUST-28 */
#define NET_TCP_INTVL_S     75
#define NET_TCP_KEEP_PROBES 9
#define NET_TCP_CHALLENGES  10      /* RFC 5961 7: so many per connection in 5 s */
#define NET_TCP_PMTU_MIN    552     /* a claimed path MTU below this ends DF instead */

enum { NET_TCP_CLOSED = 0, NET_TCP_LISTEN, NET_TCP_SYN_SENT, NET_TCP_SYN_RCVD, NET_TCP_ESTABLISHED,
       NET_TCP_FIN_WAIT_1, NET_TCP_FIN_WAIT_2, NET_TCP_CLOSE_WAIT, NET_TCP_CLOSING, NET_TCP_LAST_ACK,
       NET_TCP_TIME_WAIT };

struct net_tcp;                     /* a connection or a listener */

/* Whose memory and places something takes: a number the caller chooses (the
 * kernel: the user who made it). Connections that a listener accepts are its
 * owner's, and so is what close leaves behind, TIME-WAIT included. Each owner
 * has limits (net_config; 0: 3/8 of all full blocks, 3/8 of all small ones,
 * half of TCP's bytes). At a limit its own make room: closed connections
 * that have delivered all, then TIME-WAITs, then closed ones with text still
 * to deliver, the oldest first; if that is not enough nothing ends and the
 * call fails. Nobody else's are touched for an owner's limit.
 * What strangers do costs only the owner they connect to: a handshake ends
 * nothing (without a small block it goes on as a cookie; an owner's get half
 * of its small blocks and 3/8 of all handshakes at most), and a finished one
 * can take the place of closed connections of the listener's owner only, or
 * stays half open.
 * NET_TCP_NO_OWNER is counted, too, but has no limits of its own. */
#define NET_TCP_NO_OWNER 0xffffffffu
struct net_tcp_owner {
    uint32_t conns, conn_max;       /* full blocks: open, listening, or closed and not done */
    uint32_t closed;                /* of those, the ones no program holds any more */
    uint32_t handshakes, time_waits, small_max;     /* small blocks, counted together */
    size_t bytes;                   /* of the pool */
    size_t charged, byte_max;       /* what the limit counts: each full block with its two minimums, used or not */
};
void net_tcp_owner_get(struct net_stack *s, uint32_t owner, struct net_tcp_owner *out);     /* all 0 but the limits: has nothing */

/* NET_OK and a handle in *out; NET_EDQUOT: the owner's limit; NET_ENOSPC: no
 * block for anybody, or too many owners; NET_ENOMEM: the pool. When all blocks
 * are taken a program of this machine may take the place of any owner's
 * closed connection: the oldest that has delivered all, else the oldest. The
 * table of TIME-WAITs is everybody's, too: when it is full the oldest goes,
 * the owner's own if it has one. */
int net_tcp_open(struct net_stack *s, uint32_t owner, struct net_tcp **out, uint64_t now);
/* The same, and the blocks that net_config.tcp_reserve keeps back may be used,
 * too (the kernel: for administrators). The owner's limits hold as ever, and
 * connections from outside never get one of those. */
int net_tcp_open_reserved(struct net_stack *s, uint32_t owner, struct net_tcp **out, uint64_t now);
/* The last call. A connection sends what is queued and then FIN; if there is
 * unread data, or more arrives, the peer gets a RST (RFC 9293 SHLD-3). A
 * listener resets whoever still waits to be accepted. */
void net_tcp_close(struct net_stack *s, struct net_tcp *t, uint64_t now);
/* RST at once, everything queued is forgotten. The handle stays, closed. A
 * listener stops listening: whoever waits in accept is woken and told
 * NET_EINVAL. */
void net_tcp_abort(struct net_stack *s, struct net_tcp *t, uint64_t now);
void net_tcp_notify(struct net_stack *s, struct net_tcp *t, void (*ready)(void *), void *ctx);

/* One handle per address and port may bind or listen. Accepted connections
 * and TIME-WAIT do not count: a server can start again at once. */
int net_tcp_bind(struct net_stack *s, struct net_tcp *t, const struct net_addr *a, uint16_t port);
int net_tcp_listen(struct net_stack *s, struct net_tcp *t, int backlog);
/* NET_OK and a new handle, or NET_EAGAIN. */
int net_tcp_accept(struct net_stack *s, struct net_tcp *t, struct net_tcp **out);
/* What accept gave, back to the head of t's queue: the caller found no place
 * for it. It is no handle any more; if it or the listener has ended
 * meanwhile, it is gone. */
void net_tcp_unaccept(struct net_stack *s, struct net_tcp *t, struct net_tcp *c, uint64_t now);
/* NET_EINPROGRESS: NET_TCP_OUT comes up when it is connected, or NET_TCP_ERR.
 * A further call gives NET_EALREADY, NET_EISCONN or the error. A handle is
 * for one connection: once that has failed or ended, NET_EINVAL. */
int net_tcp_connect(struct net_stack *s, struct net_tcp *t, const struct net_addr *a, uint16_t port, uint64_t now);

/* Bytes taken, perhaps fewer than n. NET_EAGAIN: the buffer is full; the
 * peer's acknowledgements will bring NET_TCP_OUT. NET_ENOMEM: the pool has
 * nothing and nothing of ours is on its way, so no event will come: try
 * again later. more: do not send a last short segment yet, unless the buffer
 * is full: then there is nothing to wait for. */
long net_tcp_send(struct net_stack *s, struct net_tcp *t, const void *buf, size_t n, int more, uint64_t now);
/* Bytes; 0: the peer has finished (or n is 0); NET_EAGAIN; or an error. */
long net_tcp_recv(struct net_stack *s, struct net_tcp *t, void *buf, size_t n, int peek, uint64_t now);

/* The same without holding the lock while a program's memory is copied:
 * get gives up to nv pieces of the buffer (the sum is returned, or an error
 * as above), the caller copies, put says how many bytes were used (0 is
 * fine) and must follow. The pieces stay valid until put, whatever happens
 * to the connection meanwhile; the handle must stay open that long, so the
 * caller keeps its reference from get to put.
 * One get at a time for each direction. A second one gets NET_EALREADY, and
 * no event comes when the first is done: a kernel with several readers (or
 * writers) of one connection makes them take turns with a lock of its own
 * for each direction, held from get to put and never while waiting for an
 * event. peek counts as a get.
 * send_put returns how many of the n bytes it took over: none if the
 * connection ended, or its sending was shut, since the get.
 * later: the caller has sent some already and will tell that first. An error
 * is then returned but stays, for the next call to tell. */
struct net_span { uint8_t *p; uint32_t n; };
long net_tcp_send_get(struct net_stack *s, struct net_tcp *t, size_t n, struct net_span *v, int nv, int later);
uint32_t net_tcp_send_put(struct net_stack *s, struct net_tcp *t, uint32_t n, int more, uint64_t now);
long net_tcp_recv_get(struct net_stack *s, struct net_tcp *t, size_t n, struct net_span *v, int nv);
void net_tcp_recv_put(struct net_stack *s, struct net_tcp *t, uint32_t n, uint64_t now);

enum { NET_TCP_SHUT_RD = 1, NET_TCP_SHUT_WR = 2 };
/* WR: FIN after what is queued. RD: what is unread or still comes is
 * acknowledged and thrown away. */
int net_tcp_shutdown(struct net_stack *s, struct net_tcp *t, int how, uint64_t now);

/* Level triggered. IN: recv or accept has something to say (data, the end,
 * an error). OUT: send does, and what it takes is set aside; it can only
 * fail with NET_ENOMEM, with nothing queued. HUP: both directions are over.
 * ERR: an error waits for recv, send, connect or net_tcp_error. A handle that
 * was never connected shows IN, OUT and HUP: all calls fail at once. */
enum { NET_TCP_IN = 1, NET_TCP_OUT = 2, NET_TCP_HUP = 4, NET_TCP_ERR = 8 };
unsigned net_tcp_events(struct net_stack *s, struct net_tcp *t);
int net_tcp_error(struct net_stack *s, struct net_tcp *t);      /* NET_OK or the error, which is then cleared */

enum { NET_TCP_NODELAY = 1, NET_TCP_KEEPALIVE, NET_TCP_KEEPIDLE, NET_TCP_KEEPINTVL, NET_TCP_KEEPCNT,
       NET_TCP_USER_TIMEOUT,        /* ms without an answer; 0: never give up */
       NET_TCP_SNDBUF, NET_TCP_RCVBUF, NET_TCP_TTL, NET_TCP_IFINDEX,
       NET_TCP_ECN };               /* ask for ECN when connecting (off); a peer that asks always gets it */
int net_tcp_set(struct net_stack *s, struct net_tcp *t, int opt, uint32_t value, uint64_t now);
int net_tcp_get(struct net_stack *s, struct net_tcp *t, int opt, uint32_t *value);

struct net_tcp_info {
    struct net_addr laddr, raddr;
    uint16_t lport, rport;
    uint8_t state, ifindex;
    uint8_t retries;                /* of the oldest segment; from 3 on the path is in trouble (RFC 9293 R1) */
    int error;                      /* waits to be told (net_tcp_error), which this does not do */
    int soft_error;                 /* the last thing ICMP or the route table said, 0: nothing */
    uint32_t mss, cwnd, ssthresh, srtt_us, rto_ms, snd_wnd, rcv_wnd;
    uint32_t unsent, unacked, unread;       /* bytes */
    uint32_t mem;                   /* bytes of the pool, the control block included */
    uint32_t accept_waiting;        /* a listener's */
    uint8_t sack, timestamps, ecn, recovering;
};
void net_tcp_info(struct net_stack *s, struct net_tcp *t, struct net_tcp_info *out);

#define NET_TCP_STATS(X) \
    X(rx) X(rx_bad) X(rx_bad_checksum) X(tx) X(tx_rst) X(rx_rst) X(no_port) \
    X(connects) X(accepts) X(resets) X(timeouts) X(syn_dropped) X(syn_expired) X(cookies_sent) X(cookies_ok) \
    X(accept_full) X(challenge) X(challenge_limited) X(paws) X(out_of_window) X(bad_ack) X(no_timestamp) \
    X(retransmits) X(rto) X(tlp) X(fast_recovery) X(dsack_rx) X(reneged) X(renege) X(ecn_reduced) \
    X(probes) X(keepalives) X(ooo_dropped) X(rx_no_memory) X(tx_no_memory) X(pmtu_lower) X(icmp_ignored) \
    X(tw_evicted) X(tw_reused) X(orphans_evicted)
struct net_tcp_stats {
#define X(n) uint64_t n;
    NET_TCP_STATS(X)
#undef X
};
void net_tcp_stats_get(struct net_stack *s, struct net_tcp_stats *out);
struct net_tcp_usage {
    uint32_t conns, conn_max;       /* full control blocks */
    uint32_t syns, syn_max, time_waits, time_wait_max;      /* small ones */
    size_t bytes, max;              /* of the pool, for TCP; frames on their way are extra */
    size_t shared, shared_max;      /* of it, what buffers take beyond each connection's own minimum */
};
void net_tcp_usage_get(struct net_stack *s, struct net_tcp_usage *out);
/* Ends all that no program holds any more: closed connections (RST) and
 * TIME-WAITs. For the end of a machine, and for tests that count. */
void net_tcp_drop_closed(struct net_stack *s, uint64_t now);
#ifdef __cplusplus
}
#endif
#endif
