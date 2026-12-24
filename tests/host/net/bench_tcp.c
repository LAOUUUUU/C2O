/* How fast TCP is on this machine, without a sanitizer: through the loopback
 * of one stack, and between two stacks whose frames are copied from one to
 * the other with no delay, as a driver would. One thread does everything:
 * programs, both ends and the copies. Not a test. Our own code. */
#include <time.h>
#include "net_test.h"
#include "net_tcp.h"

static double seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static uint64_t clock_us(void *ctx) { (void)ctx; return (uint64_t)(seconds() * 1e6); }

#define WIRE 4096
struct wire { struct pbuf *f[WIRE]; unsigned n, at; };
static struct wire to[2];
static int put(void *ctx, struct pbuf *b)
{
    struct wire *w = ctx;
    if (w->n - w->at >= WIRE) {
        pb_free(b);
        return -1;
    }
    w->f[w->n++ % WIRE] = b;
    return 0;
}
#define NOW (clock_us(NULL) / 1000)

static void bench(const char *name, int two, unsigned mtu, uint64_t bytes)
{
    static struct tenv e[2];
    static uint8_t out[65536], in[65536];
    struct net_stack *s[2];
    memset(to, 0, sizeof(to));
    for (int i = 0; i < 1 + two; i++) {
        tenv_init(&e[i]);
        e[i].rng = 7 + (uint64_t)i;
        e[i].env.usec = clock_us;
        s[i] = net_new(&e[i].env, NULL);
        if (!two)
            break;
        struct net_ifconf c = { .mac = { 2, 0, 0, 0, 0, (uint8_t)(1 + i) }, .mtu = (uint16_t)mtu, .ctx = &to[!i], .xmit = put };
        int ifi = net_if_add(s[i], &c);
        net_if_setup(s[i], ifi, IPA(10, 0, 0, 1 + i), 24, 0, 0);
    }
    struct net_stack *a = s[0], *b = two ? s[1] : s[0];
    struct net_addr dst = net_addr4(two ? IPA(10, 0, 0, 2) : IPA(127, 0, 0, 1));
    struct net_tcp *l = t_open(b, NOW), *c = t_open(a, NOW), *d = NULL;
    net_tcp_bind(b, l, NULL, 80);
    net_tcp_listen(b, l, 1);
    double t0 = seconds();
    net_tcp_connect(a, c, &dst, 80, NOW);
    uint64_t sent = 0, got = 0;
    while (got < bytes) {
        uint64_t now = NOW;
        if (!d)
            net_tcp_accept(b, l, &d);
        while (sent < bytes) {
            long r = net_tcp_send(a, c, out, sizeof(out), 0, now);
            if (r <= 0)
                break;
            sent += (uint64_t)r;
        }
        for (int i = 0; two && i < 2; i++)
            while (to[i].at < to[i].n) {
                struct pbuf *f = to[i].f[to[i].at++ % WIRE], *q = pb_copy(net_pool(s[i]), f, 0);
                pb_free(f);
                if (q)
                    net_input(s[i], 2, q, now);
            }
        for (long r; d && (r = net_tcp_recv(b, d, in, sizeof(in), 0, now)) > 0; )
            got += (uint64_t)r;
        net_tick(a, now);
        if (two)
            net_tick(b, now);
    }
    double t = seconds() - t0;
    struct net_tcp_stats st;
    net_tcp_stats_get(a, &st);
    printf("%-28s %6.2f Gbit/s, %7.0f segments/ms, sent again %llu\n", name, (double)got * 8 / t / 1e9,
           (double)st.tx / t / 1000, (unsigned long long)st.retransmits);
    net_tcp_close(a, c, NOW);
    net_tcp_close(b, d, NOW);
    net_tcp_close(b, l, NOW);
    for (int i = 0; i < 2; i++)
        while (to[i].at < to[i].n)
            pb_free(to[i].f[to[i].at++ % WIRE]);
    for (int i = 0; i < 1 + two; i++)
        net_free(s[i]);
}

int main(void)
{
    bench("loopback", 0, 0, 4000000000ull);
    bench("two stacks, MTU 1500", 1, 1500, 2000000000ull);
    bench("two stacks, MTU 9000", 1, 9000, 4000000000ull);
    return 0;
}
