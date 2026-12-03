/* A timer descriptor's arithmetic (K11b): expiries are computed from the
 * clock when asked, so an interrupt that comes late, or a reader that
 * doesn't come at all, loses nothing. Times are monotonic ns, ~0 = never.
 * Pure; the caller locks. Host-tested. Our own code. */
#ifndef C2O_TIMERST_H
#define C2O_TIMERST_H
#include <stdint.h>

struct timerst {
    uint64_t first;    /* the first expiry, ~0 = disarmed */
    uint64_t period;   /* 0 = once */
    uint64_t taken;    /* expiries already read */
};

static inline void timerst_set(struct timerst *t, uint64_t first, uint64_t period) {
    t->first = first;
    t->period = period;
    t->taken = 0;
}

/* Expiries up to now that nobody has read. */
static inline uint64_t timerst_pending(const struct timerst *t, uint64_t now) {
    if (now == ~0ull) now--;
    if (t->first == ~0ull || now < t->first) return 0;
    uint64_t total = t->period ? (now - t->first) / t->period + 1 : 1;
    return total > t->taken ? total - t->taken : 0;
}

/* Read them: how many there were. */
static inline uint64_t timerst_take(struct timerst *t, uint64_t now) {
    uint64_t n = timerst_pending(t, now);
    t->taken += n;
    return n;
}

/* When the next unread expiry is (or was) due. */
static inline uint64_t timerst_next(const struct timerst *t) {
    uint64_t off, at;
    if (t->first == ~0ull || (!t->period && t->taken)) return ~0ull;
    if (__builtin_mul_overflow(t->taken, t->period, &off) || __builtin_add_overflow(t->first, off, &at)) return ~0ull;
    return at;
}
#endif
