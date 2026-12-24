/* The stack itself (N0, decision 031): interfaces and their addresses, the
 * lock, time, the loopback queue and the counters. Our own code. */
#include "internal.h"
#ifdef C2O_NET_TCP
#include "tcp_int.h"
#endif

void net_lock(struct net_stack *s)
{
    if (s->env.lock)
        s->env.lock(s->env.ctx);
}
void net_unlock(struct net_stack *s)
{
    if (s->env.unlock)
        s->env.unlock(s->env.ctx);
}

struct net_stack *net_new(const struct net_env *env, const struct net_config *cfg)
{
    if (!env || !env->alloc || !env->free || !env->random)
        return NULL;
    struct net_stack *s = env->alloc(env->ctx, sizeof(*s));
    if (!s)
        return NULL;
    memset(s, 0, sizeof(*s));
    s->env = *env;
    pb_pool_init(&s->pool, &s->env, cfg && cfg->pool_limit ? cfg->pool_limit : NET_POOL_DEFAULT);
    /* Half of the pool is for socket queues: a minimum for each socket there
     * can be, which nobody else gets, and the rest for whoever comes. What
     * waits for ARP and for its other fragments has fixed bounds too, so
     * that all these together leave at least 1/8 for frames on their way.
     * With 1 MiB, 3/16 hold the largest datagram in either place, at any
     * MTU: at most 129 KiB whole, at most 134 KiB in fragments. */
    size_t limit = s->pool.limit;
    s->rq_min = pb_cost(&s->pool, NET_RQ_MIN);
    size_t socks = limit / 16 * NET_POOL_MIN_16THS / s->rq_min;
    s->sock_max = socks < NET_SOCK_MAX ? (uint32_t)socks : NET_SOCK_MAX;
    s->rq_room = limit / NET_POOL_RQ - s->sock_max * s->rq_min;
    size_t part = limit / 16 * NET_POOL_16THS;
    s->arp_max = part < NET_ARP_PEND_ALL ? (uint32_t)part : NET_ARP_PEND_ALL;
    s->reass_max = part < NET_REASS_BYTES ? (uint32_t)part : NET_REASS_BYTES;
    s->err_bucket.mtok = NET_ERR_BURST * 1000u;
    s->echo_bucket.mtok = NET_ECHO_BURST * 1000u;
    for (int i = 0; i < NET_ERR_DESTS; i++)
        s->err_dest[i].mtok = NET_ERR_DEST_BURST * 1000u;
    env->random(env->ctx, s->id_key, sizeof(s->id_key));
    env->random(env->ctx, s->id_next, sizeof(s->id_next));
#ifdef C2O_NET_TCP
    tcp_init(s, cfg && cfg->tcp_limit ? cfg->tcp_limit : NET_TCP_DEFAULT, cfg);
#endif
    struct netif *lo = &s->ifs[0];
    lo->used = lo->up = lo->loopback = 1;
    lo->mtu = 65535;
    lo->addr[0].addr = 0x7f000001;
    lo->addr[0].prefix = 8;
    lo->addr[0].used = 1;
    route_connected_add(s, NET_LOOPBACK, 0x7f000001, 8);
    return s;
}

void net_free(struct net_stack *s)
{
    if (!s)
        return;
    sock_close_all(s);
#ifdef C2O_NET_TCP
    tcp_free_all(s);
#endif
    for (int i = 1; i <= NET_MAX_IF; i++) {
        arp_flush(s, i);
        reass_flush(s, i);
    }
    while (s->loop_head) {
        struct pbuf *b = s->loop_head;
        s->loop_head = b->next;
        pb_free(b);
    }
    struct net_env env = s->env;
    env.free(env.ctx, s, sizeof(*s));
}

struct net_pool *net_pool(struct net_stack *s) { return &s->pool; }

struct netif *net_ifc(struct net_stack *s, int ifindex)
{
    if (ifindex < 1 || ifindex > NET_MAX_IF || !s->ifs[ifindex - 1].used)
        return NULL;
    return &s->ifs[ifindex - 1];
}

int net_if_has(const struct netif *n, uint32_t a)
{
    for (int i = 0; i < NET_MAX_ADDR; i++)
        if (n->addr[i].used && n->addr[i].addr == a)
            return 1;
    return 0;
}

int net_is_local(struct net_stack *s, uint32_t a)
{
    for (int i = 0; i < NET_MAX_IF; i++)
        if (s->ifs[i].used && s->ifs[i].up && net_if_has(&s->ifs[i], a))
            return 1;
    return 0;
}

int net_is_dbcast(const struct netif *n, uint32_t a)
{
    for (int i = 0; i < NET_MAX_ADDR; i++) {
        if (!n->addr[i].used || n->addr[i].prefix >= 31)
            continue;
        if (a == (n->addr[i].addr | ~ip_mask(n->addr[i].prefix)))
            return 1;
    }
    return 0;
}

int net_bucket_take(struct bucket *b, uint64_t now, uint32_t rate, uint32_t burst, uint32_t cost)
{
    uint64_t full = (uint64_t)burst * 1000;
    if (now > b->last) {
        uint64_t gone = now - b->last;
        /* gone ms give gone * rate thousandths; a long pause just fills it. */
        b->mtok = gone >= full ? full : b->mtok + gone * rate;
        if (b->mtok > full)
            b->mtok = full;
        b->last = now;
    }
    if (b->mtok < cost * 1000u)
        return 0;
    b->mtok -= cost * 1000u;
    return 1;
}

void net_finish(struct net_stack *s, uint64_t now)
{
    /* What the loopback holds, also what handling it adds, up to a budget:
     * an exchange with ourselves ends here or at the next tick. */
    for (int n = 0; n < NET_LOOP_BUDGET && s->loop_head; n++) {
        struct pbuf *b = s->loop_head;
        s->loop_head = b->next;
        if (!s->loop_head)
            s->loop_tail = NULL;
        s->loop_n--;
        b->next = NULL;
        ip4_input(s, NET_LOOPBACK, b, 0, now);
    }
}

int net_if_add(struct net_stack *s, const struct net_ifconf *c)
{
    static const uint8_t zero[6];
    if (!c || !c->xmit || c->mtu < NET_MTU_MIN || (c->mac[0] & 1) || !memcmp(c->mac, zero, 6))
        return NET_EINVAL;
    net_lock(s);
    int r = NET_ENOSPC;
    for (int i = 1; i < NET_MAX_IF; i++) {
        struct netif *n = &s->ifs[i];
        if (n->used)
            continue;
        memset(n, 0, sizeof(*n));
        n->used = 1;
        memcpy(n->mac, c->mac, 6);
        n->mtu = c->mtu;
        n->flags = c->flags;
        n->ctx = c->ctx;
        n->xmit = c->xmit;
        r = i + 1;
        break;
    }
    net_unlock(s);
    return r;
}

/* The interface, if it is one that can be changed. */
static struct netif *changeable(struct net_stack *s, int ifindex, int *err)
{
    struct netif *n = net_ifc(s, ifindex);
    *err = !n ? NET_ENODEV : n->loopback ? NET_EINVAL : NET_OK;
    return *err ? NULL : n;
}

static void announce(struct net_stack *s, int ifindex, const struct netif *n)
{
    for (int i = 0; i < NET_MAX_ADDR; i++)
        if (n->addr[i].used)
            arp_announce(s, ifindex, n->addr[i].addr);
}

static void forget(struct net_stack *s, int ifindex)
{
    arp_flush(s, ifindex);
    reass_flush(s, ifindex);
}

int net_if_set_up(struct net_stack *s, int ifindex, int up, uint64_t now)
{
    (void)now;
    net_lock(s);
    int err;
    struct netif *n = changeable(s, ifindex, &err);
    if (n && n->up != !!up) {
        n->up = !!up;
        if (up)
            announce(s, ifindex, n);
        else
            forget(s, ifindex);
    }
    net_unlock(s);
    return err;
}

int net_if_renew(struct net_stack *s, int ifindex, uint64_t now)
{
    (void)now;
    net_lock(s);
    int err;
    struct netif *n = changeable(s, ifindex, &err);
    if (n && n->up) {
        forget(s, ifindex);
        announce(s, ifindex, n);
    }
    net_unlock(s);
    return err;
}

int net_if_set_mtu(struct net_stack *s, int ifindex, unsigned mtu)
{
    if (mtu < NET_MTU_MIN || mtu > 65535)
        return NET_EINVAL;
    net_lock(s);
    int err;
    struct netif *n = changeable(s, ifindex, &err);
    if (n)
        n->mtu = mtu;
    net_unlock(s);
    return err;
}

int net_if_info(struct net_stack *s, int ifindex, struct net_if_info *out)
{
    memset(out, 0, sizeof(*out));
    net_lock(s);
    const struct netif *n = net_ifc(s, ifindex);
    if (n) {
        memcpy(out->mac, n->mac, 6);
        out->up = !!n->up;
        out->loopback = !!n->loopback;
        out->mtu = n->mtu;
        for (int i = 0; i < NET_MAX_ADDR; i++) {
            if (!n->addr[i].used)
                continue;
            out->addr[out->naddr].addr = n->addr[i].addr;
            out->addr[out->naddr++].prefix = n->addr[i].prefix;
        }
    }
    net_unlock(s);
    return n ? NET_OK : NET_ENODEV;
}

int net_addr_add(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix, uint64_t now)
{
    (void)now;
    if (prefix < 1 || prefix > 32 || !ip_is_host(addr) || ip_is_loop(addr))
        return NET_EINVAL;
    uint32_t host = addr & ~ip_mask(prefix);
    if (prefix < 31 && (host == 0 || host == ~ip_mask(prefix)))
        return NET_EINVAL;      /* the network's or the broadcast address */
    net_lock(s);
    int err;
    struct netif *n = changeable(s, ifindex, &err);
    if (n && net_is_local(s, addr))
        err = NET_EEXIST;
    else if (n && net_if_has(n, addr))
        err = NET_EEXIST;
    if (!err) {
        err = NET_ENOSPC;
        for (int i = 0; i < NET_MAX_ADDR; i++) {
            if (n->addr[i].used)
                continue;
            if (route_connected_add(s, ifindex, addr, prefix))
                break;
            n->addr[i].addr = addr;
            n->addr[i].prefix = (uint8_t)prefix;
            n->addr[i].used = 1;
            if (n->up)
                arp_announce(s, ifindex, addr);
            err = NET_OK;
            break;
        }
    }
    net_unlock(s);
    return err;
}

int net_if_setup(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix, uint32_t gateway, uint64_t now)
{
    /* The switch last: until then nothing is sent, and what can be refused
     * was. The address takes the routes that need it along when it goes. */
    int e = net_addr_add(s, ifindex, addr, prefix, now);
    if (e)
        return e;
    if (gateway) {
        struct net_route r = { .gateway = gateway, .ifindex = (uint8_t)ifindex };
        e = net_route_add(s, &r);
    }
    if (!e)
        e = net_if_set_up(s, ifindex, 1, now);
    if (e)
        net_addr_del(s, ifindex, addr);
    return e;
}

int net_addr_del(struct net_stack *s, int ifindex, uint32_t addr)
{
    net_lock(s);
    int err;
    struct netif *n = changeable(s, ifindex, &err);
    if (n) {
        err = NET_ENOENT;
        for (int i = 0; i < NET_MAX_ADDR; i++) {
            if (!n->addr[i].used || n->addr[i].addr != addr)
                continue;
            n->addr[i].used = 0;
            route_addr_removed(s, ifindex);
            arp_flush(s, ifindex);
            err = NET_OK;
            break;
        }
    }
    net_unlock(s);
    return err;
}

void net_input(struct net_stack *s, int ifindex, struct pbuf *b, uint64_t now)
{
    net_lock(s);
    struct netif *n = net_ifc(s, ifindex);
    if (!n || !n->up || n->loopback) {
        pb_free_chain(b);
        net_unlock(s);
        return;
    }
    s->st.rx_frames++;
    const uint8_t *h = b->data;
    static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t allhosts[6] = { 0x01, 0, 0x5e, 0, 0, 0x01 };     /* 224.0.0.1 */
    if (b->frag || b->len < ETH_HLEN || (h[6] & 1)) {
        s->st.rx_bad_frame++;       /* too short, or a group address as the sender */
    } else {
        int group = !memcmp(h, all, 6) || !memcmp(h, allhosts, 6);
        uint16_t type = get16(h + 12);
        if (!group && !memcmp(h, n->mac, 6))
            arp_seen(s, ifindex, h + 6, now);
        if (!group && memcmp(h, n->mac, 6)) {
            s->st.rx_not_for_us++;
        } else if (type == ETH_ARP) {
            pb_pull(b, ETH_HLEN);
            arp_input(s, ifindex, b, now);
        } else if (type == ETH_IPV4) {
            pb_pull(b, ETH_HLEN);
            ip4_input(s, ifindex, b, group, now);
            b = NULL;
        } else {
            s->st.rx_other_type++;
        }
    }
    pb_free_chain(b);
    net_finish(s, now);
    net_unlock(s);
}

static uint64_t next_due(struct net_stack *s)
{
    uint64_t a = arp_deadline(s), r = reass_deadline(s);
#ifdef C2O_NET_TCP
    if (s->tcp.next < a)
        a = s->tcp.next;
#endif
    return s->loop_head ? 0 : a < r ? a : r;
}

uint64_t net_next(struct net_stack *s)
{
    net_lock(s);
    uint64_t next = next_due(s);
    net_unlock(s);
    return next;
}

uint64_t net_tick(struct net_stack *s, uint64_t now)
{
    net_lock(s);
    arp_tick(s, now);
    reass_tick(s, now);
#ifdef C2O_NET_TCP
    tcp_tick(s, now);
#endif
    net_finish(s, now);
    uint64_t next = next_due(s);
    if (next < now)
        next = now;
    net_unlock(s);
    return next;
}

void net_stats_get(struct net_stack *s, struct net_stats *out)
{
    net_lock(s);
    *out = s->st;
    net_unlock(s);
}

void net_usage_get(struct net_stack *s, struct net_usage *out)
{
    net_lock(s);
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        out->arp_entries += s->arp[i].state != NET_ARP_NONE;
        out->arp_strangers += s->arp[i].stranger;
    }
    out->arp_pending_strangers = s->arp_pend_strangers;
    out->arp_pending_bytes = s->arp_pend_bytes;
    for (int i = 0; i < NET_REASS_MAX; i++)
        out->reass_contexts += s->reass[i].used;
    out->reass_bytes = s->reass_bytes;
    out->loop_queued = s->loop_n;
    out->socks = s->nsocks;
    out->sock_bytes = s->rq_bytes;
    out->pool_used = __atomic_load_n(&s->pool.used, __ATOMIC_RELAXED);
    net_unlock(s);
}
