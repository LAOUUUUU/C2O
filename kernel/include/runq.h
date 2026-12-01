/* The scheduler's queues, as plain data structures (host-tested).
 * Run queue: FIFO; a node may be pinned to one CPU (pin >= 0) or run
 * anywhere (pin = -1). Sleep queue: sorted by deadline. Not locked: the
 * scheduler holds its lock around every call. */
#ifndef C2O_RUNQ_H
#define C2O_RUNQ_H
#include <stdint.h>

struct rq_node {
    struct rq_node *next;
    int pin;
};

struct runq {
    struct rq_node *head, *tail;
    unsigned count;
};

void runq_init(struct runq *q);
void runq_push(struct runq *q, struct rq_node *n);            /* at the back */
struct rq_node *runq_pop_for(struct runq *q, int cpu);        /* first one cpu may run, or 0 */
int runq_has_for(const struct runq *q, int cpu);
int runq_remove(struct runq *q, struct rq_node *n);           /* 0, or -1 if not queued */

struct sleep_node {
    struct sleep_node *next;
    uint64_t deadline;
};

struct sleepq {
    struct sleep_node *head;
};

void sleepq_init(struct sleepq *s);
/* Equal deadlines keep arrival order. */
void sleepq_add(struct sleepq *s, struct sleep_node *n, uint64_t deadline);
/* The earliest node with deadline <= now, removed; or 0. */
struct sleep_node *sleepq_pop_due(struct sleepq *s, uint64_t now);
int sleepq_remove(struct sleepq *s, struct sleep_node *n);    /* 0, or -1 if not there */
uint64_t sleepq_next_deadline(const struct sleepq *s);        /* ~0 if empty */
#endif
