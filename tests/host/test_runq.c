/* Host tests for the scheduler's queues (kernel/core/runq.c): the FIFO run
 * queue with CPU pinning, and the sleep queue. Our own code. */
#include "check.h"
#include "runq.h"

int main(void) {
    struct runq q;
    struct rq_node n[6];
    runq_init(&q);
    CHECK(runq_pop_for(&q, 0) == 0 && !runq_has_for(&q, 0) && q.count == 0);
    for (int i = 0; i < 6; i++) n[i].pin = -1;
    n[1].pin = 2;          /* only cpu 2 may run n[1] */
    n[3].pin = 0;
    for (int i = 0; i < 6; i++) runq_push(&q, &n[i]);
    CHECK(q.count == 6);
    CHECK(runq_has_for(&q, 2) && runq_has_for(&q, 7));
    /* Round robin: first eligible in arrival order. */
    CHECK(runq_pop_for(&q, 1) == &n[0]);
    CHECK(runq_pop_for(&q, 1) == &n[2]);      /* n[1] skipped: pinned to 2 */
    CHECK(runq_pop_for(&q, 1) == &n[4]);      /* n[3] skipped: pinned to 0 */
    CHECK(runq_pop_for(&q, 2) == &n[1]);
    CHECK(q.count == 2);
    runq_push(&q, &n[0]);                     /* goes to the back */
    CHECK(runq_pop_for(&q, 0) == &n[3]);
    CHECK(runq_pop_for(&q, 0) == &n[5]);
    CHECK(runq_pop_for(&q, 0) == &n[0]);
    CHECK(runq_pop_for(&q, 0) == 0 && q.count == 0 && q.head == 0 && q.tail == 0);
    /* Only pinned-elsewhere work left: nothing for this cpu. */
    runq_push(&q, &n[1]);
    CHECK(!runq_has_for(&q, 1) && runq_pop_for(&q, 1) == 0 && q.count == 1);
    runq_push(&q, &n[2]);
    CHECK(runq_pop_for(&q, 1) == &n[2] && q.tail == &n[1]);   /* tail fixed after removing the last */
    runq_push(&q, &n[4]);
    CHECK(runq_pop_for(&q, 2) == &n[1] && runq_pop_for(&q, 2) == &n[4]);
    /* Removing a node that's queued (a thread woken early) and one that isn't. */
    runq_push(&q, &n[0]); runq_push(&q, &n[2]); runq_push(&q, &n[4]);
    CHECK(runq_remove(&q, &n[2]) == 0 && q.count == 2);
    CHECK(runq_remove(&q, &n[2]) == -1);
    CHECK(runq_remove(&q, &n[4]) == 0 && q.tail == &n[0]);
    CHECK(runq_pop_for(&q, 0) == &n[0] && q.count == 0);

    /* Sleep queue: wake everything due, in deadline order, leave the rest. */
    struct sleepq s;
    struct sleep_node w[5];
    sleepq_init(&s);
    CHECK(sleepq_pop_due(&s, ~0ull) == 0 && sleepq_next_deadline(&s) == ~0ull);
    sleepq_add(&s, &w[0], 500);
    sleepq_add(&s, &w[1], 100);
    sleepq_add(&s, &w[2], 300);
    sleepq_add(&s, &w[3], 100);   /* same deadline: after the earlier sleeper */
    sleepq_add(&s, &w[4], 900);
    CHECK(sleepq_next_deadline(&s) == 100);
    CHECK(sleepq_pop_due(&s, 99) == 0);
    CHECK(sleepq_pop_due(&s, 100) == &w[1]);
    CHECK(sleepq_pop_due(&s, 100) == &w[3]);
    CHECK(sleepq_pop_due(&s, 100) == 0);
    CHECK(sleepq_remove(&s, &w[0]) == 0 && sleepq_remove(&s, &w[0]) == -1);
    CHECK(sleepq_pop_due(&s, 1000) == &w[2]);
    CHECK(sleepq_pop_due(&s, 1000) == &w[4]);
    CHECK(sleepq_pop_due(&s, 1000) == 0 && sleepq_next_deadline(&s) == ~0ull);
    CHECK_DONE("runq");
}
