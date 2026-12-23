/* Signals and user exception delivery (K9, kernel/core/signal.c). The rules
 * themselves (masks, picking, defaults, frames) are in sigstate.h; this is
 * the state in processes and threads (under proc_lock) and delivery. */
#ifndef C2O_SIGNAL_H
#define C2O_SIGNAL_H
#include <stdint.h>
#include "c2o_abi.h"

struct process;
struct uthread;
struct trap_frame;

/* Native calls (and services). Results as in c2o_abi.h. */
int signal_action(int sig, const struct c2o_sigaction *act, struct c2o_sigaction *old);
int signal_mask(int how, uint64_t set, uint64_t *old);
/* sp: the caller's; C2O_EBUSY while it runs on the current alternate stack. */
int signal_altstack(uint64_t base, uint64_t size, uint64_t sp);
/* Send sig to process pid (tid 0) or thread tid (pid 0) from the calling
 * process (or the kernel). sig 0 only checks the target exists. */
int signal_send(int pid, int tid, int sig);
/* sigreturn: the frame becomes uc (sanitised), FP/SIMD and the mask come
 * back. 0 (the frame is replaced: no result is written), or C2O_EINVAL. */
int signal_frame_restore(struct trap_frame *f, const struct c2o_ucontext *uc);
long signal_return(struct trap_frame *f, uint64_t uc_addr);
/* The calling thread's registers (from f), FP/SIMD and mask into uc. */
void signal_frame_capture(const struct trap_frame *f, struct c2o_ucontext *uc);

/* A signal for the calling thread itself (SIGPIPE). */
void signal_self(int sig, int code);
/* proc_lock held: wake a thread that can take each signal pending for the
 * whole process (after a thread blocked it or is ending). */
void signal_rehome_locked(struct process *p);
/* SIGCHLD to parent for child pid; proc_lock held. */
void signal_child_locked(struct process *parent, int pid);
/* The console's program in front (C2O_DEVCTL_TTY_FOREGROUND). set: 0,
 * C2O_ESRCH or C2O_EBUSY. live: 1 if there is one. interrupt: SIGINT to it
 * and everything it started, also what is just being started. The last two
 * from any context with no spinlock held (the UART's interrupt). */
int signal_foreground_set(struct process *me, int pid);
int signal_foreground_live(void);
void signal_foreground_interrupt(void);
/* exec: caught signals back to the default, no alternate stack. */
void signal_exec_reset(struct process *p, struct uthread *me);

/* From the kernel-exit check: deliver the next pending signal the calling
 * thread may take. Returns 1 if another one may be waiting. */
int signal_deliver_pending(struct trap_frame *f);
/* An EL0 exception the address space didn't serve (guard 0), or a guard
 * page it served (guard 1, or 2 if a new guard appeared under it): the
 * personality's fault hook, then the native rule (a caught signal).
 * Interrupts on. 1: return to EL0 (the frame may have been rewritten);
 * 0: not handled, the caller reports and kills. */
int signal_exception(struct trap_frame *f, int guard);
#endif
