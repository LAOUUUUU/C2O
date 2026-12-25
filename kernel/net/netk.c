/* The network core in the kernel (netk.h): the stack, its thread, the
 * interfaces and the configuration call. Our own code. */
#include "netk.h"
#include "clock.h"
#include "cred.h"
#include "kernel.h"
#include "kfmt.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "net_tcp.h"
#include "netabi.h"
#include "pmm.h"
#include "process.h"
#include "random.h"
#include "thread.h"
#include "timer.h"
#include "uaccess.h"

#define POLL_BUDGET 64                  /* frames from one device before the others and the timers get a turn */
#define POOL_MIN (1024u << 10)
#define TCP_POOL_MAX (28u << 20)        /* with the other 4 MiB the plan's 32 */
#define NS_PER_MS 1000000ull

static struct kmutex net_mutex = KMUTEX_INIT("net");
static struct net_stack *stack;
static struct netk_dev *devs[NET_MAX_IF];       /* fixed once the thread runs */
static int ndevs;

static struct waitq wake_q = WAITQ_INIT;
static uint64_t armed;                          /* when the thread will wake by itself, ms */

/* ---- what the core asks for ---- */

static void *env_alloc(void *ctx, size_t n) { (void)ctx; return kmalloc(n); }
static void env_free(void *ctx, void *p, size_t n) { (void)ctx; (void)n; kfree(p); }
static void env_lock(void *ctx) { (void)ctx; kmutex_lock(&net_mutex); }
static void env_unlock(void *ctx) { (void)ctx; kmutex_unlock(&net_mutex); }
static size_t env_size(void *ctx, size_t n) { (void)ctx; return kmalloc_share(n); }
static uint64_t env_usec(void *ctx) { (void)ctx; return clock_monotonic_ns() / 1000; }
static void env_random(void *ctx, void *buf, size_t n) { (void)ctx; random_bytes(buf, n); }

struct net_stack *netk_stack(void) { return stack; }
uint64_t netk_now(void) { return clock_monotonic_ns() / NS_PER_MS; }
void netk_wake(void) { waitq_wake_all(&wake_q); }
void netk_kick(void)
{
    if (net_next(stack) < __atomic_load_n(&armed, __ATOMIC_SEQ_CST))
        netk_wake();
}

/* ---- the thread ---- */

void netk_link(struct netk_dev *d, int up)
{
    d->link = up;
    netabi_link_news(&d->news);
}

/* Tells what is due of the cables' news; when the next is. Not in netk_link:
 * a device can change its configuration without end, and each time costs
 * every neighbour's address, a broadcast and a line on the console. */
static uint64_t links(uint64_t now)
{
    uint64_t next = NET_NEVER;
    for (int i = 0; i < ndevs; i++) {
        struct netk_dev *d = devs[i];
        if (netabi_link_tell(&d->news, now)) {
            if (d->link)
                net_if_renew(stack, d->ifindex, now);
            char name[16];
            netabi_ifname(d->ifindex, name);
            kprintf("c2o: net: %s: link %s\n", name, d->link ? "up" : "down");
        }
        uint64_t at = netabi_link_next(&d->news);
        next = at < next ? at : next;
    }
    return next;
}

static int net_thread(void *arg)
{
    (void)arg;
    /* Before ordinary threads, but for at most half of a CPU while they
     * wait (the class's own rule): a flood can't stop the programs. */
    thread_set_class(THREAD_URGENT);
    for (;;) {
        uint32_t seq = waitq_seq(&wake_q);
        /* Until the deadline below is known, any call that sets one wakes
         * us: the count moves and we don't sleep. */
        __atomic_store_n(&armed, NET_NEVER, __ATOMIC_SEQ_CST);
        int more = 0;
        for (int i = 0; i < ndevs; i++)
            more |= devs[i]->poll(devs[i], POLL_BUDGET);
        uint64_t now = netk_now(), link = links(now), next = net_tick(stack, now);
        next = link < next ? link : next;
        if (more || next <= now) {
            thread_yield();
            continue;
        }
        __atomic_store_n(&armed, next, __ATOMIC_SEQ_CST);
        sched_block(&wake_q, seq, next == NET_NEVER ? 0 : clock_ns_to_ticks(next * NS_PER_MS, counter_freq()), 0);
    }
    return 0;
}

/* ---- boot ---- */

void netk_init(void)
{
    static const struct net_env env = { .alloc = env_alloc, .free = env_free, .lock = env_lock,
                                        .unlock = env_unlock, .random = env_random, .size = env_size,
                                        .usec = env_usec };
    /* 4 MiB, but at most 1/8 of a small machine's memory. These are the
     * bytes the heap really gives up. 1 MiB is the least with which the
     * largest datagram fits in every place it passes (stack.c, net_new). */
    struct net_config cfg = { .pool_limit = NET_POOL_DEFAULT };
    uint64_t part = pmm_total_pages() * PAGE_SIZE / 8;
    if (cfg.pool_limit > part)
        cfg.pool_limit = part < POOL_MIN ? POOL_MIN : part;
    /* TCP's own part: 1/16 of the memory, taken only as it is used. */
    cfg.tcp_limit = part / 2 < TCP_POOL_MAX ? part / 2 : TCP_POOL_MAX;
    cfg.tcp_reserve = 8;                /* NET_ADMIN's, as with datagram sockets */
    stack = net_new(&env, &cfg);
    if (!stack)
        kprintf("c2o: net: no memory for the network stack\n");
}

int netk_dev_add(struct netk_dev *d, const struct net_ifconf *c)
{
    if (!stack || ndevs >= NET_MAX_IF - 1)
        return -1;
    int r = net_if_add(stack, c);
    if (r < 0)
        return -1;
    d->ifindex = r;
    devs[ndevs++] = d;
    return 0;
}

static struct netk_dev *dev_of(int ifindex)
{
    for (int i = 0; i < ndevs; i++)
        if (devs[i]->ifindex == ifindex)
            return devs[i];
    return 0;
}

/* c2o.net=ADDRESS/PREFIX[,GATEWAY]: a fixed setup for net0, for tests and
 * until netd asks for one. */
static void boot_option(const struct fdt *f)
{
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len = 0;
    const char *args = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    struct netabi_boot b;
    int r = args ? netabi_boot_option(args, len, &b) : 0;
    if (!r)
        return;
    if (r < 0) {
        kprintf("c2o: net: c2o.net= must be ADDRESS/PREFIX or ADDRESS/PREFIX,GATEWAY; ignored\n");
        return;
    }
    if (!ndevs) {
        kprintf("c2o: net: c2o.net= given, but there is no network device\n");
        return;
    }
    int i = devs[0]->ifindex;
    int e = net_if_setup(stack, i, b.addr, b.prefix, b.gateway, netk_now());
    if (e) {
        kprintf("c2o: net: net0: c2o.net= refused (%d), nothing set up\n", netabi_err(e));
        return;
    }
    kprintf("c2o: net: net0: %u.%u.%u.%u/%u, gateway %u.%u.%u.%u (c2o.net=)\n", b.addr >> 24, b.addr >> 16 & 255,
            b.addr >> 8 & 255, b.addr & 255, b.prefix, b.gateway >> 24, b.gateway >> 16 & 255, b.gateway >> 8 & 255,
            b.gateway & 255);
}

void netk_start(const struct fdt *f)
{
    if (!stack)
        return;
    boot_option(f);
    if (!thread_create("net", net_thread, 0, THREAD_ANY_CPU))
        panic("net: can't start the network thread");
}

/* ---- net_config ---- */

static long if_get(struct process *p, struct c2o_netif *q)
{
    struct net_if_info i;
    int at = q->ifindex > NET_MAX_IF ? NET_MAX_IF + 1 : q->ifindex ? (int)q->ifindex : 1;
    while (at <= NET_MAX_IF && net_if_info(stack, at, &i))
        at++;
    if (at > NET_MAX_IF)
        return C2O_ENOENT;
    const struct netk_dev *d = dev_of(at);
    *q = (struct c2o_netif){ .ifindex = (uint32_t)at, .mtu = i.mtu, .max_mtu = d ? d->max_mtu : i.mtu };
    q->flags = (i.up ? C2O_IF_UP : 0) | (!d || d->link ? C2O_IF_LINK : 0) | (i.loopback ? C2O_IF_LOOPBACK : 0);
    if (cred_has(p->cred, C2O_PRIV_NET_ADMIN))
        memcpy(q->mac, i.mac, 6);
    netabi_ifname(at, q->name);
    if (d)
        ksnprintf(q->driver, sizeof(q->driver), "%s", d->driver);
    return 0;
}

static long if_set(const struct c2o_netif *q)
{
    struct netk_dev *d = dev_of((int)(q->ifindex <= NET_MAX_IF ? q->ifindex : 0));
    if (!d)
        return q->ifindex == NET_LOOPBACK ? C2O_EINVAL : C2O_ENODEV;
    if (!q->set || (q->set & ~(uint32_t)(C2O_IF_SET_UP | C2O_IF_SET_MTU)))
        return C2O_EINVAL;
    if ((q->set & C2O_IF_SET_MTU) && (q->mtu < NET_MTU_MIN || q->mtu > d->max_mtu))
        return C2O_EINVAL;
    int e = q->set & C2O_IF_SET_MTU ? net_if_set_mtu(stack, d->ifindex, q->mtu) : NET_OK;
    if (!e && (q->set & C2O_IF_SET_UP))
        e = net_if_set_up(stack, d->ifindex, q->flags & C2O_IF_UP, netk_now());
    return netabi_err(e);
}

static long addr_op(uint64_t op, struct c2o_netaddr *q)
{
    struct net_if_info i;
    struct net_addr a;
    uint16_t port;
    if (q->ifindex > NET_MAX_IF || net_if_info(stack, (int)q->ifindex, &i))
        return C2O_ENODEV;
    if (op == C2O_NET_ADDR_GET) {
        if (q->n >= (uint32_t)i.naddr)
            return C2O_ENOENT;
        a = net_addr4(i.addr[q->n].addr);
        q->prefix = i.addr[q->n].prefix;
        q->flags = 0;
        netabi_addr_out(&a, 0, &q->addr);
        return 0;
    }
    int r = netabi_addr_in(&q->addr, sizeof(q->addr), &a, &port);
    if (r || port || q->flags)
        return r ? r : C2O_EINVAL;
    if (op == C2O_NET_ADDR_DEL)
        return netabi_err(net_addr_del(stack, (int)q->ifindex, a.u.v4));
    return netabi_err(net_addr_add(stack, (int)q->ifindex, a.u.v4, q->prefix, netk_now()));
}

static long route_op(uint64_t op, struct c2o_netroute *q)
{
    static const struct c2o_sockaddr none;
    struct net_route r = { 0 };
    struct net_addr dst, gw = net_addr4(0);
    uint16_t p1, p2 = 0;
    if (op == C2O_NET_ROUTE_GET) {
        int connected;
        if (net_route_at(stack, q->n, &r, &connected))
            return C2O_ENOENT;
        *q = (struct c2o_netroute){ .n = q->n, .ifindex = r.ifindex, .prefix = r.prefix, .metric = r.metric,
                                    .flags = connected ? C2O_ROUTE_CONNECTED : 0 };
        dst = net_addr4(r.dst);
        netabi_addr_out(&dst, 0, &q->dst);
        if (r.gateway) {
            gw = net_addr4(r.gateway);
            netabi_addr_out(&gw, 0, &q->gateway);
        }
        return 0;
    }
    int e = netabi_addr_in(&q->dst, sizeof(q->dst), &dst, &p1);
    if (!e && memcmp(&q->gateway, &none, sizeof(none)))
        e = netabi_addr_in(&q->gateway, sizeof(q->gateway), &gw, &p2);
    if (e || p1 || p2 || q->prefix > 32 || q->metric > 0xffff || q->flags || q->pad)
        return e ? e : C2O_EINVAL;
    if (q->ifindex > NET_MAX_IF)
        return C2O_ENODEV;
    if (op == C2O_NET_ROUTE_DEL)
        return netabi_err(net_route_del(stack, dst.u.v4, q->prefix, (int)q->ifindex));
    r = (struct net_route){ .dst = dst.u.v4, .gateway = gw.u.v4, .prefix = (uint8_t)q->prefix,
                            .ifindex = (uint8_t)q->ifindex, .metric = (uint16_t)q->metric };
    return netabi_err(net_route_add(stack, &r));
}

static long counters(struct process *p, uint64_t at, uint64_t len)
{
    static const char *const names[] = {
#define X(n) #n,
        NET_STATS(X)
#undef X
#define X(n) "tcp_" #n,
        NET_TCP_STATS(X)
#undef X
    };
    enum { CORE = sizeof(names) / sizeof(names[0]) };
    struct {
        struct net_stats net;
        struct net_tcp_stats tcp;
    } st;
    _Static_assert(sizeof(st) == CORE * sizeof(uint64_t), "a name for each counter");
    int n = CORE;
    for (int i = 0; i < ndevs; i++)
        n += devs[i]->ncounts;
    if (len % sizeof(struct c2o_netcount))
        return C2O_EINVAL;
    struct c2o_netcount *c = kmalloc((size_t)n * sizeof(*c));
    if (!c)
        return C2O_ENOMEM;
    net_stats_get(stack, &st.net);
    net_tcp_stats_get(stack, &st.tcp);
    int k = 0;
    for (; k < CORE; k++) {
        ksnprintf(c[k].name, sizeof(c[k].name), "%s", names[k]);
        memcpy(&c[k].value, (const uint8_t *)&st + (size_t)k * sizeof(uint64_t), sizeof(uint64_t));
    }
    for (int i = 0; i < ndevs; i++)
        for (int j = 0; j < devs[i]->ncounts; j++, k++) {
            char dev[16];
            netabi_ifname(devs[i]->ifindex, dev);
            ksnprintf(c[k].name, sizeof(c[k].name), "%s.%s", dev, devs[i]->counts[j].name);
            c[k].value = __atomic_load_n(&devs[i]->counts[j].n, __ATOMIC_RELAXED);
        }
    uint64_t give = (uint64_t)n * sizeof(*c);
    if (give > len)
        give = len;
    long r = give && copy_to_user(&p->vm.pt, at, c, give) ? C2O_EFAULT : n;
    kfree(c);
    return r;
}

long netk_config(struct process *p, uint64_t op, uint64_t arg, uint64_t len)
{
    union {
        struct c2o_netif i;
        struct c2o_netaddr a;
        struct c2o_netroute r;
    } u;
    if (!stack)
        return C2O_ENOMEM;
    if (op < C2O_NET_IF_GET || op > C2O_NET_COUNTERS)
        return C2O_EINVAL;
    int get = op == C2O_NET_IF_GET || op == C2O_NET_ADDR_GET || op == C2O_NET_ROUTE_GET;
    if (!get && !cred_has(p->cred, C2O_PRIV_NET_ADMIN))
        return C2O_EPRIV;
    if (op == C2O_NET_COUNTERS)
        return counters(p, arg, len);
    size_t want = op <= C2O_NET_IF_SET ? sizeof(u.i) : op <= C2O_NET_ADDR_DEL ? sizeof(u.a) : sizeof(u.r);
    if (len != want)
        return C2O_EINVAL;
    if (copy_from_user(&p->vm.pt, &u, arg, want))
        return C2O_EFAULT;
    long r = op == C2O_NET_IF_GET      ? if_get(p, &u.i)
             : op == C2O_NET_IF_SET    ? if_set(&u.i)
             : op <= C2O_NET_ADDR_DEL  ? addr_op(op, &u.a)
                                       : route_op(op, &u.r);
    netk_kick();
    if (!r && get && copy_to_user(&p->vm.pt, arg, &u, want))
        r = C2O_EFAULT;
    return r;
}
