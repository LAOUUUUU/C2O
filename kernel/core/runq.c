/* Run queue and sleep queue (see runq.h). Our own code. */
#include "runq.h"

void runq_init(struct runq *q) {
    q->head = q->tail = 0;
    q->count = 0;
}

void runq_push(struct runq *q, struct rq_node *n) {
    n->next = 0;
    if (q->tail) q->tail->next = n;
    else q->head = n;
    q->tail = n;
    q->count++;
}

static int eligible(const struct rq_node *n, int cpu) { return n->pin < 0 || n->pin == cpu; }

/* Unlink n, whose predecessor is prev (0 at the head). */
static void unlink_after(struct runq *q, struct rq_node *prev, struct rq_node *n) {
    if (prev) prev->next = n->next;
    else q->head = n->next;
    if (q->tail == n) q->tail = prev;
    n->next = 0;
    q->count--;
}

struct rq_node *runq_pop_for(struct runq *q, int cpu) {
    for (struct rq_node *prev = 0, *n = q->head; n; prev = n, n = n->next)
        if (eligible(n, cpu)) {
            unlink_after(q, prev, n);
            return n;
        }
    return 0;
}

int runq_has_for(const struct runq *q, int cpu) {
    for (const struct rq_node *n = q->head; n; n = n->next)
        if (eligible(n, cpu)) return 1;
    return 0;
}

int runq_remove(struct runq *q, struct rq_node *n) {
    for (struct rq_node *prev = 0, *m = q->head; m; prev = m, m = m->next)
        if (m == n) {
            unlink_after(q, prev, m);
            return 0;
        }
    return -1;
}

void sleepq_init(struct sleepq *s) { s->head = 0; }

void sleepq_add(struct sleepq *s, struct sleep_node *n, uint64_t deadline) {
    n->deadline = deadline;
    struct sleep_node **at = &s->head;
    while (*at && (*at)->deadline <= deadline) at = &(*at)->next;
    n->next = *at;
    *at = n;
}

struct sleep_node *sleepq_pop_due(struct sleepq *s, uint64_t now) {
    struct sleep_node *n = s->head;
    if (!n || n->deadline > now) return 0;
    s->head = n->next;
    n->next = 0;
    return n;
}

int sleepq_remove(struct sleepq *s, struct sleep_node *n) {
    for (struct sleep_node **at = &s->head; *at; at = &(*at)->next)
        if (*at == n) {
            *at = n->next;
            n->next = 0;
            return 0;
        }
    return -1;
}

uint64_t sleepq_next_deadline(const struct sleepq *s) { return s->head ? s->head->deadline : ~0ull; }

void wakearm_init(struct wakearm *w) {
    w->at = ~0ull;
    w->cpu = -1;
}

int wakearm_want(struct wakearm *w, uint64_t head, int cpu, uint64_t *mine) {
    if (!head) head = 1;           /* 0 is "none" in *mine */
    if (head >= w->at) return 0;   /* someone fires first (or nobody sleeps: ~0) */
    w->at = head;
    w->cpu = cpu;
    *mine = head;
    return 1;
}

int wakearm_fired(struct wakearm *w, uint64_t now, int cpu, uint64_t *mine) {
    if (!*mine || *mine > now) return 0;
    *mine = 0;
    if (w->cpu != cpu) return 0;
    wakearm_init(w);
    return 1;
}

uint64_t ub_left(const struct urgent_budget *b, uint64_t w, uint64_t now) {
    uint64_t used = now / w == b->window ? b->used : 0;
    return used < w / 2 ? w / 2 - used : 0;
}

uint64_t ub_end(const struct urgent_budget *b, uint64_t w, uint64_t now) {
    (void)b;
    return (now / w + 1) * w;
}

void ub_charge(struct urgent_budget *b, uint64_t w, uint64_t from, uint64_t to) {
    uint64_t win = to / w, start = win * w;
    if (win != b->window) {
        b->window = win;
        b->used = 0;
    }
    b->used += to - (from > start ? from : start);
}
