/* Host tests for the clock's arithmetic (kernel/core/clock.c, K10):
 * counter ticks to nanoseconds without overflow, against 128-bit maths at
 * the frequencies we meet (24 MHz on Apple silicon, 62.5 MHz in QEMU,
 * 1 GHz), and the wall clock carried forward by the counter. Our own code. */
#include "check.h"
#include <stdint.h>
#include "c2o_abi.h"
#include "clock.h"

static uint64_t fake_counter, fake_freq = 24000000;
uint64_t counter_now(void) { return fake_counter; }
uint64_t counter_freq(void) { return fake_freq; }

static uint64_t rng = 0x5eed5eed5eed5eedull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
    CHECK(clock_ticks_to_ns(24000000, 24000000) == 1000000000ull);
    CHECK(clock_ticks_to_ns(1, 24000000) == 41);          /* rounded down */
    CHECK(clock_ticks_to_ns(5, 0) == 0);
    CHECK(clock_ticks_to_ns(UINT64_MAX, 1) == UINT64_MAX);  /* saturates */
    /* 20 years at 62.5 MHz: past 2^64 ns if multiplied in 64 bits */
    uint64_t t = 62500000ull * 86400 * 365 * 20;
    CHECK(clock_ticks_to_ns(t, 62500000) == 86400ull * 365 * 20 * 1000000000ull);
    static const uint64_t freqs[] = { 24000000, 62500000, 1000000000, 19200000, 1, 50000000000ull, UINT64_MAX };
    for (int i = 0; i < 200000; i++) {
        uint64_t f = freqs[i % 7], x = next() >> (next() % 64);
        unsigned __int128 want = (unsigned __int128)x * 1000000000u / f;
        uint64_t w = want > UINT64_MAX ? UINT64_MAX : (uint64_t)want;
        CHECK(clock_ticks_to_ns(x, f) == w);
        if (check_failures) break;
    }
    /* K11b: the first tick at which ns have passed, never one early */
    CHECK(clock_ns_to_ticks(0, 24000000) == 0);
    CHECK(clock_ns_to_ticks(1, 24000000) == 1 && clock_ns_to_ticks(41, 24000000) == 1);
    CHECK(clock_ns_to_ticks(42, 24000000) == 2);
    CHECK(clock_ns_to_ticks(UINT64_MAX, 50000000000ull) == UINT64_MAX);   /* saturates */
    for (int i = 0; i < 200000; i++) {
        static const uint64_t hz[] = { 24000000, 62500000, 1000000000, 19200000 };
        uint64_t f = hz[i % 4], n = next() >> (next() % 64), k = clock_ns_to_ticks(n, f);
        CHECK(clock_ticks_to_ns(k, f) >= n && (!k || clock_ticks_to_ns(k - 1, f) < n));
        if (check_failures) break;
    }
    /* no wall clock yet */
    int64_t ns;
    CHECK(clock_realtime(&ns) == C2O_ENOENT);
    fake_counter = 48000000;                                /* 2 s since boot */
    CHECK(clock_monotonic_ns() == 2000000000ull);
    CHECK(clock_file_ns() == 2000000000ll);                 /* files fall back to time since boot */
    /* the RTC said 1,700,000,000 s at counter 24,000,000 (1 s) */
    clock_set_wall(1700000000ull, 24000000);
    CHECK(clock_realtime(&ns) == 0 && ns == 1700000001ll * 1000000000ll);
    fake_counter += 12000000;                               /* half a second later */
    CHECK(clock_realtime(&ns) == 0 && ns == 1700000001500000000ll);
    CHECK(clock_file_ns() == ns);
    fake_counter = 0;                                       /* a counter behind the reading: no negative time */
    CHECK(clock_realtime(&ns) == 0 && ns == 1700000000ll * 1000000000ll);
    clock_set_wall(UINT64_MAX / 1000, 0);                   /* absurd RTC: saturates, never wraps */
    CHECK(clock_realtime(&ns) == 0 && ns == INT64_MAX);
    CHECK_DONE("clock");
}
