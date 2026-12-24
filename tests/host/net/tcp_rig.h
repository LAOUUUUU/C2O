/* A stack with TCP and a scripted peer: the test builds every segment the
 * stack gets and reads every segment it sends. The peer's side has no code
 * in common with the stack. Our own code. */
#ifndef C2O_TCP_RIG_H
#define C2O_TCP_RIG_H
#include "tcp_check.h"

enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16, ECE = 64, CWR = 128 };

struct seg {                        /* one that the stack sent */
    uint32_t seq, ack, wnd, len;
    unsigned sport, dport, flags;
    const uint8_t *data;
    int ts, sackok, ws, mss, nsack; /* ws -1, mss 0: not there */
    uint32_t tsval, tsecr, sack[4][2];
    int df, ecn;
    unsigned iplen;
};
struct trig {
    struct rig r;
    struct net_tcp *c, *l;
    int seen;                       /* frames already looked at */
    unsigned pport, port;           /* the peer's, ours */
    uint32_t iss, irs;              /* the peer's, the stack's */
    uint32_t snd, rcv;              /* the peer's next number, and what it acknowledges */
    uint32_t wnd;                   /* the peer's window, as it goes on the wire */
    int ts, sack, ws, mss;          /* what the peer offers; ws -1: nothing */
    uint32_t tsval, tsecr;
    int ecn, notes;                 /* flags for its next SYN; calls of the notify function */
};

static size_t b_tcp(uint8_t *t, uint32_t src, uint32_t dst, unsigned sp, unsigned dp, uint32_t seq, uint32_t ack,
                    unsigned flags, unsigned wnd, const uint8_t *opt, size_t optlen, const void *d, size_t n)
{
    size_t hl = 20 + optlen;
    w16(t, sp);
    w16(t + 2, dp);
    w32(t + 4, seq);
    w32(t + 8, ack);
    t[12] = (uint8_t)(hl / 4 << 4);
    t[13] = (uint8_t)flags;
    w16(t + 14, wnd);
    w32(t + 16, 0);
    if (optlen)
        memcpy(t + 20, opt, optlen);
    if (n)
        memcpy(t + hl, d, n);
    n += hl;
    w16(t + 16, t_cksum(t, n, (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + 6 + (uint32_t)n));
    return n;
}

static void t_from(struct trig *t, uint32_t src, unsigned sp, unsigned flags, uint32_t seq, uint32_t ack,
                   const uint8_t *opt, size_t optlen, const void *d, size_t n)
{
    uint8_t s[1600], f[1600];
    size_t len = b_tcp(s, src, OUR, sp, t->port, seq, ack, flags, t->wnd, opt, optlen, d, n);
    rig_in(&t->r, f, b_frame_ip(f, src, OUR, 6, s, len, 7, 0));
    tcp_check(t->r.s);
}

/* The usual options for a segment with these flags. */
static size_t t_opts(const struct trig *t, unsigned flags, uint8_t *o)
{
    size_t n = 0;
    if (flags & SYN) {
        if (t->mss) {
            o[n++] = 2;
            o[n++] = 4;
            w16(o + n, (unsigned)t->mss);
            n += 2;
        }
        if (t->ws >= 0) {
            memcpy(o + n, "\1\3\3", 3);
            o[n + 3] = (uint8_t)t->ws;
            n += 4;
        }
        if (t->sack) {
            memcpy(o + n, "\1\1\4\2", 4);
            n += 4;
        }
    }
    if (t->ts) {
        memcpy(o + n, "\1\1\x08\x0a", 4);
        w32(o + n + 4, t->tsval);
        w32(o + n + 8, flags & ACK ? t->tsecr : 0);
        n += 12;
    }
    return n;
}
static void t_send(struct trig *t, unsigned flags, uint32_t seq, uint32_t ack, const void *d, size_t n)
{
    uint8_t o[40];
    size_t k = t_opts(t, flags, o);
    t_from(t, PEER, t->pport, flags, seq, ack, o, k, d, n);
}
/* An ACK with SACK blocks: pairs of numbers. */
static void t_sack(struct trig *t, uint32_t ack, int n, const uint32_t *b)
{
    uint8_t o[40];
    size_t k = t_opts(t, ACK, o);
    memcpy(o + k, "\1\1\5", 3);
    o[k + 3] = (uint8_t)(2 + 8 * n);
    for (int i = 0; i < 2 * n; i++)
        w32(o + k + 4 + 4 * i, b[i]);
    t_from(t, PEER, t->pport, ACK, t->snd, ack, o, k + 4 + 8 * (size_t)n, NULL, 0);
}

static int t_left(const struct trig *t) { return t->r.ntx - t->seen; }
/* The next segment the stack sent; flags 0 and len 0xffffffff when there is none. */
static struct seg t_next_seg(struct trig *t)
{
    struct seg g = { .len = 0xffffffffu, .ws = -1 };
    if (t->seen >= t->r.ntx || t->seen >= TX_KEEP)
        return g;
    const uint8_t *f = t->r.tx[t->seen].f, *ip = f + 14, *h = ip + 20;
    t->seen++;
    unsigned total = r16(ip + 2), hl = (unsigned)(h[12] >> 4) * 4, n = total - 20;
    CHECK(r16(f + 12) == 0x0800 && ip[0] == 0x45 && ip[9] == 6 && r32(ip + 12) == OUR);
    CHECK(t_cksum(ip, 20, 0) == 0);
    uint32_t dst = r32(ip + 16);
    CHECK(t_cksum(h, n, (OUR >> 16) + (OUR & 0xffff) + (dst >> 16) + (dst & 0xffff) + 6 + n) == 0);
    CHECK(hl >= 20 && hl <= n);
    g = (struct seg){ .sport = r16(h), .dport = r16(h + 2), .seq = r32(h + 4), .ack = r32(h + 8), .flags = h[13],
                      .wnd = r16(h + 14), .len = n - hl, .data = h + hl, .ws = -1, .df = !!(ip[6] & 0x40),
                      .ecn = ip[1] & 3, .iplen = total };
    for (unsigned i = 20; i < hl;) {
        if (h[i] < 2) {
            i++;
            continue;
        }
        unsigned len = h[i + 1];
        CHECK(len >= 2 && i + len <= hl);
        if (len < 2)
            break;
        if (h[i] == 2)
            g.mss = (int)r16(h + i + 2);
        if (h[i] == 3)
            g.ws = h[i + 2];
        if (h[i] == 4)
            g.sackok = 1;
        if (h[i] == 8) {
            g.ts = 1;
            g.tsval = r32(h + i + 2);
            g.tsecr = r32(h + i + 6);
            t->tsecr = g.tsval;
        }
        if (h[i] == 5)
            for (; g.nsack < (int)(len - 2) / 8; g.nsack++) {
                g.sack[g.nsack][0] = r32(h + i + 2 + 8 * (unsigned)g.nsack);
                g.sack[g.nsack][1] = r32(h + i + 6 + 8 * (unsigned)g.nsack);
            }
        i += len;
    }
    return g;
}
#define NONE(t) CHECK(t_left(t) == 0)
static int t_is(struct seg g, unsigned f, uint32_t s, uint32_t a) { return g.flags == f && g.seq == s && g.ack == a; }
#define WANT(g, f, s, a) CHECK(t_is(g, f, s, a))

/* Time passes, and every timer runs when it asked to. */
static void t_wait(struct trig *t, uint64_t ms)
{
    uint64_t end = t->r.now + ms;
    t->r.s->arp[0].expire = end + 1000000;      /* the neighbour stays known: this is not about ARP */
    for (;;) {
        uint64_t next = net_tick(t->r.s, t->r.now);
        tcp_check(t->r.s);
        if (next > end)
            break;
        t->r.now = next > t->r.now ? next : t->r.now + 1;
    }
    t->tsval += (uint32_t)ms;
    t->r.now = end;
    net_tick(t->r.s, t->r.now);
}
static void t_note(void *ctx) { ((struct trig *)ctx)->notes++; }

static void t_init(struct trig *t)
{
    memset(t, 0, sizeof(*t));
    rig_init(&t->r);
    t->r.now = 100000;
    rig_peer(&t->r, PEER, MAC_PEER);
    t->r.s->arp[0].expire = t->r.now + 1000000;
    t->pport = 5000;
    t->port = 80;
    t->iss = 1000;
    t->wnd = 60000;
    t->ts = t->sack = 1;
    t->ws = 0;
    t->mss = 1460;
    t->tsval = 5000;
}
static void t_done(struct trig *t)
{
    if (t->c)
        net_tcp_close(t->r.s, t->c, t->r.now);
    if (t->l)
        net_tcp_close(t->r.s, t->l, t->r.now);
    tcp_check(t->r.s);
    rig_done(&t->r);
}
static int t_state(struct trig *t)
{
    struct net_tcp_info i;
    net_tcp_info(t->r.s, t->c, &i);
    return i.state;
}
static struct net_tcp_info t_info(struct trig *t)
{
    struct net_tcp_info i;
    net_tcp_info(t->r.s, t->c, &i);
    return i;
}
static struct net_tcp_stats t_stats(struct trig *t)
{
    struct net_tcp_stats st;
    net_tcp_stats_get(t->r.s, &st);
    return st;
}
static void t_listen(struct trig *t, int backlog)
{
    t->l = t_open(t->r.s, t->r.now);
    CHECK(net_tcp_bind(t->r.s, t->l, NULL, (uint16_t)t->port) == NET_OK);
    CHECK(net_tcp_listen(t->r.s, t->l, backlog) == NET_OK);
}
/* The peer connects to our listener. */
static void t_accept(struct trig *t)
{
    if (!t->l)
        t_listen(t, 8);
    t_send(t, SYN | (unsigned)t->ecn, t->iss, 0, NULL, 0);
    struct seg g = t_next_seg(t);
    CHECK((g.flags & 0x3f) == (SYN | ACK) && g.ack == t->iss + 1);
    t->irs = g.seq;
    t->snd = t->iss + 1;
    t->rcv = g.seq + 1;
    t_send(t, ACK, t->snd, t->rcv, NULL, 0);
    CHECK(net_tcp_accept(t->r.s, t->l, &t->c) == NET_OK);
    CHECK(t->c && t_state(t) == NET_TCP_ESTABLISHED);
    if (t->c)
        net_tcp_notify(t->r.s, t->c, t_note, t);
    NONE(t);
}
/* We connect to the peer. */
static struct seg t_syn(struct trig *t)
{
    struct net_addr to = net_addr4(PEER);
    if (!t->c)
        t->c = t_open(t->r.s, t->r.now);
    net_tcp_notify(t->r.s, t->c, t_note, t);
    CHECK(net_tcp_connect(t->r.s, t->c, &to, (uint16_t)t->pport, t->r.now) == NET_EINPROGRESS);
    struct seg g = t_next_seg(t);
    CHECK((g.flags & 0x3f) == SYN);
    t->port = g.sport;
    t->irs = g.seq;
    t->rcv = g.seq + 1;
    return g;
}
static void t_connect(struct trig *t)
{
    t_syn(t);
    t_send(t, SYN | ACK | (unsigned)t->ecn, t->iss, t->rcv, NULL, 0);
    t->snd = t->iss + 1;
    struct seg g = t_next_seg(t);
    WANT(g, ACK, t->rcv, t->snd);
    CHECK(t_state(t) == NET_TCP_ESTABLISHED);
}
static long t_write(struct trig *t, size_t n)
{
    static uint8_t buf[2000000];
    for (size_t i = 0; i < n && !buf[i]; i++)
        buf[i] = (uint8_t)(i % 251 + 1);
    return net_tcp_send(t->r.s, t->c, buf, n, 0, t->r.now);
}
static void t_ack(struct trig *t, uint32_t ack) { t_send(t, ACK, t->snd, ack, NULL, 0); }
/* The peer acknowledges whatever there is until nothing more comes; the log starts over. */
static void t_drain(struct trig *t)
{
    while (t_info(t).unacked) {
        t->rcv += t_info(t).unacked;
        t_ack(t, t->rcv);
    }
    t->seen = t->r.ntx = 0;
}
#endif
