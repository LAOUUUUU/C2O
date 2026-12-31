/* c2o net: what the network looks like, ping, TCP connections (N1, N2b,
 * decisions 034 and 037), and their short names netinfo, ping and nc. Needs
 * no privilege. Our own code. */
#include "run.h"
#include "nets.h"

static void address(struct cmd_out *o, const struct c2o_sockaddr *a) {
    for (int i = 0; i < 4; i++) {
        if (i) cmd_put(o, ".");
        cmd_num(o, a->addr[i]);
    }
}

/* ---- the state of things ---- */

#define COUNTERS 160
static struct c2o_netcount count[COUNTERS];

static void prefixed(struct cmd_out *o, const struct c2o_sockaddr *a, uint32_t prefix) {
    address(o, a);
    cmd_put(o, "/");
    cmd_num(o, prefix);
}
/* The interface's name, in i. */
static const char *name_of(uint32_t ifindex, struct c2o_netif *i) {
    *i = (struct c2o_netif){ .ifindex = ifindex };
    return sys_net_config(C2O_NET_IF_GET, i, sizeof *i) || i->ifindex != ifindex ? "?" : i->name;
}
/* 52:54:00:12:34:56, or "" when it has none or we may not know it. */
static const char *mac_of(const struct c2o_netif *i, char out[18]) {
    static const char hex[] = "0123456789abcdef";
    int any = 0;
    for (int k = 0; k < 6; k++) {
        any |= i->mac[k];
        out[3 * k] = hex[i->mac[k] >> 4];
        out[3 * k + 1] = hex[i->mac[k] & 15];
        out[3 * k + 2] = ':';
    }
    out[any ? 17 : 0] = 0;
    return out;
}

/* The first thing that went wrong (e: what ended a list, where ENOENT is
 * just its end), and which part of the answer it was. */
struct wrong { long e; const char *part; };
static void note(struct wrong *w, long e, const char *part) {
    if (e == C2O_ENOENT || w->e) return;
    w->e = e;
    w->part = part;
}

static struct wrong net_text(struct cmd_run *r, int all) {
    struct wrong w = { 0, 0 };
    struct cmd_out *o = r->o;
    struct c2o_netif i = { .ifindex = 1 }, of;
    char mac[18];
    long e;
    for (; !(e = sys_net_config(C2O_NET_IF_GET, &i, sizeof i)); i.ifindex++) {
        cmd_text(o, i.name);
        cmd_put(o, i.flags & C2O_IF_UP ? ": up" : ": down");
        if (!(i.flags & C2O_IF_LINK)) cmd_put(o, ", no link");
        cmd_put(o, ", MTU ");
        cmd_num(o, i.mtu);
        if (i.driver[0]) cmd_put(o, ", ");
        cmd_text(o, i.driver);
        if (*mac_of(&i, mac)) cmd_put(o, ", ");
        cmd_put(o, mac);
        cmd_put(o, "\n");
        struct c2o_netaddr a = { .ifindex = i.ifindex };
        for (; !(e = sys_net_config(C2O_NET_ADDR_GET, &a, sizeof a)); a.n++) {
            cmd_put(o, "  address ");
            prefixed(o, &a.addr, a.prefix);
            cmd_put(o, "\n");
        }
        if (!r->old) note(&w, e, "addresses");             /* netinfo never said so */
    }
    note(&w, e, r->old ? 0 : "interfaces");
    if (r->old && w.e) return w;
    struct c2o_netroute t = { 0 };
    for (; !(e = sys_net_config(C2O_NET_ROUTE_GET, &t, sizeof t)); t.n++) {
        cmd_put(o, "route ");
        prefixed(o, &t.dst, t.prefix);
        if (t.gateway.family) {
            cmd_put(o, " by ");
            address(o, &t.gateway);
        }
        cmd_put(o, " on ");
        cmd_text(o, name_of(t.ifindex, &of));
        if (t.metric) {
            cmd_put(o, ", metric ");
            cmd_num(o, t.metric);
        }
        cmd_put(o, "\n");
    }
    if (!r->old) note(&w, e, "routes");
    long n = sys_net_config(C2O_NET_COUNTERS, count, sizeof count);
    for (long k = 0; k < n && k < COUNTERS; k++) {
        if (!count[k].value && !all) continue;
        cmd_put(o, count[k].name);
        cmd_put(o, " ");
        cmd_num(o, count[k].value);
        cmd_put(o, "\n");
    }
    if (n < 0 && n != C2O_EPRIV) note(&w, n, "counters");
    return w;
}

static void json_address(struct cmd_json *j, const char *key, const struct c2o_sockaddr *a) {
    char s[4 * 4 + 1 + CMD_NUM];
    size_t n = 0;
    for (int i = 0; i < 4; i++) {
        if (i) s[n++] = '.';
        n += strlen(cmd_dec(s + n, a->addr[i]));
    }
    cmd_json_str(j, key, s);
}

/* The same as JSON. Every counter is there, also those that are 0; null
 * for who may not see them. The object is always whole; what went wrong is
 * for after it. */
static struct wrong net_json(struct cmd_run *r) {
    struct wrong w = { 0, 0 };
    struct cmd_json j;
    struct c2o_netif i = { .ifindex = 1 }, of;
    char mac[18];
    long e;
    cmd_json_start(&j, r->o, "c2o.net/1");
    cmd_json_list(&j, "interfaces");
    for (; !(e = sys_net_config(C2O_NET_IF_GET, &i, sizeof i)); i.ifindex++) {
        cmd_json_object(&j, 0);
        cmd_json_str(&j, "name", i.name);
        cmd_json_bool(&j, "up", (i.flags & C2O_IF_UP) != 0);
        cmd_json_bool(&j, "link", (i.flags & C2O_IF_LINK) != 0);
        cmd_json_num(&j, "mtu_bytes", i.mtu);
        if (i.driver[0]) cmd_json_str(&j, "driver", i.driver);
        else cmd_json_null(&j, "driver");
        if (*mac_of(&i, mac)) cmd_json_str(&j, "mac", mac);
        else cmd_json_null(&j, "mac");
        cmd_json_list(&j, "addresses");
        struct c2o_netaddr a = { .ifindex = i.ifindex };
        for (; !(e = sys_net_config(C2O_NET_ADDR_GET, &a, sizeof a)); a.n++) {
            cmd_json_object(&j, 0);
            json_address(&j, "address", &a.addr);
            cmd_json_num(&j, "prefix", a.prefix);
            cmd_json_close(&j);
        }
        note(&w, e, "addresses");
        cmd_json_close(&j);
        cmd_json_close(&j);
    }
    note(&w, e, "interfaces");
    cmd_json_close(&j);
    cmd_json_list(&j, "routes");
    struct c2o_netroute t = { 0 };
    for (; !(e = sys_net_config(C2O_NET_ROUTE_GET, &t, sizeof t)); t.n++) {
        cmd_json_object(&j, 0);
        json_address(&j, "destination", &t.dst);
        cmd_json_num(&j, "prefix", t.prefix);
        if (t.gateway.family) json_address(&j, "gateway", &t.gateway);
        else cmd_json_null(&j, "gateway");
        cmd_json_str(&j, "interface", name_of(t.ifindex, &of));
        cmd_json_num(&j, "metric", t.metric);
        cmd_json_close(&j);
    }
    note(&w, e, "routes");
    cmd_json_close(&j);
    long n = sys_net_config(C2O_NET_COUNTERS, count, sizeof count);
    if (n == C2O_EPRIV) {
        cmd_json_null(&j, "counters");
    } else if (n < 0) {
        note(&w, n, "counters");
    } else {
        cmd_json_object(&j, "counters");
        for (long k = 0; k < n && k < COUNTERS; k++) cmd_json_num(&j, count[k].name, count[k].value);
    }
    cmd_json_end(&j);
    return w;
}

int run_net(struct cmd_run *r) {
    struct wrong w = r->json ? net_json(r) : net_text(r, r->given & 1);
    return w.e ? trouble(r, CMD_NET, w.part, w.e) : 0;
}

int old_netinfo(struct cmd_run *r, int argc, char **argv) {
    struct wrong w = net_text(r, argc > 1 && !strcmp(argv[1], "-a"));
    return w.e ? trouble(r, CMD_NET, w.part, w.e) : 0;
}

/* ---- ping ---- */

#define MAX_BYTES 65000
#define WAIT_NS 1000000000ull                              /* for the last answer */

struct ping { unsigned long count, bytes, every; };
/* Pages nobody touches cost nothing: only a ping has these in memory, and
 * only as much of them as it uses. */
static uint8_t ping_out[MAX_BYTES], ping_in[MAX_BYTES];

static void milliseconds(struct cmd_out *o, uint64_t ns) {
    uint64_t us = ns / 1000;
    char d[4] = { (char)('0' + us / 100 % 10), (char)('0' + us / 10 % 10), (char)('0' + us % 10), 0 };
    cmd_num(o, us / 1000);
    cmd_put(o, ".");
    cmd_put(o, d);
    cmd_put(o, " ms");
}

static int ping(struct cmd_run *r, const struct c2o_sockaddr *to, const char *typed, const struct ping *p) {
    struct cmd_out *o = r->o;
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, 0);
    if (fd < 0) return trouble(r, CMD_NET, "socket", fd);
    long e = sys_connect(fd, to, sizeof *to);
    if (e) return trouble(r, CMD_NET, typed, e);
    for (unsigned long i = 0; i < p->bytes; i++) ping_out[i] = (uint8_t)(i * 7 + 1);
    cmd_put(o, "ping ");
    address(o, to);
    cmd_put(o, ": ");
    cmd_num(o, p->bytes);
    cmd_put(o, " bytes\n");

    uint64_t next = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC), first = next, best = ~0ull, worst = 0, sum = 0;
    unsigned long sent = 0, got = 0;
    int last = 1;                                          /* what to end with if nothing came back */
    while (sent < p->count || got < sent) {
        uint64_t now = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC);
        if (sent < p->count && now >= next) {
            struct c2o_sockaddr d = *to;
            d.port = (uint16_t)(sent + 1);                 /* the sequence number */
            if (p->bytes >= 8) memcpy(ping_out, &now, 8);  /* comes back with the answer */
            struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)ping_out, .len = p->bytes,
                                     .addr = (uint64_t)(uintptr_t)&d, .addr_len = sizeof d };
            e = sys_send_batch(fd, &m, 1, 0);
            sent++;
            if (e < 0) last = trouble(r, CMD_NET, "send", e);
            next = sent < p->count ? now + p->every * 1000000ull : now + WAIT_NS;
        }
        cmd_flush(o);                                      /* seen now, not when the buffer is full */
        struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)fd, 0, 0, 0 };
        e = sys_wait_many(&w, 1, next, 0);
        if (e < 0) return trouble(r, CMD_NET, "wait", e);
        if (!e) {
            if (sent == p->count) break;                   /* the last ones aren't coming */
            continue;
        }
        struct c2o_sockaddr from;
        struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)ping_in, .len = sizeof ping_in,
                                 .addr = (uint64_t)(uintptr_t)&from, .addr_len = sizeof from };
        e = sys_recv_batch(fd, &m, 1, C2O_MSG_DONTWAIT);
        now = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC);
        if (e == C2O_EAGAIN) continue;
        if (e < 0) {                                       /* a router said no */
            last = trouble(r, CMD_NET, r->old ? 0 : typed, e);
            if (sent == p->count) break;
            continue;
        }
        got++;
        cmd_num(o, m.done);
        cmd_put(o, " bytes from ");
        address(o, &from);
        cmd_put(o, ": seq ");
        cmd_num(o, from.port);
        cmd_put(o, " ttl ");
        cmd_num(o, m.ttl);
        size_t skip = p->bytes >= 8 ? 8 : 0;
        if (m.done != p->bytes || memcmp(ping_in + skip, ping_out + skip, p->bytes - skip)) cmd_put(o, " (not what was sent)");
        if (skip) {
            uint64_t t;
            memcpy(&t, ping_in, 8);
            if (t >= first && t <= now) {
                t = now - t;
                cmd_put(o, " time ");
                milliseconds(o, t);
                sum += t;
                if (t < best) best = t;
                if (t > worst) worst = t;
            }
        }
        cmd_put(o, "\n");
    }
    cmd_num(o, sent);
    cmd_put(o, " sent, ");
    cmd_num(o, got);
    cmd_put(o, " came back");
    if (worst) {
        cmd_put(o, ", fastest ");
        milliseconds(o, best);
        cmd_put(o, ", mean ");
        milliseconds(o, sum / got);
        cmd_put(o, ", slowest ");
        milliseconds(o, worst);
    }
    cmd_put(o, "\n");
    return got ? 0 : last;
}

/* HOST as typed. There are no names yet (DNS). */
static int host(struct cmd_run *r, const char *s, struct c2o_sockaddr *out) {
    if (!net_parse(s, out)) return 0;
    return cmd_fail(r, CMD_USAGE, "Give four numbers, like 10.0.2.2: names don't work yet.", "'", s,
                    "' isn't an address", CMD_END);
}
static int port(struct cmd_run *r, const char *s, struct c2o_sockaddr *out) {
    uint64_t v;
    if (cmd_number(s, 65535, &v) || !v)
        return cmd_fail(r, CMD_USAGE, 0, "PORT is a number from 1 to 65535, not '", s, "'", CMD_END);
    out->port = (uint16_t)v;
    return 0;
}

int run_ping(struct cmd_run *r) {
    struct ping p = { r->given & 1 ? r->val[0] : 4, r->given & 2 ? r->val[1] : 56, r->given & 4 ? r->val[2] : 1000 };
    struct c2o_sockaddr to;
    int e = host(r, r->argv[0], &to);
    return e ? e : ping(r, &to, r->argv[0], &p);
}

static int ping_usage(struct cmd_run *r) {
    cmd_put(r->o, "usage: ping [-c count] [-s bytes] [-i ms] address\n");
    return 2;
}
int old_ping(struct cmd_run *r, int argc, char **argv) {
    struct ping p = { 4, 56, 1000 };
    struct c2o_sockaddr to;
    const char *typed = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] && !a[2] && i + 1 < argc) {
            const char *v = argv[++i];
            unsigned long *n = a[1] == 'c' ? &p.count : a[1] == 's' ? &p.bytes : a[1] == 'i' ? &p.every : 0;
            if (!n || net_number(&v, a[1] == 's' ? MAX_BYTES : 1000000, n) || *v) return ping_usage(r);
        } else if (typed || net_parse(a, &to)) {
            return ping_usage(r);
        } else {
            typed = a;
        }
    }
    if (!typed || !p.count) return ping_usage(r);
    return ping(r, &to, typed, &p);
}

/* ---- a TCP connection for the shell and for pipes ----
 * What comes in on fd 0 goes out, what arrives goes to fd 1. The end of
 * fd 0 ends our side of the connection only; it is over when the other one
 * ends, too. */

static char tcp_out[16384], tcp_in[16384];

/* Is fd 1 a screen? Then what a stranger sends is cleaned first. A pipe, a
 * file or a disk gets the bytes as they came. A terminal that is open only
 * for writing doesn't say what it is: the console is known by its number. */
static int to_screen(void) {
    struct c2o_statx out, con;
    if (is_terminal(1)) return 1;
    return !sys_fstatx(1, &out) && out.type == C2O_T_DEV && !sys_statx(P("/dev/console"), 0, &con) &&
           out.dev == con.dev && out.ino == con.ino;
}

static int talk(struct cmd_run *r, long fd) {
    struct cmd_clean clean = { { 0 }, 0 };
    int screen = to_screen();
    long e;
    /* One wait for both ways. What can't go out yet waits here, and nothing
     * more is read from fd 0 until it is gone. */
    size_t have = 0, at = 0;
    for (int open = 1, more = 1; more;) {
        struct c2o_wait w[2] = { { C2O_WAIT_FD, C2O_WAIT_READ | (have ? C2O_WAIT_WRITE : 0), (uint64_t)fd, 0, 0, 0 },
                                 { C2O_WAIT_FD, C2O_WAIT_READ, 0, 0, 0, 0 } };
        e = sys_wait_many(w, open && !have ? 2 : 1, ~0ull, 0);
        if (e < 0) return trouble(r, CMD_NET, "wait", e);
        if (w[0].got & C2O_WAIT_READ) {
            e = sys_read((int)fd, tcp_in, sizeof tcp_in);
            if (e < 0) return trouble(r, CMD_NET, "receive", e);
            more = e > 0;
            if (screen) {
                cmd_clean_more(&clean, r->o, tcp_in, (size_t)e);
                cmd_flush(r->o);                           /* half a line is shown, too */
            } else if (net_write_all(1, tcp_in, (size_t)e)) {
                r->o->failed = 1;
            }
            if (r->o->failed) return 0;                    /* cmd_main says so, and ends with 1 */
        }
        if (w[1].got && open && !have) {
            e = sys_read(0, tcp_out, sizeof tcp_out);
            have = e > 0 ? (size_t)e : 0;
            at = 0;
            if (!have) {
                open = 0;
                sys_shutdown(fd, C2O_SHUT_WR);
            }
        }
        if (have) {
            struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)(tcp_out + at), .len = have };
            e = sys_send_batch(fd, &m, 1, C2O_MSG_DONTWAIT);
            if (e < 0 && e != C2O_EAGAIN) return trouble(r, CMD_NET, "send", e);
            if (e > 0) {
                have -= m.done;
                at += m.done;
            }
        }
    }
    cmd_clean_end(&clean, r->o);
    return 0;
}

static int connect_to(struct cmd_run *r, const struct c2o_sockaddr *a, const char *what) {
    long fd = net_dial(a, ~0ull);
    return fd < 0 ? trouble(r, CMD_NET, what, fd) : talk(r, fd);
}
static int listen_on(struct cmd_run *r, const struct c2o_sockaddr *a, const char *listen, const char *accept) {
    long s = net_serve(a, 1);
    if (s < 0) return trouble(r, CMD_NET, listen, s);
    long fd = sys_accept(s, 0, 0, 0, 0);
    sys_close(s);
    return fd < 0 ? trouble(r, CMD_NET, accept, fd) : talk(r, fd);
}

int run_connect(struct cmd_run *r) {
    struct c2o_sockaddr a;
    int e = host(r, r->argv[0], &a);
    if (!e) e = port(r, r->argv[1], &a);
    return e ? e : connect_to(r, &a, r->argv[0]);
}
int run_listen(struct cmd_run *r) {
    struct c2o_sockaddr a = net_v4(0, 0, 0, 0, 0);
    int e = port(r, r->argv[0], &a);
    return e ? e : listen_on(r, &a, r->argv[0], r->argv[0]);
}

int old_nc(struct cmd_run *r, int argc, char **argv) {
    struct c2o_sockaddr a;
    int l = argc == 3 && !strcmp(argv[1], "-l");
    if (argc != 3 || net_parse_port(l ? "0.0.0.0" : argv[1], argv[2], &a)) {
        cmd_put(r->o, "usage: nc address port, or nc -l port\n");
        return 2;
    }
    return l ? listen_on(r, &a, "listen", "accept") : connect_to(r, &a, "connect");
}
