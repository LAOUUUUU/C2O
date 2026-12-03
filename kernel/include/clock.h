/* Time (K10, decision 024): nanoseconds since boot from the generic
 * timer's counter, and the wall clock from a real-time clock (PL031 on
 * QEMU virt) read once at boot and carried forward by the counter. */
#ifndef C2O_CLOCK_H
#define C2O_CLOCK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ns since boot (the counter since the kernel started). */
uint64_t clock_monotonic_ns(void);
/* ns since 1970-01-01 UTC: 0 and *ns, or C2O_ENOENT with no wall clock. */
int clock_realtime(int64_t *ns);
/* For file times: the wall clock, or ns since boot when there is none. */
int64_t clock_file_ns(void);
/* A real-time clock driver reports the seconds since 1970 it read and the
 * counter value at that moment (once, at boot). */
void clock_set_wall(uint64_t unix_seconds, uint64_t counter);
/* counter ticks -> ns at freq Hz, exact (rounded down), saturating at
 * UINT64_MAX; no 128-bit division (the kernel has no compiler runtime). */
uint64_t clock_ticks_to_ns(uint64_t ticks, uint64_t freq);

#ifdef __cplusplus
}
#endif
#endif
