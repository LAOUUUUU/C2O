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
    uint8_t timer;               /* K11b: part of a struct sched_timer, not of a thread */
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

/* K11b: how long urgent threads go first on a CPU: half of each window of
 * w counter ticks (windows start at multiples of w). Past that, normal
 * threads go first until the next one. */
struct urgent_budget {
    uint64_t window;             /* which window used belongs to */
    uint64_t used;
};
uint64_t ub_left(const struct urgent_budget *b, uint64_t w, uint64_t now);
uint64_t ub_end(const struct urgent_budget *b, uint64_t w, uint64_t now);   /* when the next window starts */
void ub_charge(struct urgent_budget *b, uint64_t w, uint64_t from, uint64_t to);

/* K11b: which CPU's timer is armed for the first sleeper. One CPU at a
 * time owns that deadline, so it costs one interrupt, not one per CPU.
 * The rule: at <= the sleep queue's first deadline, always (call want
 * after every add). A CPU whose deadline was taken over or removed fires
 * once for nothing. *mine is the calling CPU's own armed deadline, 0 for
 * none. Not locked (the scheduler's lock). */
struct wakearm {
    uint64_t at;                 /* ~0: nobody is armed */
    int cpu;
};
void wakearm_init(struct wakearm *w);
/* 1 if cpu must arm its timer for head (then *mine is head, or 1 for 0). */
int wakearm_want(struct wakearm *w, uint64_t head, int cpu, uint64_t *mine);
/* cpu's timer fired: drop its armed deadline if due. 1 if it was the
 * owner: it must call wakearm_want with the new first deadline. */
int wakearm_fired(struct wakearm *w, uint64_t now, int cpu, uint64_t *mine);
#endif
