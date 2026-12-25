/* Shared by TCP's files (N2a, decision 036); nobody else includes it, but
 * the host tests look inside with it. Every function here runs with the
 * stack's lock held. Our own code. */
#ifndef C2O_NET_TCP_INT_H
#define C2O_NET_TCP_INT_H
#include "internal.h"

enum { TH_FIN = 1, TH_SYN = 2, TH_RST = 4, TH_PSH = 8, TH_ACK = 16, TH_URG = 32, TH_ECE = 64, TH_CWR = 128 };
#define TCP_HLEN 20
#define TCP_CHUNK 4064u             /* a page of the kernel's heap without its header */
#define TCP_SEG0 16u                /* the smallest ring of segment records */

/* Sequence numbers and timestamps compare modulo 2^32 (RFC 9293 3.4). */
static inline int before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static inline int after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
static inline uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }
static inline uint32_t max32(uint32_t a, uint32_t b) { return a > b ? a : b; }

/* Bytes at positions 0, 1, 2 ... kept in chunks of a page. A chunk exists
 * once something was written into it, so data behind a gap can lie in its
 * final place. One chunk needs no directory. */
struct tbuf {
    union { uint8_t *one; uint8_t **dir; } u;
    uint16_t cap;                   /* entries of dir, a power of two; 0: u.one */
    uint16_t head;                  /* entry of the first chunk */
    uint16_t off;                   /* of position 0 in it */
    uint16_t chunks;                /* that exist */
};

/* A segment on its way: from the end of the one before it (or SND.UNA) to end.
 * A FIN has a record of its own, also when it travels with text: SACK speaks
 * about the text only. */
struct tseg {
    uint32_t end;
    uint32_t ts;                    /* when it was last sent, us */
    uint16_t tsval;                 /* the low half of the timestamp it carried */
    uint8_t flags, pad;
};
enum { SEG_SACKED = 1, SEG_LOST = 2, SEG_RETX = 4, SEG_FIN = 8, SEG_PROBE = 16 };

/* Pieces received behind a gap, in order, not touching each other. */
struct tooo {
    uint32_t n;
    uint32_t recent[3];             /* where the last ones to change lie, newest first (RFC 2018 4) */
    struct { uint32_t a, b; } r[NET_TCP_RANGES];
    uint32_t pad[2];
};

/* Congestion control: CUBIC, HyStart++ and PRR. No pointers and no
 * connection in it, so that tests can drive it by itself. Bytes and ms. */
#define CC_INF 0x7fffffffu
struct tcp_cc {
    uint32_t cwnd, ssthresh;
    uint32_t cwnd_prior, wmax, k_ms, w_est;
    uint64_t est_rem, inc_rem;      /* what w_est and cwnd have not been given yet, fractions */
    uint32_t epoch, last;           /* ms */
    uint32_t prr_delivered, prr_out, prr_fs;
    /* HyStart++, the first slow start only */
    uint32_t hy_end;                /* the round ends when this is acknowledged */
    uint32_t hy_last, hy_cur, hy_base;      /* us; UINT32_MAX: none */
    uint8_t hy_n, hy_css;           /* samples; rounds of conservative slow start left, 0: not in it */
    uint8_t in_epoch;
};
void cc_init(struct tcp_cc *c, uint32_t mss, uint32_t iw, uint32_t nxt);
/* acked bytes of new data arrived; limited: the window was what held us back. */
void cc_ack(struct tcp_cc *c, uint32_t mss, uint32_t acked, uint32_t srtt_us, uint32_t now, int limited);
void cc_rtt(struct tcp_cc *c, uint32_t rtt_us, uint32_t una, uint32_t nxt);     /* one sample, for HyStart++ */
void cc_reduce(struct tcp_cc *c, uint32_t mss, uint32_t flight);    /* a congestion event: ssthresh and what CUBIC remembers */
void cc_timeout(struct tcp_cc *c, uint32_t mss, uint32_t flight, int again);
void cc_ece(struct tcp_cc *c, uint32_t mss, uint32_t flight);
void cc_recovery(struct tcp_cc *c, uint32_t recover_fs);
void cc_prr(struct tcp_cc *c, uint32_t mss, uint32_t delivered, uint32_t inflight, int safe);
void cc_recovered(struct tcp_cc *c);
uint32_t cc_cbrt(uint64_t v);
uint32_t cc_cubic(const struct tcp_cc *c, uint32_t mss, uint32_t t_ms);

/* What the table of connections holds: a full block, or a small one for a
 * handshake or for the end of a connection. */
enum { EP_FULL = 1, EP_SYN, EP_FIN2, EP_TW };
struct tcp_ep {
    struct tcp_ep *hnext;
    uint32_t laddr, raddr;
    uint16_t lport, rport;
    uint8_t kind, owner;            /* owner: a place in tcp_stack.owner */
    uint8_t ifindex, ttl;
    uint8_t ch_n;                   /* challenges sent since ch_at */
    uint32_t ch_at;                 /* ms */
};

struct tcp_mini {
    struct tcp_ep ep;
    struct tcp_mini *next, *prev;
    struct net_tcp *listener;       /* EP_SYN */
    uint64_t deadline;
    uint32_t iss, snd_nxt, rcv_nxt, ts_recent, ts_off;
    uint32_t wnd;                   /* what we offered (EP_SYN), or what the peer may still send into */
    uint16_t mss;
    uint8_t snd_shift, rcv_shift, tries;
    uint8_t flags;                  /* C_TS, C_SACK, C_WS, C_ECN */
};

enum { C_TS = 1, C_SACK = 2, C_WS = 4, C_ECN = 8,       /* agreed in the handshake */
       C_AGAIN = 16 };          /* a small block's: the SYN-ACK went more than once */
enum {                                                  /* the rest of what a connection knows as bits */
    F_NODELAY = 1, F_KEEP = 1 << 1, F_ORPHAN = 1 << 2,
    F_FIN = 1 << 4,         /* the program is done writing */
    F_FIN_SENT = 1 << 5, F_RD_SHUT = 1 << 6,
    F_EOF = 1 << 7,         /* the peer's FIN is in */
    F_ACK_NOW = 1 << 8, F_ACK_SOON = 1 << 9,
    F_ECE = 1 << 10,        /* echo congestion until the peer's CWR */
    F_CWR = 1 << 11,        /* tell the peer that we slowed down */
    F_CWND_FULL = 1 << 12,  /* the congestion window held us back since the last ACK */
    F_REORDER = 1 << 13,    /* RACK.reordering_seen */
    F_RACK = 1 << 14,       /* rack_* is about something still outstanding */
    F_TLP_RETX = 1 << 15, F_TLP = 1 << 16,
    F_RTT_NEW = 1 << 17,    /* a sample since the last probe */
    F_RTT = 1 << 18,        /* srtt is valid */
    F_DSACK = 1 << 19, F_TX_HELD = 1 << 20, F_RX_HELD = 1 << 21,
    F_NODF = 1 << 22, F_MORE = 1 << 23, F_WANT_ECN = 1 << 24, F_ACCEPTED = 1 << 25,
    F_SYN_RETX = 1 << 26, F_OUT_WAIT = 1 << 27, F_HOLD = 1 << 28, F_DSACK_ROUND = 1 << 30,
    F_WOUND = (int)(1u << 31),      /* the last wait of a full block has begun */
};
enum { CA_OPEN = 0, CA_RECOVERY, CA_LOSS };
enum { T_NONE = 0, T_RTO, T_PTO, T_REO, T_PERSIST, T_AGAIN };

struct net_tcp {
    struct tcp_ep ep;
    struct net_tcp *all_next;
    void (*ready)(void *);
    void *ready_ctx;
    struct net_tcp *listener;       /* while it waits to be accepted */
    struct net_tcp *aq_next;        /* there; a listener's: the next listener */
    struct tseg *segs;
    struct tooo *ooo;
    struct tbuf tx, rx;
    uint32_t used[2];               /* bytes of the pool: buffers for receiving, for sending */
    uint32_t flags;
    uint8_t state, opts, ca, tkind;
    uint8_t snd_shift, rcv_shift;
    int8_t error, soft_error;
    uint8_t retries, backoff, dupacks, ack_segs, keepcnt, probes;
    uint8_t reo_mult, reo_persist;
    uint16_t seg_cap, seg_head, seg_n, sacked_n;
    uint16_t peer_mss, mss, pmtu, maxsent, maxacked, icmp_mtu;
    uint32_t sndbuf, rcvbuf;
    uint32_t tx_len, rx_len;        /* bytes from SND.UNA on; bytes in order and unread */
    uint32_t iss, una, nxt, wnd, wl1, wl2, max_wnd;
    uint32_t rcv_nxt, rcv_adv;      /* the furthest edge ever offered (RFC 7323 2.4) */
    uint32_t ack_sent, ts_recent, ts_off, ts_at;    /* ts_at: s */
    uint32_t dsack_a, dsack_b;      /* what to report */
    uint32_t dsack_seen;            /* the end of the last one reported to us */
    uint32_t sacked, lost, fack, recover, cwr_seq, icmp_seq;
    uint32_t rack_ts, rack_end, rack_rtt, min_cur, min_prev, min_at, dsack_round, episode;
    uint32_t tlp_end, srtt, rttvar, rto, rtt_seq, rto_una;
    uint32_t pmtu_at;               /* s */
    uint32_t user_ms, keepidle_s, keepintvl_s;
    uint32_t syn_us;                /* when the first SYN left */
    uint32_t closed_at, mark;       /* ms; SND.UNA a minute ago: an orphan's */
    uint32_t last_tx, last_rx, stall;       /* ms, modulo 2^32: only differences count */
    uint64_t t_at, rto_at, t_ack, t_misc;   /* ms; NET_NEVER */
    union {
        struct tcp_cc cc;
        struct { struct net_tcp *head, *tail; uint32_t n, syns, backlog; uint64_t cookies_until; } l;
    } x;
};
_Static_assert(sizeof(struct net_tcp) <= 512, "a full block must fit the heap's 512-byte class");
_Static_assert(sizeof(struct tcp_mini) <= 128, "a small block must fit the heap's 128-byte class");
_Static_assert(sizeof(struct tooo) <= 512, "the list of pieces must fit the heap's 512-byte class");
_Static_assert(sizeof(struct tseg) == 12, "a record is 12 bytes");

/* A segment as it came in. */
struct tcp_in {
    uint32_t src, dst;
    uint16_t sport, dport;
    uint32_t seq, ack, wnd;         /* wnd as in the header, not scaled */
    const uint8_t *data;
    uint32_t len;
    uint8_t flags, ifindex, ce;
    uint8_t opts;                   /* C_TS, C_SACK, C_WS as present */
    uint8_t wscale, nsack;
    uint16_t mss;                   /* 0: not given */
    uint32_t tsval, tsecr;
    struct { uint32_t a, b; } sack[4];
};

/* tcp.c */
void tcp_init(struct net_stack *s, size_t limit, const struct net_config *cfg);
void tcp_free_all(struct net_stack *s);
void tcp_tick(struct net_stack *s, uint64_t now);
static inline void tcp_due(struct net_stack *s, uint64_t at) { if (at < s->tcp.next) s->tcp.next = at; }
uint32_t tcp_usec(const struct net_stack *s, uint64_t now);
struct tcp_ep *tcp_find(struct net_stack *s, uint32_t laddr, uint16_t lport, uint32_t raddr, uint16_t rport);
void tcp_hash(struct net_stack *s, struct tcp_ep *e);
void tcp_unhash(struct net_stack *s, struct tcp_ep *e);
uint32_t tcp_isn(struct net_stack *s, const struct tcp_ep *e, uint64_t now);
uint32_t tcp_ts_off(struct net_stack *s, const struct tcp_ep *e);
/* A full block for the owner at that place, or why not. It may take the place
 * of a closed connection of that owner; when all blocks are taken also of
 * somebody else's, but not for a connection that comes from outside. */
enum { OPEN_USUAL = 0, OPEN_OUTSIDE, OPEN_RESERVED };   /* RESERVED: may use the blocks kept back */
int tcp_new(struct net_stack *s, uint8_t owner, int how, struct net_tcp **out, uint64_t now);
void tcp_charge(struct net_stack *s, uint8_t owner, size_t n);      /* bytes taken ... */
void tcp_credit(struct net_stack *s, uint8_t owner, size_t n);      /* ... and given back */
size_t tcp_own_left(const struct net_stack *s, uint8_t owner);      /* shared bytes it may still take */
void tcp_wake(struct net_tcp *c);
/* The connection is over: err for the program, 0 when it ended well. c may
 * be gone afterwards. */
void tcp_done(struct net_stack *s, struct net_tcp *c, int err);
void tcp_free(struct net_stack *s, struct net_tcp *c);
void tcp_wind_down(struct net_stack *s, struct net_tcp *c, uint64_t now);   /* c may be gone afterwards */
int tcp_writable(struct net_stack *s, struct net_tcp *c);
void tcp_out_event(struct net_stack *s, struct net_tcp *c);     /* tells a waiting writer, if there is room now */
struct tcp_mini *tcp_mini_new(struct net_stack *s, int kind, uint8_t owner);
void tcp_mini_add(struct net_stack *s, struct tcp_mini *m);
void tcp_mini_free(struct net_stack *s, struct tcp_mini *m);
void tcp_mini_restart(struct net_stack *s, struct tcp_mini *m, uint64_t now);
int tcp_challenge_ok(struct net_stack *s, struct tcp_ep *e, uint64_t now);
/* An ICMP error that came in, ip[0..len) being what it quotes; a segment of
 * ours that never left (no neighbour). */
void tcp_icmp(struct net_stack *s, const uint8_t *ip, size_t len, const struct net_sock_err *e,
              uint32_t arrived, int ifindex, uint64_t now);
void tcp_unsent(struct net_stack *s, uint32_t src, uint32_t dst, const uint8_t *t, const struct net_sock_err *e);
struct net_tcp *tcp_listener(struct net_stack *s, uint32_t laddr, uint16_t lport, int ifindex);

/* tcp_buf.c */
enum { RX = 0, TX = 1 };
void *tcp_take(struct net_stack *s, struct net_tcp *c, int dir, size_t n);
void tcp_give(struct net_stack *s, struct net_tcp *c, int dir, void *m, size_t n);
size_t tcp_min(const struct net_stack *s, int dir);
size_t tcp_beyond(const struct net_stack *s, int dir, size_t used);     /* what counts as shared of so many bytes */
uint32_t tb_write(struct net_stack *s, struct net_tcp *c, int dir, uint32_t at, const uint8_t *p, uint32_t n);
void tb_copy(const struct tbuf *b, uint32_t at, uint8_t *to, uint32_t n);
uint32_t tb_span(const struct tbuf *b, uint32_t at, uint8_t **p);   /* bytes in one piece from at on, 0: nothing there */
int tb_need(struct net_stack *s, struct net_tcp *c, int dir, uint32_t at);      /* the chunk at holds; 0: none */
void tb_drop(struct net_stack *s, struct net_tcp *c, int dir, uint32_t n);
void tb_cut(struct net_stack *s, struct net_tcp *c, int dir, uint32_t len);     /* frees chunks past len bytes */
uint32_t tcp_rx_space(const struct net_stack *s, const struct net_tcp *c);  /* bytes that could be taken from RCV.NXT on */
uint32_t tcp_tx_space(const struct net_stack *s, const struct net_tcp *c);  /* ... behind what is queued */

/* tcp_in.c */
void tcp_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now);  /* takes b */

/* tcp_out.c */
void tcp_output(struct net_stack *s, struct net_tcp *c, uint64_t now);
void tcp_send_ack(struct net_stack *s, struct net_tcp *c, uint64_t now);
void tcp_send_syn(struct net_stack *s, struct net_tcp *c, uint64_t now);
void tcp_send_rst(struct net_stack *s, struct net_tcp *c, uint64_t now);
void tcp_send_keepalive(struct net_stack *s, struct net_tcp *c, uint64_t now);
/* What does not belong to a full block. */
void tcp_reply_rst(struct net_stack *s, const struct tcp_in *g, uint64_t now);
void tcp_mini_ack(struct net_stack *s, struct tcp_mini *m, uint64_t now);
void tcp_mini_synack(struct net_stack *s, struct tcp_mini *m, uint32_t tsval, uint64_t now);
uint32_t tcp_window(struct net_stack *s, struct net_tcp *c);    /* the edge we may offer now, never before rcv_adv */
uint8_t tcp_shift(uint32_t rcvbuf);
uint16_t tcp_offer_mss(struct net_stack *s, const struct tcp_ep *e);
int tcp_set_mss(struct net_stack *s, struct net_tcp *c);        /* the interface to the peer, 0: no way */

/* tcp_rec.c: segments on their way, SACK, RACK-TLP, timers */
struct tcp_ackinfo {
    uint32_t acked;                 /* SND.UNA moved so far */
    uint32_t delivered;             /* bytes this ACK says arrived, however */
    uint32_t newly_sacked;
    uint32_t rtt;                   /* us */
    uint8_t has_rtt, dsack, lost_again;
    uint32_t newly_lost;
};
struct tseg *tcp_seg(const struct net_tcp *c, uint32_t i);
uint32_t tcp_seg_start(const struct net_tcp *c, uint32_t i);
int tcp_seg_room(struct net_stack *s, struct net_tcp *c);
void tcp_seg_add(struct net_tcp *c, uint32_t end, uint8_t flags, uint32_t us, uint32_t tsval);
void tcp_seg_free(struct net_stack *s, struct net_tcp *c);
void tcp_tx_idle(struct net_stack *s, struct net_tcp *c);
uint32_t tcp_inflight(const struct net_tcp *c);
void tcp_ack(struct net_stack *s, struct net_tcp *c, const struct tcp_in *g, int dupack, uint64_t now);
void tcp_rtt(struct net_tcp *c, uint32_t us, uint64_t now);
uint32_t tcp_min_rtt(const struct net_tcp *c);
uint64_t tcp_rto_ms(const struct net_tcp *c);
void tcp_arm(struct net_tcp *c, struct net_stack *s, uint64_t now, int fresh);
void tcp_timer(struct net_stack *s, struct net_tcp *c, uint64_t now);       /* t_at has come; c may be gone afterwards */
int tcp_resend(struct net_stack *s, struct net_tcp *c, uint32_t i, uint64_t now);
int tcp_send_new(struct net_stack *s, struct net_tcp *c, uint64_t now);     /* one segment, whatever cwnd says; 1: sent */
void tcp_probe(struct net_stack *s, struct net_tcp *c, uint64_t now);       /* against a closed or silly window */
void tcp_lower_pmtu(struct net_stack *s, struct net_tcp *c, uint32_t mtu, uint64_t now);
#endif
