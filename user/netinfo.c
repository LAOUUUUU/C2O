/* netinfo: the interfaces, their addresses, the routes and, for an
 * administrator, the counters that aren't 0 (netinfo -a: all of them). N1,
 * decision 034. Our own code. */
#include "nets.h"

#define MAX_COUNTERS 128
static struct c2o_netcount c[MAX_COUNTERS];

static void prefixed(const struct c2o_sockaddr *a, uint32_t prefix) {
    net_print(a);
    print("/");
    print_num(prefix);
}

static void name_of(uint32_t ifindex) {
    struct c2o_netif i = { .ifindex = ifindex };
    if (sys_net_config(C2O_NET_IF_GET, &i, sizeof i) || i.ifindex != ifindex) print("?");
    else print(i.name);
}

int main(int argc, char **argv) {
    int all = argc > 1 && !strcmp(argv[1], "-a");
    struct c2o_netif i = { .ifindex = 1 };
    long r;
    for (; !(r = sys_net_config(C2O_NET_IF_GET, &i, sizeof i)); i.ifindex++) {
        print(i.name);
        print(i.flags & C2O_IF_UP ? ": up" : ": down");
        if (!(i.flags & C2O_IF_LINK)) print(", no link");
        print(", MTU ");
        print_num(i.mtu);
        if (i.driver[0]) {
            print(", ");
            print(i.driver);
        }
        int mac = 0;
        for (int k = 0; k < 6; k++) mac |= i.mac[k];
        for (int k = 0; mac && k < 6; k++) {
            static const char hex[] = "0123456789abcdef";
            char b[4] = { k ? ':' : ' ', hex[i.mac[k] >> 4], hex[i.mac[k] & 15], 0 };
            if (!k) print(",");
            print(b);
        }
        print("\n");
        struct c2o_netaddr a = { .ifindex = i.ifindex };
        for (; !sys_net_config(C2O_NET_ADDR_GET, &a, sizeof a); a.n++) {
            print("  address ");
            prefixed(&a.addr, a.prefix);
            print("\n");
        }
    }
    if (r != C2O_ENOENT) {
        print("netinfo: ");
        print(net_err(r));
        print("\n");
        return 1;
    }
    struct c2o_netroute t = { 0 };
    for (; !sys_net_config(C2O_NET_ROUTE_GET, &t, sizeof t); t.n++) {
        print("route ");
        prefixed(&t.dst, t.prefix);
        if (t.gateway.family) {
            print(" by ");
            net_print(&t.gateway);
        }
        print(" on ");
        name_of(t.ifindex);
        if (t.metric) {
            print(", metric ");
            print_num(t.metric);
        }
        print("\n");
    }
    r = sys_net_config(C2O_NET_COUNTERS, c, sizeof c);
    if (r == C2O_EPRIV) return 0;
    if (r < 0) {
        print("netinfo: counters: ");
        print(net_err(r));
        print("\n");
        return 1;
    }
    for (long k = 0; k < r && k < MAX_COUNTERS; k++) {
        if (!c[k].value && !all) continue;
        print(c[k].name);
        print(" ");
        print_num((long)c[k].value);
        print("\n");
    }
    return 0;
}
