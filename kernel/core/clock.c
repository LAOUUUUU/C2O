/* Time (clock.h, K10, decision 024). Our own code. Nanoseconds since boot
 * come from the generic timer's counter (the same base as clock_ms); the
 * wall clock is the seconds a real-time clock driver read at boot plus the
 * counter's time since. Written once at boot, before other CPUs read it;
 * the release/acquire pair publishes the two words together. */
#include "c2o_abi.h"
#include "clock.h"

#ifdef C2O_KERNEL
#include "timer.h"
#else
uint64_t counter_now(void);
uint64_t counter_freq(void);
#endif

static uint64_t wall_s, wall_counter;
static int wall_known;                  /* release-stored after the two above */

/* floor(ticks * 10^9 / freq) without 128-bit division (the kernel has no
 * compiler runtime): the 128-bit product, then long division one bit at a
 * time when the quick path doesn't apply. Saturates at UINT64_MAX. */
uint64_t clock_ticks_to_ns(uint64_t ticks, uint64_t freq) {
    if (!freq) return 0;
    uint64_t q = ticks / freq, r = ticks % freq;
    if (freq <= 18000000000ull && q <= (UINT64_MAX - 999999999u) / 1000000000u)
        return q * 1000000000u + r * 1000000000u / freq;   /* r * 10^9 fits */
    unsigned __int128 p = (unsigned __int128)ticks * 1000000000u, rem = 0;
    uint64_t hi = (uint64_t)(p >> 64);
    if (hi >= freq) return UINT64_MAX;                     /* the quotient needs more than 64 bits */
    uint64_t quo = 0;
    rem = hi;
    for (int b = 63; b >= 0; b--) {
        rem = rem << 1 | (uint64_t)((p >> b) & 1);
        quo <<= 1;
        if (rem >= freq) {
            rem -= freq;
            quo |= 1;
        }
    }
    return quo;
}

uint64_t clock_ns_to_ticks(uint64_t ns, uint64_t freq) {
    uint64_t q = ns / 1000000000u, r = ns % 1000000000u, a, b, t;
    if (__builtin_mul_overflow(q, freq, &a)) return UINT64_MAX;
    if (freq <= 18000000000ull) b = (r * freq + 999999999u) / 1000000000u;
    else if (__builtin_mul_overflow(r, freq / 1000000000u + 1, &b)) return UINT64_MAX;
    return __builtin_add_overflow(a, b, &t) ? UINT64_MAX : t;
}

uint64_t clock_monotonic_ns(void) { return clock_ticks_to_ns(counter_now(), counter_freq()); }

void clock_set_wall(uint64_t unix_seconds, uint64_t counter) {
    wall_s = unix_seconds;
    wall_counter = counter;
    __atomic_store_n(&wall_known, 1, __ATOMIC_RELEASE);
}

int clock_realtime(int64_t *ns) {
    if (!__atomic_load_n(&wall_known, __ATOMIC_ACQUIRE)) return C2O_ENOENT;
    uint64_t now = counter_now(), since = now > wall_counter ? now - wall_counter : 0;
    uint64_t base = wall_s > (uint64_t)INT64_MAX / 1000000000u ? (uint64_t)INT64_MAX : wall_s * 1000000000u;
    uint64_t add = clock_ticks_to_ns(since, counter_freq());
    *ns = add > (uint64_t)INT64_MAX - base ? INT64_MAX : (int64_t)(base + add);
    return 0;
}

int64_t clock_file_ns(void) {
    int64_t ns;
    return clock_realtime(&ns) ? (int64_t)clock_monotonic_ns() : ns;
}
