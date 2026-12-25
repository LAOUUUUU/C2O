/* The network core in the kernel (N1, decision 034, docs/modules/net.md):
 * one stack, its lock, memory, time and random bytes, the thread that feeds
 * it, the interfaces, and what the system calls use.
 *
 * Locks: the stack's lock is a sleeping one (kmutex "net"), because work
 * under it copies and sums up to 64 KiB and must not hold off interrupts.
 * Taken before it: "sockets" (sock.c: the list of descriptors and its
 * limits, held while the core makes a socket); a stream socket's "socket read"
 * and "socket write" (held while a program's memory is copied, so a process's
 * vm_lock comes inside them). Taken inside it: only a driver's own
 * transmit lock. The heap (rank 35), a device's queues (45), the
 * scheduler (50) and the random generator (65) are used under it. It is
 * never taken with the VFS lock held, and never in an interrupt: a driver's
 * handler only calls netk_wake. */
#ifndef C2O_NETK_H
#define C2O_NETK_H
#include <stdint.h>
#include "fdt.h"
#include "net.h"
#include "netabi.h"
#ifdef __cplusplus
extern "C" {
#endif

struct netk_count { const char *name; volatile uint64_t n; };

/* A network device: the driver fills all but ifindex, before netk_start. */
struct netk_dev {
    const char *driver;                 /* "virtio-net" */
    uint32_t max_mtu;
    volatile int link;                  /* the cable is in */
    struct netabi_link news;            /* only the net thread */
    int ifindex;
    /* The net thread, without the stack's lock: hand at most budget frames
     * to net_input, free what was sent. 1: there may be more. */
    int (*poll)(struct netk_dev *d, int budget);
    struct netk_count *counts;
    int ncounts;
};

/* Boot, in this order: the stack; drivers add their devices; the c2o.net=
 * option and the thread. */
void netk_init(void);
int netk_dev_add(struct netk_dev *d, const struct net_ifconf *c);  /* 0 or -1; starts down, without addresses */
void netk_start(const struct fdt *f);
int virtio_net_start_all(void);         /* devices started */

struct net_stack *netk_stack(void);     /* 0 if there was no memory for it */
uint64_t netk_now(void);                /* ms, the core's time */
void netk_wake(void);                   /* any context: the thread has something to do */
void netk_kick(void);                   /* after calls into the core: a deadline may be nearer now */
/* The net thread (a driver's poll): the link came or went, or (up when it was
 * up) did both. Coming back announces the addresses again and forgets the
 * neighbours (the machine may be on another network now). C2O_IF_LINK follows
 * at once; the rest at most once a second when it never ends (netabi_link). */
void netk_link(struct netk_dev *d, int up);

/* The system calls (net_config; the sockets are in kernel/net/sock.c). */
struct process;
long netk_config(struct process *p, uint64_t op, uint64_t arg, uint64_t len);
long sock_create(struct process *p, uint64_t family, uint64_t type, uint64_t proto, uint64_t flags);
long sock_bind(struct process *p, long fd, uint64_t addr, uint64_t len);
long sock_connect(struct process *p, long fd, uint64_t addr, uint64_t len, uint64_t flags, uint64_t deadline);
long sock_listen(struct process *p, long fd, uint64_t backlog, uint64_t flags);
long sock_accept(struct process *p, long fd, uint64_t addr, uint64_t len, uint64_t flags, uint64_t deadline);
long sock_shutdown(struct process *p, long fd, uint64_t how);
long sock_send_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags, uint64_t deadline);
long sock_recv_batch(struct process *p, long fd, uint64_t msgs, uint64_t n, uint64_t flags, uint64_t deadline);
long sock_name(struct process *p, long fd, uint64_t which, uint64_t addr, uint64_t len);
long sock_opt(struct process *p, long fd, uint64_t opt, uint64_t buf, uint64_t len, uint64_t set);
unsigned sock_count(void);              /* open ones (tests) */

/* Boot tests (ktest_net.c): treat device i as if it had broken the rules. */
int virtio_net_test_kill(int i);
#ifdef __cplusplus
}
#endif
#endif
