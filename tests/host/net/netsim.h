/* netsim: several network core stacks joined by simulated links, on a
 * simulated clock. A link is a shared wire: what one end sends, every other
 * end gets, each copy lost, repeated, held back or delayed on its own, by a
 * seeded generator, so a run repeats exactly. Frames can be written to a
 * pcap file as they are sent. Our own code. */
#ifndef C2O_NETSIM_H
#define C2O_NETSIM_H
#include <stdio.h>
#include "net_test.h"

struct sim_link {
    unsigned loss, dup, reorder;    /* per thousand, per receiver */
    unsigned corrupt;               /* per thousand: one bit of an IPv4 datagram flipped; not of
                                     * fragments, where two flips can cancel in the checksum */
    unsigned delay_ms, jitter_ms;
    unsigned reorder_ms;            /* how long a reordered frame is held back */
    uint64_t bits_per_s;            /* 0: no limit */
    unsigned mtu;                   /* 0: no limit; longer frames vanish */
    unsigned mark;                  /* frames waiting from which on ECN-capable ones are marked CE; 0: never */
    unsigned ptb;                   /* an IP MTU: larger datagrams with DF get an ICMP answer and vanish, larger
                                     * ones without are let through (the router cuts them); 0: none */
    unsigned queue;                 /* full frames waiting for the wire before new ones are dropped; 0: 1000 */
};

#define SIM_NODES 6
#define SIM_PORTS 3
struct sim;
struct sim_port { struct sim *sim; int node, ifindex, link; uint64_t busy_until_us; };
struct sim_node { struct tenv e; struct net_stack *s; struct sim_port port[SIM_PORTS]; int nports; };
struct sim_ev;
struct sim {
    uint64_t now;                   /* ms */
    uint64_t us;                    /* the same clock in us: when the present frame arrived, at most now * 1000 */
    uint64_t rng, order;
    struct sim_node node[SIM_NODES];
    int nnodes;
    struct sim_link link[4];
    struct sim_ev *heap;
    size_t nev, cap;
    FILE *pcap;
    /* NULL, or asked about each frame before the dice are: 1 loses it. */
    int (*filter)(void *ctx, int from, const uint8_t *frame, uint32_t len);
    void *filter_ctx;
    uint64_t sent, lost, duplicated, reordered, corrupted, too_big, queue_drop, delivered;
};

void sim_init(struct sim *m, uint64_t seed);
int sim_node(struct sim *m);                        /* a new stack; its number */
int sim_node_with(struct sim *m, const struct net_config *cfg);
/* A new interface of the node on the link, up, with addr/prefix; MAC
 * 02:00:00:00:<node>:<ifindex>. Returns the ifindex. */
int sim_attach(struct sim *m, int node, int link, uint32_t addr, unsigned prefix, unsigned mtu);
int sim_pcap(struct sim *m, const char *path);      /* 0, or -1 */
void sim_run(struct sim *m, uint64_t ms);           /* that much time passes */
void sim_free(struct sim *m);                       /* also checks that nothing leaked */
int sim_failed(void);                               /* checks of netsim.c's own that failed: they count apart */
#endif
