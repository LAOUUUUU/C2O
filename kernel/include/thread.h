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

struct cred;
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
    /* K9 (all under sched_lock except attn, which is also read lock-free
     * on the way back to EL0) */
    struct uthread *ut;          /* its user thread state (uthread.h), or 0 */
    struct waitq *wq_on;         /* the wait queue it is blocked on */
    uint64_t wkey[2];            /* futex waits: the key it waits for */
    uint8_t intr;                /* its wait or sleep may be interrupted */
    uint8_t timed;               /* in the sleep queue (a deadline) */
    uint8_t woke;                /* why its last block ended: SCHED_* */
    volatile uint8_t attn;       /* a kill or a signal to see to before EL0 */
    uint8_t cls;                 /* K11b: THREAD_NORMAL or THREAD_URGENT (under sched_lock) */
    const struct cred *act_as;   /* U1: cred_act_as; 0: its process's (only itself looks) */
    uint8_t chan_reaping;        /* K11b: it is freeing dead messages (chan.c) */
    char name[24];
};

/* Why a block ended (sched_block). */
#define SCHED_WOKEN   0
#define SCHED_TIMEOUT 1
#define SCHED_INTR    2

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
struct uthread;
struct thread *thread_create_proc(const char *name, int (*fn)(void *), void *arg, int cpu,
                                  struct process *proc, struct uthread *ut);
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
struct wq_watch;
struct waitq {
    volatile uint32_t seq;
    struct thread *head;
    struct wq_watch *watch;      /* K11b: others told when it moves */
};
#define WAITQ_INIT { 0, 0, 0 }
uint32_t waitq_seq(struct waitq *q);
void waitq_wait(struct waitq *q, uint32_t seq);   /* returns at once if seq is stale */
void waitq_wake_all(struct waitq *q);             /* any context, also interrupts */
/* K9: block on q (if its count is still seq) until woken, until deadline
 * (counter ticks; 0 = none), or, if intr, until thread_interrupt: a
 * SCHED_* reason (SCHED_WOKEN also when seq was stale). An interruptible
 * block returns SCHED_INTR at once while the thread's attn is set. */
int sched_block(struct waitq *q, uint32_t seq, uint64_t deadline, int intr);
int waitq_wait_intr(struct waitq *q, uint32_t seq);   /* SCHED_WOKEN or SCHED_INTR */
int thread_sleep_intr(uint64_t ms);                   /* SCHED_TIMEOUT (slept) or SCHED_INTR */
/* Wake at most n threads blocked on q whose wkey is {k0, k1} (and move
 * q's count, as waitq_wake_all does); how many were woken. */
int waitq_wake_key(struct waitq *q, uint64_t k0, uint64_t k1, int n);
/* Set t's attn; wake it if it is in an interruptible block, or make the
 * CPU it runs on take an interrupt, so it looks at attn before EL0. */
void thread_interrupt(struct thread *t);
/* The counter value ns nanoseconds from now (saturating; ~0 = never). */
uint64_t sched_deadline_ns(uint64_t ns);

/* K11b: the calling thread's class. Urgent threads run before normal ones
 * and preempt them when they wake, for at most half of each 16 ms on a CPU
 * while normal threads wait there. Returns the old class. */
#define THREAD_NORMAL 0
#define THREAD_URGENT 1
int thread_set_class(int cls);

/* K11b: a watch passes every wake of one queue on to another (to), so a
 * thread can wait for several: watch each with `to` a queue of its own,
 * check every condition, then wait on that queue by its count, as with
 * any eventcount. Keyed: only waitq_wake_key wakes of that key (or
 * wake_all) pass, and they aren't counted. Unwatch before `to` or the
 * watched queue goes; afterwards nothing touches either. */
struct wq_watch {
    struct wq_watch *next;
    struct waitq *on, *to;
    uint64_t k0, k1;
    uint8_t keyed;
};
void waitq_watch(struct wq_watch *w, struct waitq *on, struct waitq *to);
void waitq_unwatch(struct wq_watch *w);   /* no-op if never watched (zeroed) */

/* K11b: wake everyone on q at a deadline (counter ticks), no thread
 * needed. Zeroed and with q set: ready to use. Setting replaces the old
 * deadline; ~0 cancels (afterwards nothing touches it any more). */
struct sched_timer {
    struct sleep_node sl;
    struct waitq *q;
    uint8_t queued;
};
void sched_timer_set(struct sched_timer *t, uint64_t deadline);

void sched_init(void);                       /* boot CPU, after vm_init */
struct thread *sched_new_idle(unsigned cpu); /* for a CPU about to start */
__attribute__((noreturn)) void sched_cpu_run(void);   /* a started CPU's idle loop */
void sched_tick(int ticked);                 /* from the timer interrupt; ticked: a 100 Hz period passed */
void sched_irq_exit(void);                   /* end of an IRQ: preempt if due */
int sched_running(void);

#ifdef __cplusplus
}
#endif
#endif
