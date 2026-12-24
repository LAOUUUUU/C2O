/* What ping, netinfo and nettest share: error texts, addresses as text.
 * Our own code. */
#ifndef C2O_NETS_H
#define C2O_NETS_H
#include "c2o.h"

static inline const char *net_err(long e) {
    switch (e) {
    case C2O_EADDRINUSE: return "address already in use";
    case C2O_EADDRNOTAVAIL: return "not an address of this machine";
    case C2O_ENETUNREACH: return "no route to that network";
    case C2O_EHOSTUNREACH: return "no route to that host, or it doesn't answer";
    case C2O_ECONNREFUSED: return "connection refused";
    case C2O_EDESTADDRREQ: return "no destination";
    case C2O_ENETDOWN: return "the network is down";
    case C2O_ENODEV: return "no such interface";
    case C2O_ENOTSOCK: return "not a socket";
    case C2O_EAFNOSUPPORT: return "address family not supported";
    case C2O_EPROTONOSUPPORT: return "protocol not supported";
    case C2O_ENOTCONN: return "not connected";
    case C2O_EPROTO: return "protocol error";
    case C2O_EMSGSIZE: return "message too big";
    case C2O_EPRIV: return "only an administrator may";
    case C2O_EACCES: return "permission denied";
    case C2O_EAGAIN: return "try again (a limit, or nothing there)";
    case C2O_ENOMEM: return "out of memory";
    case C2O_EINVAL: return "invalid argument";
    case C2O_EINTR: return "interrupted";
    default: return "error";
    }
}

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

static inline void net_print(const struct c2o_sockaddr *a) {
    for (int i = 0; i < 4; i++) {
        if (i) print(".");
        print_num(a->addr[i]);
    }
}
#endif
