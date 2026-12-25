/* netabi.h. Our own code. */
#include "netabi.h"
#include "net_tcp.h"

int netabi_err(int e)
{
    switch (e) {
    case NET_OK: return 0;
    case NET_EINVAL: return C2O_EINVAL;
    case NET_ENOMEM: return C2O_ENOMEM;
    case NET_EAGAIN: return C2O_EAGAIN;
    case NET_EMSGSIZE: return C2O_EMSGSIZE;
    case NET_ENETUNREACH: return C2O_ENETUNREACH;
    case NET_EHOSTUNREACH: return C2O_EHOSTUNREACH;
    case NET_EADDRINUSE: return C2O_EADDRINUSE;
    case NET_EADDRNOTAVAIL: return C2O_EADDRNOTAVAIL;
    case NET_ECONNREFUSED: return C2O_ECONNREFUSED;
    case NET_EACCES: return C2O_EACCES;
    case NET_ENODEV: return C2O_ENODEV;
    case NET_ENOSPC: return C2O_ENOSPC;
    case NET_EDESTADDRREQ: return C2O_EDESTADDRREQ;
    case NET_ENETDOWN: return C2O_ENETDOWN;
    case NET_EEXIST: return C2O_EEXIST;
    case NET_ENOENT: return C2O_ENOENT;
    case NET_EPROTO: return C2O_EPROTO;
    case NET_EINPROGRESS: return C2O_EINPROGRESS;
    case NET_EALREADY: return C2O_EALREADY;
    case NET_EISCONN: return C2O_EISCONN;
    case NET_ENOTCONN: return C2O_ENOTCONN;
    case NET_ECONNRESET: return C2O_ECONNRESET;
    case NET_ETIMEDOUT: return C2O_ETIMEDOUT;
    case NET_EPIPE: return C2O_EPIPE;
    case NET_EDQUOT: return C2O_EAGAIN;     /* a limit, as others give */
    default: return C2O_EINVAL;
    }
}

int netabi_addr_in(const struct c2o_sockaddr *a, uint64_t len, struct net_addr *out, uint16_t *port)
{
    if (len != sizeof(*a))
        return C2O_EINVAL;
    if (a->family != C2O_AF_INET)
        return C2O_EAFNOSUPPORT;
    uint32_t extra = a->scope | a->flow | a->pad;
    for (int i = 4; i < 16; i++)
        extra |= a->addr[i];
    if (extra)
        return C2O_EINVAL;
    *out = net_addr4((uint32_t)a->addr[0] << 24 | (uint32_t)a->addr[1] << 16 | (uint32_t)a->addr[2] << 8 | a->addr[3]);
    *port = a->port;
    return 0;
}

void netabi_addr_out(const struct net_addr *a, uint16_t port, struct c2o_sockaddr *out)
{
    uint32_t v = a->u.v4;
    *out = (struct c2o_sockaddr){ .family = C2O_AF_INET, .port = port,
                                  .addr = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v } };
}

int netabi_sock_ok(unsigned max, unsigned all, unsigned proc, unsigned user, int admin)
{
    if (admin)
        return all < max;
    /* 1/8 is NET_ADMIN's. Of the other 7/8 one user gets 3/8: two who take
     * all they can leave 1/8 to the rest. */
    return proc < C2O_SOCK_PROC && user < max * C2O_SOCK_USER / NET_SOCK_MAX && all < max - max / 8;
}

void netabi_ifname(int ifindex, char out[16])
{
    for (int i = 0; i < 16; i++)
        out[i] = 0;
    int lo = ifindex == NET_LOOPBACK;
    const char *base = lo ? "lo" : "net";
    int n = 0;
    while (base[n]) {
        out[n] = base[n];
        n++;
    }
    out[n] = (char)('0' + (lo ? 0 : (ifindex - 2) % 10));
}

/* A number of at most max at *p, which must not run into end. */
static int number(const char **p, const char *end, unsigned max, unsigned *out)
{
    unsigned v = 0;
    const char *s = *p;
    while (s < end && *s >= '0' && *s <= '9') {
        v = v * 10 + (unsigned)(*s++ - '0');
        if (v > max)
            return -1;
    }
    if (s == *p)
        return -1;
    *p = s;
    *out = v;
    return 0;
}

static int dotted(const char **p, const char *end, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned b;
        if (i) {
            if (*p >= end || **p != '.')
                return -1;
            ++*p;
        }
        if (number(p, end, 255, &b))
            return -1;
        v = v << 8 | b;
    }
    *out = v;
    return 0;
}

int netabi_boot_option(const char *args, uint32_t len, struct netabi_boot *out)
{
    static const char key[] = "c2o.net=";
    const uint32_t k = sizeof(key) - 1;
    uint32_t n = 0;
    while (n < len && args[n])
        n++;
    for (uint32_t i = 0; i + k <= n; i++) {
        uint32_t m = 0;
        while (m < k && args[i + m] == key[m])
            m++;
        if (m < k || (i && args[i - 1] != ' '))
            continue;
        const char *p = args + i + k, *end = p;
        while (end < args + n && *end != ' ')
            end++;
        struct netabi_boot b = { 0 };
        if (dotted(&p, end, &b.addr) || p >= end || *p++ != '/' || number(&p, end, 32, &b.prefix) || !b.prefix)
            return -1;
        if (p < end && (*p++ != ',' || dotted(&p, end, &b.gateway) || p != end))
            return -1;
        *out = b;
        return 1;
    }
    return 0;
}

void netabi_link_news(struct netabi_link *l) { l->news = 1; }

uint64_t netabi_link_next(const struct netabi_link *l)
{
    const uint64_t credit = (NETABI_LINK_BURST - 1) * NETABI_LINK_MS;
    return !l->news ? NET_NEVER : l->paid > credit ? l->paid - credit : 0;
}

int netabi_link_tell(struct netabi_link *l, uint64_t now)
{
    if (!l->news || now < netabi_link_next(l))
        return 0;
    l->news = 0;
    l->paid = (l->paid > now ? l->paid : now) + NETABI_LINK_MS;
    return 1;
}
