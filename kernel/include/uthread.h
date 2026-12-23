/* User threads (K9). Every thread of a process is a kernel thread (its own
 * kernel stack with the EL0 frame on top) plus one of these records, which
 * holds what is per thread at EL0: FP/SIMD, TPIDR_EL0, TPIDRRO_EL0, the
 * signal mask and pending signals, the alternate signal stack, the
 * personality's per-thread data, and how it ended.
 *
 * Lifetimes: a record lives in its process's list from creation until it
 * is both reaped (its kernel thread joined, so it is off every CPU) and
 * joined or detached; the process frees what is left when it is freed.
 * The `reaper` kernel thread joins dead user threads and only then counts
 * them out of the process (p->nthreads), so "the other threads are gone"
 * always means "off every CPU".
 *
 * Locking: proc_lock (process.h) covers the list, the states, joins, kill
 * and single-thread state and all signal state. */
#ifndef C2O_UTHREAD_H
#define C2O_UTHREAD_H
#include <stdint.h>
#include "c2o_abi.h"
#include "process.h"

#define UT_LIVE 1
#define UT_DEAD 2

struct uthread {
    struct fpstate fp;          /* first: 16-byte aligned (fpsimd.S) */
    struct thread *t;
    struct process *p;
    struct uthread *next;       /* in p->threads */
    struct uthread *reap_next;  /* in the reaper's list once dead */
    int tid;
    uint8_t state;              /* UT_* */
    uint8_t detached;           /* nobody may join it; the record goes once reaped */
    uint8_t joined;             /* someone took its value (or is waiting to) */
    uint8_t reaped;             /* its kernel thread is joined */
    uint8_t killed;             /* it must end (another thread ends or execs the process) */
    uint8_t dying;              /* it has decided to end (no longer counts as live; set with the "last?" check) */
    uint8_t exec_done;          /* the frame was replaced (exec, sigreturn): write no result */
    uint8_t building;           /* an exec build it asked for runs (services refuse proc_exit) */
    uint8_t counted_out;        /* no longer counts against C2O_THREAD_MAX (joined, or dead and detached) */
    uint32_t exit_value;
    uint64_t tpidr, tpidrro;
    uint64_t clear_tid;         /* 0, or where 0 goes (and a futex wake) when it ends */
    uint64_t sigmask, sigpending;
    int32_t sigpid[C2O_NSIG];   /* the sender of each pending thread signal */
    uint64_t alt_base, alt_size;
    void *pers_tdata;           /* the personality's, per thread */
    struct c2o_thread_req start;   /* its first registers (threads after the first) */
};

/* The calling thread's record, or 0 in a kernel thread. */
struct uthread *uthread_current(void);

/* A record for a new process's first thread (tid = pid), not in any list
 * yet. 0 if out of memory. */
struct uthread *uthread_new_main(struct process *p);
/* Start the reaper (process_init). */
void uthread_init(void);

/* Native calls and services. */
int uthread_create(struct process *p, const struct c2o_thread_req *req, void *pers_tdata);
__attribute__((noreturn)) void uthread_exit(uint32_t value);
int uthread_join(int tid, uint32_t *value, int flags);
/* End thread tid of the calling process (or, from outside, of any) with
 * value: 0 or C2O_ESRCH. The thread itself sees it at its next kernel exit. */
int uthread_terminate(int tid, uint32_t value);
int uthread_pid(int tid);   /* its process, or C2O_ESRCH */

/* The calling thread ends now as a thread (another thread is ending or
 * exec'ing the process, or it was terminated). */
__attribute__((noreturn)) void uthread_die(void);

/* Become the only thread of the calling process: every other thread is
 * told to end and waited for (until it is off every CPU). 0, or -1 if
 * another thread got there first (the caller must then uthread_die).
 * ending: for exit (stays set); else for exec (uthread_single_done after). */
int uthread_single(int ending);
void uthread_single_done(void);

/* End process p from outside (kill): every thread is told; the first to
 * notice ends the process with status and value. 0, or C2O_ESRCH if it is
 * already ending. proc_lock held. */
int proc_kill_locked(struct process *p, int status, uint32_t value);
/* The same for a pid. */
int process_terminate(int pid, int status, uint32_t value);

/* Before returning to EL0 (trap.c, and a new thread's first entry), with
 * interrupts masked: preempt if due, then see to the thread's attn (a
 * kill: end; a signal: run its action) until nothing is left. */
void uthread_return_check(struct trap_frame *f);

/* Find a thread by id: under proc_lock. */
struct uthread *uthread_find_locked(int tid);
#endif
