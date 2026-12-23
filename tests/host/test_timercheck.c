/* Host tests for the boot timer self-test's verdict
 * (kernel/include/timercheck.h): a busy host only makes it wait longer, a
 * wrong timer still fails. Times in ms, a tick every 10, 300 to 3000. */
#include "check.h"
#include "timercheck.h"

static int at(uint64_t before, uint64_t ticks, uint64_t after, uint64_t irqs) {
    return timer_check(before, ticks, after, irqs, 10, 300, 3000);
}

int main(void) {
    /* Too early to say. */
    CHECK(at(0, 0, 0, 0) == TIMER_CHECK_WAIT && at(299, 29, 299, 29) == TIMER_CHECK_WAIT);
    /* A quiet host. */
    CHECK(at(300, 30, 300, 30) == TIMER_CHECK_OK);
    CHECK(at(300, 29, 300, 29) == TIMER_CHECK_OK && at(300, 31, 300, 31) == TIMER_CHECK_OK);
    /* Slow to start (seen in UTM): the ticks are right, few interrupts yet. */
    CHECK(at(333, 33, 333, 4) == TIMER_CHECK_WAIT && at(343, 34, 343, 5) == TIMER_CHECK_OK);
    /* Stopped between reading the counter and the ticks (seen under load:
     * 33 ticks in 309 ms): the second reading covers it. */
    CHECK(at(309, 33, 335, 30) == TIMER_CHECK_OK);
    /* Stopped just before: the tick is still pending, look again. */
    CHECK(at(360, 31, 360, 30) == TIMER_CHECK_WAIT && at(361, 36, 361, 31) == TIMER_CHECK_OK);
    /* Too many or too few by two, with nothing to excuse it. */
    CHECK(at(300, 28, 300, 28) != TIMER_CHECK_OK && at(300, 32, 300, 32) != TIMER_CHECK_OK);
    /* The end: whatever is wrong by then is wrong. */
    CHECK(at(3000, 300, 3000, 4) == TIMER_CHECK_WAIT && at(3001, 300, 3001, 4) == TIMER_CHECK_BAD);
    CHECK(at(3001, 300, 3001, 5) == TIMER_CHECK_OK);
    CHECK(at(9000, 0, 9000, 0) == TIMER_CHECK_BAD);
    /* Timers that are really wrong, looked at every 10 ms to the end. */
    int half = 0, twice = 0, stuck = 0, silent = 0;
    for (uint64_t t = 0; t <= 3010; t += 10) {
        half |= at(t, t / 20, t, t / 20) == TIMER_CHECK_OK;
        twice |= at(t, t / 5, t, t / 5) == TIMER_CHECK_OK;
        stuck |= at(t, 0, t, t / 10) == TIMER_CHECK_OK;
        silent |= at(t, t / 10, t, 0) == TIMER_CHECK_OK;
    }
    CHECK(!half && !twice && !stuck && !silent);
    CHECK_DONE("timercheck");
}
