/* ping [-c COUNT] [-s BYTES] [-i MS] ADDRESS: asks a host to answer and
 * times it. COUNT 4, BYTES 56, a question every 1000 ms unless told
 * otherwise. Ends with 0 if anything came back. Needs no privilege: an
 * ICMP echo socket (N1, decision 034). Our own code. */
#include "nets.h"

#define MAX_BYTES 65000
#define WAIT_NS 1000000000ull          /* for the last answer */

static uint8_t out[MAX_BYTES], in[MAX_BYTES];

static int usage(void) {
    print("usage: ping [-c count] [-s bytes] [-i ms] address\n");
    return 2;
}

static void print_ms(uint64_t ns) {
    uint64_t us = ns / 1000;
    print_num((long)(us / 1000));
    print(".");
    char d[4] = { (char)('0' + us / 100 % 10), (char)('0' + us / 10 % 10), (char)('0' + us % 10), 0 };
    print(d);
    print(" ms");
}

static int problem(const char *what, long e) {
    print("ping: ");
    print(what);
    print(": ");
    print(net_err(e));
    print("\n");
    return 1;
}

int main(int argc, char **argv) {
    unsigned long count = 4, bytes = 56, every = 1000;
    struct c2o_sockaddr to;
    int have = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] && !a[2] && i + 1 < argc) {
            const char *v = argv[++i];
            unsigned long *n = a[1] == 'c' ? &count : a[1] == 's' ? &bytes : a[1] == 'i' ? &every : 0;
            if (!n || net_number(&v, a[1] == 's' ? MAX_BYTES : 1000000, n) || *v) return usage();
        } else if (have || net_parse(a, &to)) {
            return usage();
        } else {
            have = 1;
        }
    }
    if (!have || !count) return usage();
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, 0);
    if (fd < 0) return problem("socket", fd);
    long r = sys_connect(fd, &to, sizeof to);
    if (r) return problem(argv[argc - 1], r);
    for (unsigned long i = 0; i < bytes; i++) out[i] = (uint8_t)(i * 7 + 1);
    print("ping ");
    net_print(&to);
    print(": ");
    print_num((long)bytes);
    print(" bytes\n");

    uint64_t next = sys_clock_ns(C2O_CLOCK_MONOTONIC), first = next, best = ~0ull, worst = 0, sum = 0;
    unsigned long sent = 0, got = 0;
    while (sent < count || got < sent) {
        uint64_t now = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC);
        if (sent < count && now >= next) {
            struct c2o_sockaddr d = to;
            d.port = (uint16_t)(sent + 1);             /* the sequence number */
            if (bytes >= 8) memcpy(out, &now, 8);      /* comes back with the answer */
            struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)out, .len = bytes, .addr = (uint64_t)(uintptr_t)&d,
                                     .addr_len = sizeof d };
            r = sys_send_batch(fd, &m, 1, 0);
            sent++;
            if (r < 0) problem("send", r);
            next = sent < count ? now + every * 1000000ull : now + WAIT_NS;
        }
        struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)fd, 0, 0, 0 };
        r = sys_wait_many(&w, 1, next, 0);
        if (r < 0) return problem("wait", r);
        if (!r) {
            if (sent == count) break;                  /* the last ones aren't coming */
            continue;
        }
        struct c2o_sockaddr from;
        struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)in, .len = sizeof in, .addr = (uint64_t)(uintptr_t)&from,
                                 .addr_len = sizeof from };
        r = sys_recv_batch(fd, &m, 1, C2O_MSG_DONTWAIT);
        now = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC);
        if (r == C2O_EAGAIN) continue;
        if (r < 0) {
            print("ping: ");
            print(net_err(r));
            print("\n");
            if (sent == count) break;
            continue;
        }
        got++;
        print_num((long)m.done);
        print(" bytes from ");
        net_print(&from);
        print(": seq ");
        print_num(from.port);
        print(" ttl ");
        print_num(m.ttl);
        size_t skip = bytes >= 8 ? 8 : 0;
        if (m.done != bytes || memcmp(in + skip, out + skip, bytes - skip)) print(" (not what was sent)");
        if (skip) {
            uint64_t t;
            memcpy(&t, in, 8);
            if (t >= first && t <= now) {
                t = now - t;
                print(" time ");
                print_ms(t);
                sum += t;
                if (t < best) best = t;
                if (t > worst) worst = t;
            }
        }
        print("\n");
    }
    print_num((long)sent);
    print(" sent, ");
    print_num((long)got);
    print(" came back");
    if (worst) {
        print(", fastest ");
        print_ms(best);
        print(", mean ");
        print_ms(sum / got);
        print(", slowest ");
        print_ms(worst);
    }
    print("\n");
    return got ? 0 : 1;
}
