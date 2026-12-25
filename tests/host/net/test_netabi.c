/* netabi.c: errors, addresses, names and the boot option. Our own code. */
#include <stdlib.h>
#include "check.h"
#include "net_tcp.h"
#include "netabi.h"

static int opt(const char *s, struct netabi_boot *b)
{
    /* exactly sized, so that reading past the end is seen */
    size_t n = strlen(s);
    char *c = malloc(n ? n : 1);
    memcpy(c, s, n);
    int r = netabi_boot_option(c, (uint32_t)n, b);
    free(c);
    return r;
}

/* A cable's news: at once while they are rare, at most one a second from a
 * device that never stops, and the last word always. */
static void link_news(void)
{
    struct netabi_link l = { 0 };
    CHECK(netabi_link_next(&l) == NET_NEVER && !netabi_link_tell(&l, 0));
    /* somebody pulls it and puts it back, twice: no wait */
    uint64_t t = 5000;
    for (int i = 0; i < NETABI_LINK_BURST; i++, t += 10) {
        netabi_link_news(&l);
        CHECK(netabi_link_next(&l) <= t && netabi_link_tell(&l, t));
        CHECK(!netabi_link_tell(&l, t) && netabi_link_next(&l) == NET_NEVER);     /* told once */
    }
    /* one more: late, but not never, and with nothing else happening */
    netabi_link_news(&l);
    uint64_t due = netabi_link_next(&l);
    CHECK(due > t && due <= 5000 + NETABI_LINK_MS);
    CHECK(!netabi_link_tell(&l, due - 1) && netabi_link_tell(&l, due) && !netabi_link_tell(&l, due + 9999999));
    /* news without end for a minute */
    int told = 0;
    uint64_t from = due + 1000000, last = 0;
    for (t = from; t < from + 60000; t++) {
        netabi_link_news(&l);
        if (netabi_link_tell(&l, t)) {
            CHECK(told <= NETABI_LINK_BURST || t - last == NETABI_LINK_MS);
            told++;
            last = t;
        }
    }
    CHECK(told >= 60 && told <= 60 + NETABI_LINK_BURST);
    CHECK(netabi_link_next(&l) == last + NETABI_LINK_MS);       /* the last of them is still to come */
    CHECK(netabi_link_tell(&l, last + NETABI_LINK_MS) && netabi_link_next(&l) == NET_NEVER);
}

int main(void)
{
    link_news();
    /* every core error has a code of its own */
    int seen[64] = { 0 };
    CHECK(netabi_err(NET_OK) == 0);
    for (int e = NET_EINVAL; e >= NET_EPIPE; e--) {
        int c = netabi_err(e);
        CHECK(c < 0 && c > -64);
        CHECK(!seen[-c]++);
    }
    CHECK(netabi_err(NET_EMSGSIZE) == C2O_EMSGSIZE && netabi_err(NET_ECONNREFUSED) == C2O_ECONNREFUSED);
    CHECK(netabi_err(NET_EHOSTUNREACH) == C2O_EHOSTUNREACH && netabi_err(NET_ENETUNREACH) == C2O_ENETUNREACH);
    CHECK(netabi_err(NET_EINPROGRESS) == C2O_EINPROGRESS && netabi_err(NET_EALREADY) == C2O_EALREADY);
    CHECK(netabi_err(NET_EISCONN) == C2O_EISCONN && netabi_err(NET_ECONNRESET) == C2O_ECONNRESET);
    CHECK(netabi_err(NET_ETIMEDOUT) == C2O_ETIMEDOUT && netabi_err(NET_EPIPE) == C2O_EPIPE);
    CHECK(netabi_err(NET_EDQUOT) == C2O_EAGAIN);        /* a limit has one code, whoever sets it */
    CHECK(netabi_err(-99) == C2O_EINVAL);

    CHECK(sizeof(struct c2o_sockaddr) == 32 && sizeof(struct c2o_sockmsg) == 72 && sizeof(struct c2o_sockerr) == 40);
    CHECK(sizeof(struct c2o_netif) == 64 && sizeof(struct c2o_netaddr) == 48 && sizeof(struct c2o_netroute) == 88);
    CHECK(sizeof(struct c2o_netcount) == 32);
    struct c2o_sockaddr a = { .family = C2O_AF_INET, .port = 53, .addr = { 10, 0, 2, 15 } }, b;
    struct net_addr n;
    uint16_t port;
    CHECK(netabi_addr_in(&a, 32, &n, &port) == 0 && n.family == NET_AF_INET4 && n.u.v4 == 0x0a00020f && port == 53);
    netabi_addr_out(&n, port, &b);
    CHECK(!memcmp(&a, &b, sizeof(a)));
    CHECK(netabi_addr_in(&a, 31, &n, &port) == C2O_EINVAL && netabi_addr_in(&a, 33, &n, &port) == C2O_EINVAL);
    CHECK(netabi_addr_in(&a, 0, &n, &port) == C2O_EINVAL);
    a.family = C2O_AF_INET6;
    CHECK(netabi_addr_in(&a, 32, &n, &port) == C2O_EAFNOSUPPORT);
    a.family = C2O_AF_INET;
    for (size_t i = 4; i < 32; i++) {       /* every byte that must be 0 */
        if (i >= 8 && i < 12)
            continue;
        b = a;
        ((uint8_t *)&b)[i] = 1;
        CHECK(netabi_addr_in(&b, 32, &n, &port) == C2O_EINVAL);
    }

    char s[16];
    netabi_ifname(1, s);
    CHECK_STR(s, "lo0");
    netabi_ifname(2, s);
    CHECK_STR(s, "net0");
    netabi_ifname(8, s);
    CHECK_STR(s, "net6");

    struct netabi_boot o;
    CHECK(opt("c2o.net=10.0.2.15/24,10.0.2.2", &o) == 1 && o.addr == 0x0a00020f && o.prefix == 24
          && o.gateway == 0x0a000202);
    CHECK(opt("quiet c2o.net=192.168.255.1/32 c2o.test=x", &o) == 1 && o.addr == 0xc0a8ff01 && o.prefix == 32
          && !o.gateway);
    CHECK(opt("", &o) == 0 && opt("c2o.net", &o) == 0 && opt("xc2o.net=10.0.0.1/8", &o) == 0);
    static const char *const bad[] = {
        "c2o.net=", "c2o.net=10.0.2.15", "c2o.net=10.0.2.15/", "c2o.net=10.0.2.15/0", "c2o.net=10.0.2.15/33",
        "c2o.net=10.0.2/24", "c2o.net=10.0.2.256/24", "c2o.net=10.0.2.15/24,", "c2o.net=10.0.2.15/24,10.0.2",
        "c2o.net=10.0.2.15/24,10.0.2.2x", "c2o.net=10.0.2.15/24;10.0.2.2", "c2o.net=.0.2.15/24",
        "c2o.net=10.0.2.15/99999999999999999999", "c2o.net=1..2.3/4", "c2o.net=-1.2.3.4/5", "c2o.net=10.0.2.15 /24",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        o.addr = 7;
        CHECK(opt(bad[i], &o) == -1 && o.addr == 7);
        char longer[80];
        snprintf(longer, sizeof(longer), "a %s c2o.test=y", bad[i]);
        CHECK(opt(longer, &o) == -1);
    }
    /* sockets: 64 for a process, 96 for a user, 224 for everybody, 256 with
     * NET_ADMIN */
    CHECK(netabi_sock_ok(256, 0, 0, 0, 0) && netabi_sock_ok(256, 223, 63, 95, 0));
    CHECK(!netabi_sock_ok(256, 100, 64, 64, 0) && !netabi_sock_ok(256, 100, 0, 96, 0));
    CHECK(!netabi_sock_ok(256, 224, 0, 0, 0));
    CHECK(netabi_sock_ok(256, 224, 200, 200, 1) && netabi_sock_ok(256, 255, 255, 255, 1));
    CHECK(!netabi_sock_ok(256, 256, 0, 0, 1));
    /* a small machine's 98: in proportion, 36 and 86 */
    CHECK(netabi_sock_ok(98, 85, 35, 35, 0) && !netabi_sock_ok(98, 40, 36, 36, 0) && !netabi_sock_ok(98, 86, 0, 0, 0));
    CHECK(netabi_sock_ok(98, 97, 0, 0, 1) && !netabi_sock_ok(98, 98, 0, 0, 1));
    /* two users who take all they can leave a third a share, whatever max is */
    for (unsigned max = 16; max <= 256; max++) {
        unsigned all = 0;
        for (int who = 0; who < 2; who++)
            for (unsigned mine = 0; netabi_sock_ok(max, all, 0, mine, 0); mine++)
                all++;
        CHECK(all >= max / 2 && all < max - max / 8 && netabi_sock_ok(max, all, 0, 0, 0));
    }
    /* a NUL ends the arguments, as in the device tree */
    CHECK(netabi_boot_option("c2o.net=1.2.3.4/8\0junk", 22, &o) == 1 && o.addr == 0x01020304);
    CHECK_DONE("test_netabi");
}
