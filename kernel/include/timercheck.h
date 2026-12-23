/* The boot timer self-test's verdict (kernel/drivers/timer.cpp), pure so
 * the host tests can try every delay a busy host can cause. Our own code. */
#ifndef C2O_TIMERCHECK_H
#define C2O_TIMERCHECK_H
#include <stdint.h>

#define TIMER_CHECK_IRQS 5   /* real interrupts that must have arrived */

enum { TIMER_CHECK_BAD = -1, TIMER_CHECK_WAIT = 0, TIMER_CHECK_OK = 1 };

/* `ticks` and `irqs` counted since the start, read between two readings of
 * the counter, `before` and `after` (also since the start). OK: at least
 * `span` has passed, enough interrupts came, and the ticks fit the time
 * within one: not fewer than at `before`, not more than at `after` (a host
 * that stops us between the readings makes them differ). WAIT: look again
 * after the next interrupt: a late one may still be pending, a slow host
 * may have delivered few. BAD: still not right after `limit`. */
static inline int timer_check(uint64_t before, uint64_t ticks, uint64_t after, uint64_t irqs, uint64_t interval,
                              uint64_t span, uint64_t limit) {
    if (before >= span && irqs >= TIMER_CHECK_IRQS && ticks + 1 >= before / interval && ticks <= after / interval + 1)
        return TIMER_CHECK_OK;
    return before > limit ? TIMER_CHECK_BAD : TIMER_CHECK_WAIT;
}
#endif
