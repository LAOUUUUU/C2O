/* Host tests for channel queues (kernel/core/chanq.c, K11b): order, limits,
 * errors that change nothing, and 200,000 random operations with a
 * reachability walk: no set of ends may be held only by each other. */
#include "check.h"
#include <stdlib.h>
#include "chanq.h"

static struct chan_msg *msg(uint32_t len, int n, struct chan_end **ends) {
    struct chan_msg *m = calloc(1, sizeof *m + len);
    m->len = len;
    m->nfds = (uint32_t)n;
    for (int i = 0; i < n; i++) m->end[i] = ends[i];
    return m;
}

static void basics(void) {
    struct chan_end a, b, c, d;
    chanq_init(&a, &b);
    chanq_init(&c, &d);
    CHECK(a.peer == &b && b.peer == &a && !chanq_pop(&a) && chanq_room(&b));
    struct chan_msg *x = msg(3, 0, 0), *y = msg(5, 0, 0);
    memcpy(x->data, "one", 3);
    CHECK(!chanq_push(&b, x) && !chanq_push(&b, y) && b.msgs == 2 && b.bytes == 8 && !a.msgs);
    CHECK(chanq_pop(&b) == x && !memcmp(x->data, "one", 3) && chanq_pop(&b) == y && !chanq_pop(&b));
    CHECK(b.msgs == 0 && b.bytes == 0);
    CHECK(!chanq_push(&b, x) && chanq_pop(&b) == x);          /* the tail was put back */
    /* own ends */
    struct chan_end *e[2] = { &a, &b };
    struct chan_msg *m = msg(0, 1, e), *n = msg(0, 1, e + 1);
    CHECK(chanq_push(&b, m) == C2O_EINVAL && chanq_push(&b, n) == C2O_EINVAL && !b.msgs && !a.inflight && !b.inflight);
    free(m);
    free(n);
    /* c's end travels to b; while it does, it takes no ends; others may go */
    e[0] = &c;
    m = msg(0, 1, e);
    CHECK(!chanq_push(&b, m) && c.inflight == 1 && b.ends_queued == 1);
    struct chan_end p, q, r, s;
    chanq_init(&p, &q);
    chanq_init(&r, &s);
    e[0] = &p;
    struct chan_msg *w = msg(0, 1, e);
    CHECK(chanq_push(&c, w) == C2O_EAGAIN && !c.msgs && !p.inflight);   /* rule 1 */
    CHECK(!chanq_push(&c, x));                                /* plain data may */
    CHECK(chanq_push(&d, w) == 0 && p.inflight == 1);         /* d isn't in flight */
    e[0] = &d;
    struct chan_msg *v = msg(0, 1, e);
    CHECK(chanq_push(&s, v) == C2O_EBUSY && !d.inflight && !s.msgs);    /* rule 2: d's queue holds p */
    CHECK(chanq_pop(&d) == w && !p.inflight && !d.ends_queued);
    CHECK(!chanq_push(&s, v) && d.inflight == 1);
    CHECK(chanq_pop(&b) == m && !c.inflight && !b.ends_queued);
    CHECK(!chanq_push(&c, w));                                /* received: now it takes ends */
    /* close */
    chanq_close(&c);
    CHECK(chanq_push(&c, y) == C2O_EPIPE);
    CHECK(chanq_pop(&c) == x && chanq_pop(&c) == w && !chanq_pop(&c));
    CHECK(chanq_pop(&s) == v);
    free(x); free(y); free(m); free(w); free(v);
    /* limits */
    struct chan_msg *big[C2O_CHAN_QUEUE_BYTES / C2O_CHAN_BYTES];
    for (unsigned i = 0; i < C2O_CHAN_QUEUE_BYTES / C2O_CHAN_BYTES; i++) {
        CHECK(chanq_room(&b));
        CHECK(!chanq_push(&b, big[i] = msg(C2O_CHAN_BYTES, 0, 0)));
    }
    x = msg(1, 0, 0);
    CHECK(!chanq_room(&b) && chanq_push(&b, x) == C2O_EAGAIN && b.bytes == C2O_CHAN_QUEUE_BYTES);
    for (unsigned i = 0; i < C2O_CHAN_QUEUE_BYTES / C2O_CHAN_BYTES; i++) free(chanq_pop(&b));
    CHECK(!chanq_push(&b, x) && chanq_pop(&b) == x);
    free(x);
    for (int i = 0; i < C2O_CHAN_QUEUE_MSGS; i++) CHECK(!chanq_push(&b, msg(0, 0, 0)));
    x = msg(0, 0, 0);
    CHECK(chanq_push(&b, x) == C2O_EAGAIN && !chanq_room(&b));
    free(x);
    while ((x = chanq_pop(&b))) free(x);
}

/* The model: ends with a count of holders (fds). An end dies when it has no
 * holder and no queued message carries it; then its queue goes too. */
#define NC 12
#define NE (2 * NC)
static struct chan_end E[NE];
static int holders[NE], dead[NE];
static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    return seed ^= seed << 17;
}

static void die(int i);

static void drop_msg(struct chan_msg *m) {
    for (uint32_t k = 0; k < m->nfds; k++) {
        int j = (int)(m->end[k] - E);
        if (!holders[j] && !E[j].inflight && !dead[j]) die(j);
    }
    free(m);
}

static int depth, deepest;
static void die(int i) {
    dead[i] = 1;
    if (++depth > deepest) deepest = depth;
    chanq_close(&E[i]);
    for (struct chan_msg *m; (m = chanq_pop(&E[i]));) drop_msg(m);
    depth--;
}

/* Every live end must be reachable: held, or carried by the queue of a
 * reachable end. (An end is also alive while carried.) */
static int leaked(void) {
    int ok[NE] = { 0 }, again = 1;
    for (int i = 0; i < NE; i++) ok[i] = holders[i] > 0;
    while (again) {
        again = 0;
        for (int i = 0; i < NE; i++) {
            if (!ok[i]) continue;
            for (struct chan_msg *m = E[i].head; m; m = m->next)
                for (uint32_t k = 0; k < m->nfds; k++)
                    if (!ok[m->end[k] - E]) ok[m->end[k] - E] = again = 1;
        }
    }
    int n = 0;
    for (int i = 0; i < NE; i++) n += !dead[i] && !ok[i];
    return n;
}

static void model(void) {
    uint64_t sent = 0, carried = 0, refused = 0, deaths = 0;
    for (int c = 0; c < NC; c++) {
        chanq_init(&E[2 * c], &E[2 * c + 1]);
        holders[2 * c] = holders[2 * c + 1] = 1;
    }
    for (int step = 0; step < 200000; step++) {
        int i = (int)(rnd() % NE);
        switch (rnd() % 8) {
        case 0: case 1: case 2: {                             /* write from i, carrying ends it can reach */
            if (!holders[i]) break;
            struct chan_end *e[3];
            int n = (int)(rnd() % 4), k = 0;
            for (int t = 0; t < n; t++) {
                int j = (int)(rnd() % NE);
                if (holders[j]) e[k++] = &E[j];
            }
            struct chan_msg *m = msg((uint32_t)(rnd() % 64), k, e);
            uint32_t before = E[i].peer->msgs;
            int r = chanq_push(E[i].peer, m);
            if (r) {
                CHECK(E[i].peer->msgs == before);
                refused++;
                free(m);
            } else {
                sent++;
                carried += (uint64_t)k;
            }
            break;
        }
        case 3: case 4: case 5: {                             /* read at i: its ends get a holder */
            if (!holders[i]) break;
            struct chan_msg *m = chanq_pop(&E[i]);
            if (!m) break;
            for (uint32_t k = 0; k < m->nfds; k++) holders[m->end[k] - E]++;
            free(m);
            break;
        }
        case 6:                                               /* close one holder */
            if (!holders[i] || rnd() % 3) break;
            if (!--holders[i] && !E[i].inflight) {
                deaths++;
                die(i);
            }
            break;
        case 7:                                               /* a fresh channel where both ends died */
            i &= ~1;
            if (dead[i] && dead[i + 1]) {
                chanq_init(&E[i], &E[i + 1]);
                holders[i] = holders[i + 1] = 1;
                dead[i] = dead[i + 1] = 0;
            }
            break;
        }
        /* the counts are what the queues say */
        if (step % 16 == 0) {
            uint32_t fl[NE] = { 0 };
            for (int j = 0; j < NE; j++) {
                uint32_t ms = 0, ends = 0;
                uint64_t by = 0;
                for (struct chan_msg *m = E[j].head; m; m = m->next) {
                    ms++;
                    by += m->len;
                    ends += m->nfds;
                    for (uint32_t k = 0; k < m->nfds; k++) fl[m->end[k] - E]++;
                }
                CHECK(ms == E[j].msgs && by == E[j].bytes && ends == E[j].ends_queued);
            }
            for (int j = 0; j < NE; j++) {
                CHECK(fl[j] == E[j].inflight);
                CHECK(!(E[j].inflight && E[j].ends_queued));  /* the invariant */
            }
            CHECK(leaked() == 0);
        }
        if (check_failures) break;
    }
    CHECK(sent > 5000 && carried > 3000 && refused > 1000 && deaths > 500);
    CHECK(deepest <= 2);
    for (int i = 0; i < NE; i++) {
        holders[i] = 0;
        if (!dead[i] && !E[i].inflight) die(i);
    }
    for (int i = 0; i < NE; i++) CHECK(dead[i] && !E[i].msgs);
    printf("test_chan: %llu sent, %llu ends carried, %llu refused, %llu closed\n", (unsigned long long)sent,
           (unsigned long long)carried, (unsigned long long)refused, (unsigned long long)deaths);
}

int main(void) {
    basics();
    model();
    CHECK_DONE("chan");
}
