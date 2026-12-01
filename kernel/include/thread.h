/* Kernel threads and the scheduler: preemptive round robin on every CPU,
 * one shared run queue, a 2-tick (20 ms) time slice from the 100 Hz timer.
 * Each thread owns a stack slot (16 KiB stack over a 16 KiB unmapped guard)
 * with its struct thread at the top. */
#ifndef C2O_THREAD_H
#define C2O_THREAD_H
#include <stdint.h>
#include "runq.h"
#ifdef __cplusplus
extern "C" {
#endif

struct context {                 /* switch.S: offsets 0-96 */
    uint64_t x19_x28[10];
    uint64_t fp, lr, sp;
};

enum thread_state { T_READY = 1, T_RUNNING, T_SLEEPING, T_BLOCKED, T_DEAD };

struct thread {
    struct context ctx;
    struct rq_node rq;           /* run queue link; rq.pin = cpu or -1 */
    struct sleep_node sl;
    volatile int state;
    int id;
    int cpu;                     /* where it runs or last ran */
    int slot;                    /* stack slot, -1 for the boot thread */
    int (*fn)(void *);
    void *arg;
    int exit_code;
    struct thread *joiner;
    uintptr_t stack_bottom, stack_top;
    char name[24];
};

#define THREAD_ANY_CPU (-1)
#define SCHED_SLICE_TICKS 2
#define SGI_WAKE 1               /* "look at the run queue" */
#define SGI_STOP 2               /* panic elsewhere: stop */

/* Start a thread running fn(arg), on any CPU or pinned to one. 0 if no
 * stack is free or the CPU isn't online. Must be joined to free it. */
struct thread *thread_create(const char *name, int (*fn)(void *), void *arg, int cpu);
__attribute__((noreturn)) void thread_exit(int code);
/* Wait for t to exit, take its exit code and free it. -1 if t is the
 * caller or someone else is already joining it. */
int thread_join(struct thread *t, int *code);
void thread_yield(void);
void thread_sleep_ms(uint64_t ms);
struct thread *thread_current(void);

void sched_init(void);                       /* boot CPU, after vm_init */
struct thread *sched_new_idle(unsigned cpu); /* for a CPU about to start */
__attribute__((noreturn)) void sched_cpu_run(void);   /* a started CPU's idle loop */
void sched_tick(void);                       /* from the timer interrupt */
void sched_irq_exit(void);                   /* end of an IRQ: preempt if due */
int sched_running(void);

#ifdef __cplusplus
}
#endif
#endif
