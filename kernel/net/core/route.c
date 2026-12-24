/* The routing table: longest prefix, then lowest metric, among interfaces
 * that are up. A fixed table searched whole: 64 routes. Our own code. */
#include "internal.h"

static struct rtent *entry(struct net_stack *s, uint32_t dst, unsigned prefix, int ifindex)
{
    for (int i = 0; i < NET_MAX_ROUTE; i++) {
        struct rtent *e = &s->routes[i];
        if (e->used && e->r.dst == dst && e->r.prefix == prefix && e->r.ifindex == ifindex)
            return e;
    }
    return NULL;
}

static struct rtent *empty(struct net_stack *s)
{
    for (int i = 0; i < NET_MAX_ROUTE; i++)
        if (!s->routes[i].used)
            return &s->routes[i];
    return NULL;
}

int route_find(struct net_stack *s, uint32_t dst, int ifindex, struct net_route *out)
{
    const struct net_route *best = NULL;
    for (int i = 0; i < NET_MAX_ROUTE; i++) {
        const struct rtent *e = &s->routes[i];
        if (!e->used || (dst & ip_mask(e->r.prefix)) != e->r.dst || (ifindex && e->r.ifindex != ifindex))
            continue;
        const struct netif *n = net_ifc(s, e->r.ifindex);
        if (!n || !n->up)
            continue;
        if (!best || e->r.prefix > best->prefix || (e->r.prefix == best->prefix && e->r.metric < best->metric))
            best = &e->r;
    }
    if (!best)
        return NET_ENETUNREACH;
    *out = *best;
    return NET_OK;
}

/* The subnet of an address. Another address in the same subnet shares it. */
int route_connected_add(struct net_stack *s, int ifindex, uint32_t addr, unsigned prefix)
{
    uint32_t dst = addr & ip_mask(prefix);
    struct rtent *e = entry(s, dst, prefix, ifindex);
    if (!e)
        e = empty(s);
    if (!e)
        return NET_ENOSPC;
    e->r = (struct net_route){ .dst = dst, .prefix = (uint8_t)prefix, .ifindex = (uint8_t)ifindex };
    e->used = 1;
    e->connected = 1;
    return NET_OK;
}

/* Is a in one of the interface's subnets? */
static int on_link(const struct netif *n, uint32_t a)
{
    for (int i = 0; i < NET_MAX_ADDR; i++)
        if (n->addr[i].used && !((n->addr[i].addr ^ a) & ip_mask(n->addr[i].prefix)))
            return 1;
    return 0;
}

void route_addr_removed(struct net_stack *s, int ifindex)
{
    const struct netif *n = net_ifc(s, ifindex);
    for (int i = 0; i < NET_MAX_ROUTE; i++) {
        struct rtent *e = &s->routes[i];
        if (!e->used || e->r.ifindex != ifindex)
            continue;
        if (e->connected) {
            int still = 0;
            for (int k = 0; k < NET_MAX_ADDR; k++)
                still |= n->addr[k].used && n->addr[k].prefix == e->r.prefix
                         && (n->addr[k].addr & ip_mask(e->r.prefix)) == e->r.dst;
            e->used = (uint8_t)still;
        } else if (e->r.gateway && !on_link(n, e->r.gateway)) {
            e->used = 0;
        }
    }
}

int net_route_add(struct net_stack *s, const struct net_route *r)
{
    if (r->prefix > 32 || (r->dst & ~ip_mask(r->prefix)) || ip_is_loop(r->dst))
        return NET_EINVAL;
    net_lock(s);
    int err = NET_OK;
    const struct netif *n = net_ifc(s, r->ifindex);
    if (!n)
        err = NET_ENODEV;
    else if (n->loopback)
        err = NET_EINVAL;
    else if (r->gateway && (!ip_is_host(r->gateway) || net_if_has(n, r->gateway) || net_is_dbcast(n, r->gateway)))
        err = NET_EINVAL;
    else if (r->gateway && !on_link(n, r->gateway))
        err = NET_ENETUNREACH;
    else if (entry(s, r->dst, r->prefix, r->ifindex))
        err = NET_EEXIST;
    else {
        struct rtent *e = empty(s);
        if (!e) {
            err = NET_ENOSPC;
        } else {
            e->r = *r;
            e->used = 1;
            e->connected = 0;
        }
    }
    net_unlock(s);
    return err;
}

int net_route_del(struct net_stack *s, uint32_t dst, unsigned prefix, int ifindex)
{
    net_lock(s);
    struct rtent *e = entry(s, dst, prefix, ifindex);
    if (e)
        e->used = 0;
    net_unlock(s);
    return e ? NET_OK : NET_ENOENT;
}

int net_route_lookup(struct net_stack *s, uint32_t dst, int ifindex, struct net_route *out)
{
    net_lock(s);
    int r = route_find(s, dst, ifindex, out);
    net_unlock(s);
    return r;
}

int net_route_at(struct net_stack *s, unsigned n, struct net_route *out, int *connected)
{
    net_lock(s);
    int err = NET_ENOENT;
    for (int i = 0; i < NET_MAX_ROUTE && err; i++) {
        const struct rtent *e = &s->routes[i];
        if (!e->used || n--)
            continue;
        *out = e->r;
        *connected = e->connected;
        err = NET_OK;
    }
    net_unlock(s);
    return err;
}
