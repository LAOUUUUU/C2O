/* TCP and memory (N2a), on the kernel's real heap and page allocator: what a
 * connection costs, that the budget holds and is charged honestly, that one
 * greedy connection leaves the others theirs, and that any allocation may
 * fail at any time. Our own code. */
#include "tcp_pair.h"
#include "kmalloc.h"
#include "pmm.h"

#define MiB (1024ull * 1024)

void panic(const char *fmt, ...)
{
    fprintf(stderr, "panic: %s\n", fmt);
    abort();
}
static size_t k_size(void *ctx, size_t n) { (void)ctx; return kmalloc_share(n); }

static struct pair P;
static uint8_t big[2 * MiB];

static uint32_t mem_of(struct net_stack *s, struct net_tcp *c)
{
    struct net_tcp_info i;
    net_tcp_info(s, c, &i);
    return i.mem;
}
static struct net_tcp_usage usage(struct net_stack *s)
{
    struct net_tcp_usage u;
    net_tcp_usage_get(s, &u);
    return u;
}
static void run(uint64_t ms)
{
    for (; ms; ms--) {
        sim_run(&P.m, 1);
        tcp_check(SA(&P));
        tcp_check(SB(&P));
    }
}

static void what_it_costs(void)
{
    struct sim_link l = { .delay_ms = 10 };
    pair_init(&P, 1, &l, 1500);
    pair_open(&P);
    struct net_tcp_usage u = usage(SA(&P));
    printf("a block %zu bytes, a small one %zu; charged %zu and %zu\n", sizeof(struct net_tcp), sizeof(struct tcp_mini),
           kmalloc_share(sizeof(struct net_tcp)), kmalloc_share(sizeof(struct tcp_mini)));
    printf("4 MiB for TCP: %u connections, %u handshakes, %u TIME-WAITs, %zu KiB shared\n", u.conn_max, u.syn_max,
           u.time_wait_max, u.shared_max / 1024);
    run(100);
    CHECK(net_tcp_accept(SB(&P), P.l, &P.cb) == NET_OK);
    uint32_t idle = mem_of(SA(&P), P.ca);
    CHECK(idle == kmalloc_share(sizeof(struct net_tcp)) && mem_of(SB(&P), P.cb) == idle && idle < 600);
    CHECK(net_tcp_send(SA(&P), P.ca, "x", 1, 0, P.m.now) == 1);
    uint32_t sending = mem_of(SA(&P), P.ca);
    run(15);
    uint32_t receiving = mem_of(SB(&P), P.cb);
    printf("a connection: idle %u bytes, sending %u, receiving %u\n", idle, sending, receiving);
    CHECK(sending == idle + 4096 + kmalloc_share(16 * 12) && receiving == idle + 4096);
    run(100);
    CHECK(mem_of(SA(&P), P.ca) == idle);        /* acknowledged: idle again */
    char c;
    CHECK(net_tcp_recv(SB(&P), P.cb, &c, 1, 0, P.m.now) == 1 && mem_of(SB(&P), P.cb) == idle);
    /* Full to the brim, and nobody reads. */
    for (int i = 0; i < 400; i++) {
        net_tcp_send(SA(&P), P.ca, big, sizeof(big), 0, P.m.now);
        run(5);
    }
    struct net_tcp_info a, b;
    net_tcp_info(SA(&P), P.ca, &a);
    net_tcp_info(SB(&P), P.cb, &b);
    printf("full: %u KiB unread cost %u KiB, %u KiB unsent cost %u KiB\n", b.unread / 1024, b.mem / 1024, a.unsent / 1024,
           a.mem / 1024);
    CHECK(b.unread > 450000 && b.mem < b.unread + b.unread / 50 + 8192 && a.mem < a.unsent + a.unsent / 50 + 8192);
    CHECK(st_of(SB(&P)).rx_no_memory == 0);     /* nothing was offered that there was no room for */
    pair_free(&P);
}

/* What the pool says is what the pages lose. */
static void charged(size_t tcp_limit)
{
    enum { N = 60 };
    struct net_config cfg = { .tcp_limit = tcp_limit };
    struct sim_link l = { .delay_ms = 1 };
    pair_init_with(&P, 2, &l, 1500, &cfg);
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    P.l = t_open(SB(&P), P.m.now);
    net_tcp_bind(SB(&P), P.l, NULL, 80);
    net_tcp_listen(SB(&P), P.l, 128);
    static struct net_tcp *c[N], *d[N];
    int n = 0, m = 0;
    uint64_t before = pmm_free_pages();
    size_t was = usage(SA(&P)).bytes + usage(SB(&P)).bytes;
    for (; n < N && (c[n] = t_open(SA(&P), P.m.now)); n++) {
        if (net_tcp_connect(SA(&P), c[n], &to, 80, P.m.now) != NET_EINPROGRESS)
            break;
        run(8);
    }
    while (m < N && net_tcp_accept(SB(&P), P.l, &d[m]) == NET_OK)
        m++;
    struct net_tcp_usage u = usage(SA(&P));
    CHECK(n == (u.conn_max < N ? (int)u.conn_max : N) && m >= n - 1);
    /* All write, nobody reads, until nothing moves. */
    for (int round = 0; round < 60; round++) {
        for (int i = 0; i < n; i++)
            net_tcp_send(SA(&P), c[i], big, 100000, 0, P.m.now);
        run(3);
    }
    run(2000);
    u = usage(SA(&P));
    struct net_tcp_usage v = usage(SB(&P));
    uint64_t pages = (before - pmm_free_pages()) * PAGE_SIZE;
    size_t bytes = u.bytes + v.bytes - was;
    printf("TCP limit %zu KiB, %d connections nobody reads: charged %zu KiB, pages %llu KiB\n", tcp_limit / 1024, n,
           bytes / 1024, (unsigned long long)pages / 1024);
    CHECK(u.bytes <= u.max && v.bytes <= v.max && pages < bytes + 128 * 1024 && bytes < pages + 64 * 1024);
    /* Everybody got something, and there is still room to say more. */
    for (int i = 0; i < m; i++) {
        struct net_tcp_info in;
        net_tcp_info(SB(&P), d[i], &in);
        CHECK(in.unread >= 1448);
    }
    /* UDP has what it always had. */
    struct net_sock *k = net_sock_open(SB(&P), NET_SOCK_UDP), *q = net_sock_open(SA(&P), NET_SOCK_UDP);
    CHECK(net_sock_bind(SB(&P), k, NULL, 9) == NET_OK);
    CHECK(net_sock_send(SA(&P), q, big, 1400, &to, 9, P.m.now) == NET_OK);
    run(5);
    struct net_msg msg;
    CHECK(net_sock_recv(SB(&P), k, big + MiB, 2000, &msg) == 1400);
    net_sock_close(SB(&P), k);
    net_sock_close(SA(&P), q);
    /* Read by one after the other, all of it arrives. */
    uint64_t got = 0;
    for (int i = 0; i < m; i++) {
        long r;
        while ((r = net_tcp_recv(SB(&P), d[i], big + MiB, 100000, 0, P.m.now)) > 0) {
            got += (uint64_t)r;
            run(3);
        }
        CHECK(r == NET_EAGAIN);
    }
    CHECK(got > 0 && st_of(SA(&P)).resets == 0);
    for (int i = 0; i < n; i++)
        net_tcp_close(SA(&P), c[i], P.m.now);
    for (int i = 0; i < m; i++)
        net_tcp_close(SB(&P), d[i], P.m.now);
    pair_free(&P);
}

/* One connection takes all it can; another still gets its own chunk each
 * way, and an exchange of small messages goes on. */
static void greedy(unsigned mtu)        /* 0: over the loopback of one stack */
{
    struct sim_link l = { .delay_ms = 2 };
    struct net_config cfg = { .tcp_limit = 512 * 1024 };
    pair_init_with(&P, 3, &l, mtu ? mtu : 1500, &cfg);
    struct net_stack *sa = mtu ? SA(&P) : SB(&P), *sb = SB(&P);
    struct net_addr to = net_addr4(mtu ? IPA(10, 0, 0, 2) : IPA(127, 0, 0, 1));
    P.l = t_open(sb, P.m.now);
    net_tcp_bind(sb, P.l, NULL, 80);
    net_tcp_listen(sb, P.l, 128);
    struct net_tcp *hog[8], *h[8] = { NULL }, *c, *d = NULL;
    for (int i = 0; i < 8; i++) {
        hog[i] = t_open(sa, P.m.now);
        net_tcp_connect(sa, hog[i], &to, 80, P.m.now);
        run(30);
        CHECK(net_tcp_accept(sb, P.l, &h[i]) == NET_OK);
    }
    for (int k = 0; k < 200; k++) {
        for (int i = 0; i < 8; i++)
            net_tcp_send(sa, hog[i], big, 100000, 0, P.m.now);
        run(2);
    }
    c = t_open(sa, P.m.now);
    CHECK(c && net_tcp_connect(sa, c, &to, 80, P.m.now) == NET_EINPROGRESS);
    run(20);
    CHECK(net_tcp_accept(sb, P.l, &d) == NET_OK && d);
    char b[1000];
    for (int k = 0; k < 20 && d; k++) {
        CHECK(net_tcp_send(sa, c, big, 1000, 0, P.m.now) == 1000);
        run(10);
        CHECK(net_tcp_recv(sb, d, b, 1000, 0, P.m.now) == 1000);
        CHECK(net_tcp_send(sb, d, big, 1000, 0, P.m.now) == 1000);
        run(10);
        CHECK(net_tcp_recv(sa, c, b, 1000, 0, P.m.now) == 1000);
    }
    /* A long one as well: slowly, but it never stands still. */
    static uint8_t in[50000];
    uint64_t got = 0, sent = 0, begin = P.m.now;
    while (d && got < 200000 && P.m.now - begin < 10000) {
        long r = sent < 200000 ? net_tcp_send(sa, c, big, (size_t)(200000 - sent), 0, P.m.now) : 0;
        sent += r > 0 ? (uint64_t)r : 0;
        r = net_tcp_recv(sb, d, in, sizeof(in), 0, P.m.now);
        got += r > 0 ? (uint64_t)r : 0;
        run(1);
    }
    printf("next to greedy ones, MTU %u: 200 KB in %llu ms\n", mtu ? mtu : 65535, (unsigned long long)(P.m.now - begin));
    CHECK(got == 200000);
    for (int i = 0; i < 8; i++) {
        net_tcp_abort(sa, hog[i], P.m.now);
        net_tcp_close(sa, hog[i], P.m.now);
        net_tcp_close(sb, h[i], P.m.now);
    }
    net_tcp_close(sa, c, P.m.now);
    net_tcp_close(sb, d, P.m.now);
    pair_free(&P);
}

/* What is offered to one that nobody reads can be held, also when it may
 * have more than a quarter of what is shared. */
static void honest_window(void)
{
    struct sim_link l = { .delay_ms = 1 };
    struct net_config cfg = { .tcp_limit = 512 * 1024 };
    pair_init_with(&P, 6, &l, 1500, &cfg);
    struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
    P.l = t_open(SB(&P), P.m.now);
    net_tcp_set(SB(&P), P.l, NET_TCP_RCVBUF, NET_TCP_BUF_MAX, P.m.now);
    net_tcp_bind(SB(&P), P.l, NULL, 80);
    net_tcp_listen(SB(&P), P.l, 1);
    P.ca = t_open(SA(&P), P.m.now);
    net_tcp_connect(SA(&P), P.ca, &to, 80, P.m.now);
    run(20);
    CHECK(net_tcp_accept(SB(&P), P.l, &P.cb) == NET_OK);
    for (int i = 0; i < 300; i++) {
        net_tcp_send(SA(&P), P.ca, big, 100000, 0, P.m.now);
        run(2);
    }
    CHECK(P.cb->rx_len > 80000 && st_of(SB(&P)).rx_no_memory == 0);
    pair_free(&P);
}

/* Pieces behind a gap give way to what comes next in line. */
static void next_goes_first(void)
{
    struct sim_link l = { .delay_ms = 1 };
    struct net_config cfg = { .tcp_limit = NET_TCP_MIN };
    pair_init_with(&P, 4, &l, 1500, &cfg);
    pair_open(&P);
    run(20);
    CHECK(net_tcp_accept(SB(&P), P.l, &P.cb) == NET_OK);
    struct net_stack *s = SB(&P);
    struct net_tcp *c = P.cb;
    /* The stack's own buffer functions, as input uses them. */
    size_t shared = s->tcp.shared;
    s->tcp.shared = s->tcp.shared_max;          /* others have it all */
    CHECK(tb_need(s, c, RX, 9000) == 0);        /* a list and a far chunk are more than the minimum */
    CHECK(tb_need(s, c, RX, 0) == 1 && tb_need(s, c, RX, 4064) == 0);
    tb_cut(s, c, RX, 0);
    s->tcp.shared = shared;
    CHECK(tb_need(s, c, RX, 0) == 1 && tb_need(s, c, RX, 4064) == 1 && c->rx.chunks == 2);
    tb_cut(s, c, RX, 4065);
    CHECK(c->rx.chunks == 2);
    tb_cut(s, c, RX, 4064);
    CHECK(c->rx.chunks == 1);
    tb_cut(s, c, RX, 0);
    shared = s->tcp.shared;
    s->tcp.shared = s->tcp.shared_max;
    CHECK(tcp_rx_space(s, c) == TCP_CHUNK && tcp_tx_space(s, c) == TCP_CHUNK);
    s->tcp.shared = shared;
    pair_free(&P);
}

/* Every allocation of a whole transfer fails once, then a dozen in a row.
 * Nothing is lost for good, nothing leaks, and the data is right. */
static void failures(void)
{
    static const int in_a_row[] = { 1, 12 };
    int finished = 0, refused = 0;
    for (int f = 0; f < 2; f++)
        for (int side = 0; side < 2; side++)
            for (int k = 0;; k += 1 + k / 25) {
                struct sim_link l = { .delay_ms = 2, .loss = 40 };
                pair_init(&P, 11, &l, 1500);
                P.check_every = 3;
                P.ab.want = 40000;
                P.ba.want = 15000;
                P.ab.chunk = P.ba.chunk = 5000;
                struct tenv *e = &P.m.node[side ? P.b : P.a].e;
                e->fail_after = k;
                e->fail_for = in_a_row[f];
                struct net_addr to = net_addr4(IPA(10, 0, 0, 2));
                P.l = t_open(SB(&P), P.m.now);
                P.ca = t_open(SA(&P), P.m.now);
                if (!P.l || !P.ca) {
                    refused++;
                } else {
                    CHECK(net_tcp_bind(SB(&P), P.l, NULL, 80) == NET_OK && net_tcp_listen(SB(&P), P.l, 8) == NET_OK);
                    CHECK(net_tcp_connect(SA(&P), P.ca, &to, 80, P.m.now) == NET_EINPROGRESS);
                    pair_run(&P, 200000);
                    /* A dozen failures can take all tries of ARP, of the SYN
                     * or of the SYN-ACK: then there is no connection, and the
                     * program is told. */
                    if (f && !P.cb && (P.err_a == NET_EHOSTUNREACH || P.err_a == NET_ETIMEDOUT
                                       || P.err_a == NET_ECONNRESET)) {
                        refused++;
                    } else {
                        CHECK(P.ab.got == P.ab.want && P.ba.got == P.ba.want && !P.ab.bad && !P.ba.bad);
                        finished++;
                    }
                }
                int done = e->fail_after > 0;
                e->fail_after = -1;
                pair_free(&P);
                if (done)
                    break;
            }
    printf("allocations failing: %d transfers finished, %d refused at the start\n", finished, refused);
    CHECK(finished > 100);
    /* Nothing at all for ten minutes, in the middle of a transfer. */
    for (int side = 0; side < 2; side++) {
        struct sim_link l = { .delay_ms = 5, .bits_per_s = 5000000 };
        pair_init(&P, 12, &l, 1500);
        P.check_every = 50;
        P.ab.want = 400000;
        P.ba.want = 100000;
        pair_open(&P);
        pair_run(&P, 200);
        struct tenv *e = &P.m.node[side ? P.b : P.a].e;
        e->fail_after = 0;
        e->fail_for = 0;
        pair_run(&P, 200000);
        CHECK(!pair_done(&P));
        e->fail_after = -1;
        pair_run(&P, 200000);
        CHECK(P.ab.got == P.ab.want && P.ba.got == P.ba.want && !P.ab.bad && !P.ba.bad);
        pair_free(&P);
    }
}

int main(void)
{
    uint8_t *arena = aligned_alloc(4 * MiB, 64 * MiB);
    struct mem_range ram = { (uint64_t)(uintptr_t)arena, 64 * MiB };
    CHECK(pmm_init(&ram, 1, 0, 0, 0, ~0ull) == 0);
    t_raw_alloc = kmalloc;
    t_raw_free = kfree;
    rig_size = k_size;
    what_it_costs();
    charged(NET_TCP_DEFAULT);
    charged(512 * 1024);
    charged(NET_TCP_MIN);
    greedy(1500);
    greedy(9000);
    greedy(65535);
    greedy(0);
    next_goes_first();
    honest_window();
    failures();
    free(arena);
    CHECK_DONE("test_tcp_mem");
}
