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
    struct thread *wq_next;      /* in a waitq's list while blocked on it */
    uintptr_t stack_bottom, stack_top;
    struct process *proc;        /* the user process it runs, or 0 */
    char name[24];
};

#define THREAD_ANY_CPU (-1)
#define SCHED_SLICE_TICKS 2
#define SGI_WAKE 1               /* "look at the run queue" */
#define SGI_STOP 2               /* panic elsewhere: stop */

/* Start a thread running fn(arg), on any CPU or pinned to one. 0 if no
 * stack is free or the CPU isn't online. Must be joined to free it. */
struct thread *thread_create(const char *name, int (*fn)(void *), void *arg, int cpu);
/* The same for a process's thread: proc is set before it first runs (so
 * its first switch-in loads proc's address space), and the top of its
 * stack is kept free for the frame that enters and leaves EL0. */
struct process;
struct thread *thread_create_proc(const char *name, int (*fn)(void *), void *arg, int cpu,
                                  struct process *proc);
/* Where a user thread's EL0 trap frame lives. */
#define THREAD_USER_FRAME(t) ((struct trap_frame *)((uintptr_t)(t) - 288))
__attribute__((noreturn)) void thread_exit(int code);
/* Wait for t to exit, take its exit code and free it. -1 if t is the
 * caller or someone else is already joining it. */
int thread_join(struct thread *t, int *code);
void thread_yield(void);
void thread_sleep_ms(uint64_t ms);
struct thread *thread_current(void);

/* Wait queues (eventcounts, after Reed and Kanodia, "Synchronization with
 * Eventcounts and Sequencers", CACM 1979): read the count, check your condition, and
 * if it doesn't hold yet, wait for the count to move. A waker changes the
 * condition first, then calls waitq_wake_all, which bumps the count and
 * readies every waiter, so a wakeup between the check and the wait is
 * never lost. Waiters re-check their condition after waking. */
struct waitq {
    volatile uint32_t seq;
    struct thread *head;
};
#define WAITQ_INIT { 0, 0 }
uint32_t waitq_seq(struct waitq *q);
void waitq_wait(struct waitq *q, uint32_t seq);   /* returns at once if seq is stale */
void waitq_wake_all(struct waitq *q);             /* any context, also interrupts */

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
