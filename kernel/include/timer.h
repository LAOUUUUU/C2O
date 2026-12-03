/* The Arm generic timer (EL1 virtual timer) as the kernel tick. */
#ifndef C2O_TIMER_H
#define C2O_TIMER_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define TIMER_HZ 100
uint64_t timer_ticks(void);        /* tick periods elapsed since start */
uint64_t timer_interrupts(void);   /* timer interrupts taken on this CPU */
uint64_t counter_now(void);
uint64_t counter_freq(void);
int timer_selftest(void);          /* 0 if ticks track the counter */
volatile uint64_t *timer_interrupt_counter(void);   /* this CPU's */
/* K11b: set this CPU's timer for the earliest of its next tick, its
 * wake_at and its budget_at (interrupts masked). */
void timer_program(void);
int timer_cpu_init(void);          /* a secondary CPU's own timer */
#ifdef __cplusplus
}
#endif
#endif
