/* Two stacks with TCP over netsim, and programs at both ends that write and
 * read patterned bytes, so that every byte's place shows in its value. The
 * inside of both stacks is checked after each millisecond. netsim.c is part
 * of the file, so that its own checks count too. Our own code. */
#ifndef C2O_TCP_PAIR_H
#define C2O_TCP_PAIR_H
#include "tcp_check.h"
#include "netsim.c"

struct flow {                       /* one direction */
    uint64_t want, sent, got;       /* bytes */
    uint8_t salt;
    uint8_t shut, eof, bad;
    uint32_t chunk;                 /* the program writes or reads at most so much at a time; 0: 64 KiB */
    uint32_t every;                 /* ... once in so many ms; 0: always */
};
struct pair {
    struct sim m;
    int a, b;
    struct net_tcp *l, *ca, *cb;
    struct flow ab, ba;
    uint64_t check_every;           /* ms between looks inside; 1 unless a test says otherwise */
    int err_a, err_b;
    int woken[3];                   /* the client's program, the server's, the one that accepts */
    int asked[3];                   /* the notify function is set */
};

static uint8_t pat(uint64_t at, uint8_t salt) { return (uint8_t)(at * 31 + (at >> 8) * 7 + (at >> 16) * 3 + salt); }

static void pair_init_with(struct pair *p, uint64_t seed, const struct sim_link *l, unsigned mtu, const struct net_config *cfg)
{
    memset(p, 0, sizeof(*p));
    sim_init(&p->m, seed);
    p->m.link[0] = *l;
    p->a = sim_node_with(&p->m, cfg);
    p->b = sim_node_with(&p->m, cfg);
    sim_attach(&p->m, p->a, 0, IPA(10, 0, 0, 1), 24, mtu);
    sim_attach(&p->m, p->b, 0, IPA(10, 0, 0, 2), 24, mtu);
    p->ab.salt = 11;
    p->check_every = 1;
    p->ba.salt = 77;
}
static void pair_init(struct pair *p, uint64_t seed, const struct sim_link *l, unsigned mtu)
{
    pair_init_with(p, seed, l, mtu, NULL);
}
#define SA(p) ((p)->m.node[(p)->a].s)
#define SB(p) ((p)->m.node[(p)->b].s)

static void pair_open(struct pair *p)
{
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    p->l = t_open(SB(p), p->m.now);
    CHECK(net_tcp_bind(SB(p), p->l, NULL, 80) == NET_OK);
    CHECK(net_tcp_listen(SB(p), p->l, 8) == NET_OK);
    p->ca = t_open(SA(p), p->m.now);
    CHECK(net_tcp_connect(SA(p), p->ca, &to, 80, p->m.now) == NET_EINPROGRESS);
}

/* Both pumps go on until the connection says that there is nothing to do, and
 * then sleep. They return 1 if they want to come back by themselves: they
 * stopped on purpose, or no event was promised (NET_ENOMEM). */
static int pump_out(struct net_stack *s, struct net_tcp *c, struct flow *f, uint64_t now, int *err)
{
    static uint8_t buf[65536];
    if (f->shut)
        return 0;
    if (f->every && now % f->every)
        return 1;
    while (f->sent < f->want) {
        if (!(net_tcp_events(s, c) & NET_TCP_OUT))
            return 0;
        uint32_t n = f->chunk ? f->chunk : sizeof(buf);
        if (n > f->want - f->sent)
            n = (uint32_t)(f->want - f->sent);
        for (uint32_t i = 0; i < n; i++)
            buf[i] = pat(f->sent + i, f->salt);
        long r = net_tcp_send(s, c, buf, n, 0, now);
        if (r < 0) {
            CHECK(r != NET_EAGAIN);         /* OUT was set */
            if (r != NET_ENOMEM)
                *err = (int)r;
            return r == NET_ENOMEM;
        }
        f->sent += (uint64_t)r;
        if (f->every && f->sent < f->want)
            return 1;
    }
    if (f->sent == f->want) {
        int e = net_tcp_shutdown(s, c, NET_TCP_SHUT_WR, now);
        if (e)
            *err = e;
        f->shut = 1;
    }
    return 0;
}
static int pump_in(struct net_stack *s, struct net_tcp *c, struct flow *f, uint64_t now, int *err)
{
    static uint8_t buf[65536];
    if (f->eof)
        return 0;
    if (f->every && now % f->every)
        return 1;
    while (net_tcp_events(s, c) & NET_TCP_IN) {
        long r = net_tcp_recv(s, c, buf, f->chunk ? f->chunk : sizeof(buf), 0, now);
        if (r < 0) {
            CHECK(r != NET_EAGAIN);         /* IN was set */
            *err = (int)r;
            return 0;
        }
        if (!r) {
            f->eof = 1;
            return 0;
        }
        for (long i = 0; i < r; i++)
            f->bad |= buf[i] != pat(f->got + (uint64_t)i, f->salt);
        f->got += (uint64_t)r;
        if (f->every)
            return 1;
    }
    return 0;
}

static void wake_up(void *ctx) { *(int *)ctx = 1; }
/* Is it this program's turn? Only if it was told, or wanted to come back. */
static int awake(struct pair *p, int i, struct net_stack *s, struct net_tcp *c)
{
    if (!c)
        return 0;
    if (!p->asked[i]) {
        net_tcp_notify(s, c, wake_up, &p->woken[i]);
        p->asked[i] = p->woken[i] = 1;      /* it looks once when it begins */
    }
    int w = p->woken[i];
    p->woken[i] = 0;
    return w;
}

/* The programs act only when they are told to: an event that is missing
 * stops the transfer for good. */
static void pair_step(struct pair *p)
{
    uint64_t now = p->m.now;
    if (!p->cb && awake(p, 2, SB(p), p->l) && net_tcp_accept(SB(p), p->l, &p->cb) == NET_OK)
        CHECK(p->cb != NULL);
    if (!p->err_a && awake(p, 0, SA(p), p->ca)) {
        p->woken[0] |= pump_out(SA(p), p->ca, &p->ab, now, &p->err_a);
        p->woken[0] |= pump_in(SA(p), p->ca, &p->ba, now, &p->err_a);
    }
    if (!p->err_b && awake(p, 1, SB(p), p->cb)) {
        p->woken[1] |= pump_out(SB(p), p->cb, &p->ba, now, &p->err_b);
        p->woken[1] |= pump_in(SB(p), p->cb, &p->ab, now, &p->err_b);
    }
}
static int pair_done(const struct pair *p) { return p->ab.eof && p->ba.eof; }

/* Runs until both directions are over, at most ms. Returns the time taken. */
static uint64_t pair_run(struct pair *p, uint64_t ms)
{
    uint64_t start = p->m.now;
    while (p->m.now - start < ms && !pair_done(p) && !p->err_a && !p->err_b) {
        pair_step(p);
        sim_run(&p->m, 1);
        if (p->m.now % p->check_every == 0) {
            tcp_check(SA(p));
            tcp_check(SB(p));
        }
        if (check_failures > 20)
            break;
    }
    return p->m.now - start;
}
/* Closes everything and lets TIME-WAIT pass; both stacks must be empty. */
static void pair_free(struct pair *p)
{
    if (p->ca)
        net_tcp_close(SA(p), p->ca, p->m.now);
    if (p->cb)
        net_tcp_close(SB(p), p->cb, p->m.now);
    if (p->l)
        net_tcp_close(SB(p), p->l, p->m.now);
    p->m.link[0] = (struct sim_link){ 0 };
    p->m.filter = NULL;
    for (int i = 0; i < 40; i++) {
        sim_run(&p->m, 5000);
        tcp_check(SA(p));
        tcp_check(SB(p));
    }
    struct net_tcp_usage u;
    net_tcp_usage_get(SA(p), &u);
    CHECK(!u.conns && !u.syns && !u.time_waits && !u.bytes);
    net_tcp_usage_get(SB(p), &u);
    CHECK(!u.conns && !u.syns && !u.time_waits && !u.bytes);
    sim_free(&p->m);
}
static struct net_tcp_stats st_of(struct net_stack *s)
{
    struct net_tcp_stats st;
    net_tcp_stats_get(s, &st);
    return st;
}
#endif
