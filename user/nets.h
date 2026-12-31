/* What the network's programs share: addresses from text, and the short way
 * to a TCP connection (N2b).
 * Our own code. */
#ifndef C2O_NETS_H
#define C2O_NETS_H
#include "c2o.h"

static inline struct c2o_sockaddr net_v4(unsigned a, unsigned b, unsigned c, unsigned d, unsigned port) {
    struct c2o_sockaddr s = { .family = C2O_AF_INET, .port = (uint16_t)port,
                              .addr = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d } };
    return s;
}

/* A decimal number of at most max at *s: 0 and *s after it, or -1. */
static inline int net_number(const char **s, unsigned long max, unsigned long *out) {
    const char *p = *s;
    unsigned long v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (unsigned long)(*p++ - '0');
        if (v > max) return -1;
    }
    if (p == *s) return -1;
    *s = p;
    *out = v;
    return 0;
}

/* "10.0.2.2" as a whole word: 0 or -1. */
static inline int net_parse(const char *s, struct c2o_sockaddr *out) {
    struct c2o_sockaddr a = net_v4(0, 0, 0, 0, 0);
    for (int i = 0; i < 4; i++) {
        unsigned long v;
        if (i && *s++ != '.') return -1;
        if (net_number(&s, 255, &v)) return -1;
        a.addr[i] = (uint8_t)v;
    }
    if (*s) return -1;
    *out = a;
    return 0;
}

/* The same, and a port behind it as the next word. */
static inline int net_parse_port(const char *s, const char *port, struct c2o_sockaddr *out) {
    unsigned long p;
    if (net_parse(s, out) || net_number(&port, 65535, &p) || *port) return -1;
    out->port = (uint16_t)p;
    return 0;
}

/* A connection to a: its fd, or an error. deadline: monotonic ns, ~0 = as
 * long as TCP tries (about 3 minutes). */
static inline long net_dial(const struct c2o_sockaddr *a, uint64_t deadline) {
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_STREAM, 0, 0);
    if (fd < 0) return fd;
    long r = sys_connect_until(fd, a, sizeof *a, C2O_MSG_DEADLINE, deadline);
    if (r) sys_close(fd);
    return r ? r : fd;
}

/* A listener on a (address 0.0.0.0: every one of ours): its fd, or an error. */
static inline long net_serve(const struct c2o_sockaddr *a, long backlog) {
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_STREAM, 0, 0);
    if (fd < 0) return fd;
    long r = sys_bind(fd, a, sizeof *a);
    if (!r) r = sys_listen(fd, backlog);
    if (r) sys_close(fd);
    return r ? r : fd;
}

/* All n bytes (one write takes at most C2O_IO_MAX): 0 or an error. Pipes and
 * files, too. */
static inline long net_write_all(long fd, const void *b, size_t n) {
    const char *p = b;
    while (n) {
        long r = sys_write((int)fd, p, n);
        if (r <= 0) return r ? r : C2O_EPIPE;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}
#endif
