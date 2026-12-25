/* Shared by the kernel's sockets, sock.c (the descriptors, the calls,
 * datagrams) and stream.c (TCP); nobody else includes it. Our own code. */
#ifndef C2O_SOCK_INT_H
#define C2O_SOCK_INT_H
#include "c2o_abi.h"
#include "kmutex.h"
#include "netabi.h"
#include "netk.h"
#include "net_tcp.h"
#include "thread.h"
#include "vfs.h"

struct sockfd {
    struct vnode v;
    struct net_sock *k;                 /* a datagram socket, or ... */
    struct net_tcp *t;                  /* ... a connection or a listener */
    struct waitq q;                     /* something may have changed, or no fd is left */
    const struct file *file;            /* its open file */
    uint32_t blocked;                   /* calls waiting in q, each with a reference to file (atomic) */
    int gone;                           /* only theirs are left (atomic) */
    int nonblock;                       /* atomic */
    uint8_t stream, echo;
    int owner;                          /* the pid that made it ... */
    uint32_t uid;                       /* ... and its user, whoever has it now ... */
    int admin;                          /* ... or a holder of NET_ADMIN: not in the user's count */
    uint64_t id;
    struct sockfd *next;
    /* TCP: one get at a time for each direction (net_tcp.h). Held from get to
     * put, while a program's memory is copied, and never while waiting. */
    struct kmutex rx, tx;
    int untold;                         /* a connect ended before it knew; the next one tells (atomic) */
};

/* How long a call may wait. */
struct sock_wait {
    int now;                            /* not at all */
    uint64_t until;                     /* counter ticks, 0: as long as it takes */
};

/* The rule for every call that may wait: read s->q's count, end when s->gone,
 * look, and only then this. 0: look again; or C2O_EAGAIN (it may not wait,
 * or no longer) or C2O_EINTR. */
long sock_block(struct sockfd *s, uint32_t seq, struct sock_wait *w);
/* For a call that could go on without waiting: 0, or C2O_EAGAIN (its deadline
 * has passed) or C2O_EINTR (a signal is there). */
long sock_pause(struct sockfd *s, const struct sock_wait *w);
static inline int sock_gone(struct sockfd *s) { return __atomic_load_n(&s->gone, __ATOMIC_SEQ_CST); }

/* stream.c */
long stream_open(struct sockfd *s);     /* s->t for s->uid */
long stream_connect(struct sockfd *s, const struct net_addr *a, uint16_t port, struct sock_wait *w);
/* The next connection, waiting for it. */
long stream_accept(struct sockfd *s, struct net_tcp **out, struct sock_wait *w);
/* n bytes of io on their way: how many, or an error if none went. more: text
 * follows at once. later: bytes went before in this call, so an error is for
 * the next one. */
long stream_send(struct sockfd *s, const struct iobuf *io, uint64_t n, int more, int later, struct sock_wait *w);
/* What went with "more" was the last after all: a short segment waits for
 * nothing. */
void stream_flush(struct sockfd *s);
/* What is there, up to n bytes, waiting for the first: 0 at the end. It goes
 * to the pieces in order. */
struct stream_piece { struct iobuf io; uint64_t n; };
long stream_recv(struct sockfd *s, const struct stream_piece *p, int np, int peek, struct sock_wait *w);
unsigned stream_ready(struct sockfd *s);        /* C2O_WAIT_* */
long stream_set(struct sockfd *s, uint64_t opt, uint32_t v);
long stream_get(struct sockfd *s, uint64_t opt, uint32_t *v);
void stream_info(struct sockfd *s, struct c2o_tcpinfo *out);
#endif
