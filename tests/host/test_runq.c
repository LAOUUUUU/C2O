/* Host tests for the scheduler's queues (kernel/core/runq.c): the FIFO run
 * queue with CPU pinning, and the sleep queue. Our own code. */
#include "check.h"
#include "runq.h"

/* K11b: which CPU arms its timer for the first sleeper (wakearm, runq.h).
 * A model of NCPU CPUs with random adds, removals, ticks and time: no
 * sleeper is ever left without an armed CPU, none fires late, and one
 * deadline costs one timer interrupt plus at most one per superseded or
 * removed deadline (CPUs never all arm for the same one). */
#define NCPU 8
#define NS 24
static uint64_t rnd_state = 88172645463325252ull;
static uint64_t rnd(void) {
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 7;
    return rnd_state ^= rnd_state << 17;
}

static void wakearm_rules(void) {
    struct wakearm w;
    uint64_t mine[2] = { 0, 0 };
    wakearm_init(&w);
    CHECK(!wakearm_want(&w, ~0ull, 0, &mine[0]) && mine[0] == 0);   /* nobody sleeps */
    CHECK(wakearm_want(&w, 500, 0, &mine[0]) && mine[0] == 500);
    CHECK(!wakearm_want(&w, 500, 1, &mine[1]) && mine[1] == 0);     /* cpu 0 has it */
    CHECK(!wakearm_want(&w, 900, 1, &mine[1]) && mine[1] == 0);     /* a later one: cpu 0 fires first */
    CHECK(wakearm_want(&w, 300, 1, &mine[1]) && mine[1] == 300);    /* an earlier one is taken over */
    CHECK(!wakearm_fired(&w, 299, 1, &mine[1]) && mine[1] == 300);  /* not due */
    CHECK(wakearm_fired(&w, 300, 1, &mine[1]) && mine[1] == 0);     /* due and the owner: look at the head */
    CHECK(wakearm_want(&w, 500, 1, &mine[1]) && mine[1] == 500);    /* the head moved on; cpu 1 carries it */
    CHECK(!wakearm_fired(&w, 500, 0, &mine[0]) && mine[0] == 0);    /* cpu 0's old arm is stale, and dropped */
    CHECK(wakearm_fired(&w, 600, 1, &mine[1]) && mine[1] == 0);
    CHECK(!wakearm_fired(&w, 600, 1, &mine[1]));                    /* nothing armed */
    /* a deadline of 0 (a timer set in the past) is a deadline like any other */
    CHECK(wakearm_want(&w, 0, 0, &mine[0]) && mine[0]);
    CHECK(wakearm_fired(&w, 700, 0, &mine[0]) && !mine[0]);
    CHECK(wakearm_want(&w, 900, 1, &mine[1]) && mine[1] == 900);
    CHECK(wakearm_fired(&w, 900, 1, &mine[1]));
}

static void wakearm_model(void) {
    struct wakearm w;
    struct sleepq s;
    struct sleep_node n[NS];
    int in[NS] = { 0 };
    uint64_t added[NS] = { 0 };                          /* when: one added already due isn't late */
    uint64_t mine[NCPU] = { 0 }, now = 1000, fires = 0, adds = 0, late = 0, unarmed = 0;
    wakearm_init(&w);
    sleepq_init(&s);
    for (int step = 0; step < 300000; step++) {
        unsigned cpu = (unsigned)(rnd() % NCPU);
        int i = (int)(rnd() % NS);
        if (rnd() % 3 && !in[i]) {
            uint64_t d = rnd() % 8 ? now + 1 + rnd() % 400 : rnd() % 2 ? 0 : now - rnd() % 500;   /* some already due */
            sleepq_add(&s, &n[i], d);
            in[i] = 1;
            added[i] = now;
            adds++;
            wakearm_want(&w, sleepq_next_deadline(&s), (int)cpu, &mine[cpu]);
        } else if (in[i] && rnd() % 4 == 0) {
            sleepq_remove(&s, &n[i]);
            in[i] = 0;
        }
        if (rnd() % 16 == 0)                             /* some CPU's tick takes what is due */
            for (struct sleep_node *d; (d = sleepq_pop_due(&s, now));) in[d - n] = 0;
        /* time moves to the next armed deadline, or a little */
        uint64_t to = now + rnd() % 60;
        for (;;) {
            int c = -1;
            for (int k = 0; k < NCPU; k++)
                if (mine[k] && mine[k] <= to && (c < 0 || mine[k] < mine[c])) c = k;
            if (c < 0) break;
            if (mine[c] > now) now = mine[c];
            fires++;
            int look = wakearm_fired(&w, now, c, &mine[c]);
            for (struct sleep_node *d; (d = sleepq_pop_due(&s, now));) {
                if (d->deadline != now && d->deadline >= added[d - n]) late++;
                in[d - n] = 0;
            }
            if (look) wakearm_want(&w, sleepq_next_deadline(&s), c, &mine[c]);
        }
        if (to > now) now = to;
        if (s.head) {
            int armed = 0;
            for (int k = 0; k < NCPU; k++) armed |= mine[k] && mine[k] <= s.head->deadline;
            unarmed += !armed;
        }
    }
    CHECK(late == 0);
    CHECK(unarmed == 0);
    CHECK(adds > 50000);
    CHECK(fires <= adds + adds / 2);
    if (fires > adds + adds / 2) printf("fires %llu adds %llu\n", (unsigned long long)fires, (unsigned long long)adds);
}

/* K11b: an urgent thread's share of a CPU: half of each window. */
static void budget(void) {
    struct urgent_budget b = { 0, 0 };
    const uint64_t W = 1600;                                   /* a window; half is 800 */
    CHECK(ub_left(&b, W, 100) == 800 && ub_end(&b, W, 100) == 1600);
    ub_charge(&b, W, 100, 400);
    CHECK(ub_left(&b, W, 400) == 500);
    ub_charge(&b, W, 500, 1000);
    CHECK(ub_left(&b, W, 1000) == 0 && ub_left(&b, W, 1599) == 0);
    CHECK(ub_left(&b, W, 1600) == 800 && ub_end(&b, W, 1600) == 3200);   /* a new window */
    ub_charge(&b, W, 1500, 1700);                              /* only what fell in the new one counts */
    CHECK(ub_left(&b, W, 1700) == 700);
    ub_charge(&b, W, 1700, 9000);                              /* windows later: 8000..9000 */
    CHECK(ub_left(&b, W, 9000) == 0 && ub_end(&b, W, 9000) == 9600);
    CHECK(ub_left(&b, W, ~0ull - 5) == 800);
    /* a greedy thread that runs whenever it may gets exactly half */
    struct urgent_budget g = { 0, 0 };
    uint64_t ran = 0;
    for (uint64_t t = 0; t < W * 100; t++)
        if (ub_left(&g, W, t)) {
            ub_charge(&g, W, t, t + 1);
            ran++;
        }
    CHECK(ran == 800 * 100);
}

int main(void) {
    budget();
    wakearm_rules();
    wakearm_model();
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
