/* Signal rules (K9) with no locks, memory or state of their own, so the
 * host tests can check them alone (tests/host/test_sigstate.c): sets and
 * masks, which signal goes next, default actions, checks on new actions,
 * which signal a fault raises, where a handler's frame goes, and the
 * frame a program or a personality hands back (only N Z C V from it, pc a
 * user address). The kernel's signal code (signal.c) keeps the state and
 * the locks. */
#ifndef C2O_SIGSTATE_H
#define C2O_SIGSTATE_H
#include <stdint.h>
#include "c2o_abi.h"
#include "trap.h"

#define SIG_NZCV      (0xfull << 28)
#define SIG_ALL       (~1ull)                                  /* signals 1-63 */
#define SIG_BLOCKABLE (SIG_ALL & ~C2O_SIGBIT(C2O_SIGKILL))

/* What a delivered signal does. */
#define SIGACT_IGNORE  0
#define SIGACT_TERM    1   /* end the process with C2O_STATUS_SIGNAL(sig) */
#define SIGACT_HANDLER 2

int sig_valid(int sig);                                         /* 1 .. C2O_NSIG-1 */
int sig_disposition(int sig, const struct c2o_sigaction *a);   /* SIGACT_* */
/* The next signal to deliver: the lowest in pending not in mask (KILL is
 * never masked), or 0. */
int sig_pick(uint64_t pending, uint64_t mask);
/* Apply sigmask(how, set): 0, or -1 (unknown how; *mask unchanged). KILL
 * and bit 0 are never in a mask. */
int sig_mask_apply(uint64_t *mask, int how, uint64_t set);
/* A new action for sig: 0 or C2O_EINVAL (no such signal, KILL, unknown
 * flags, a handler or restorer outside user space, a handler without a
 * restorer). */
int sig_action_check(int sig, const struct c2o_sigaction *a);
void sig_action_clean(struct c2o_sigaction *a);                 /* the mask it may hold */
/* The mask while a's handler for sig runs. */
uint64_t sig_handler_mask(uint64_t cur, int sig, const struct c2o_sigaction *a);
/* The signal an EL0 exception raises (SEGV, BUS, ILL, TRAP, FPE) and its
 * code, or 0 for one that isn't a program fault (SVC, SError). */
int sig_from_fault(uint64_t esr, int *code);
/* Where a handler frame of size bytes goes: below sp, or at the top of
 * the alternate stack [alt_base, alt_base + alt_size) when onstack and one
 * is set (below sp if sp is already on it); 16-byte aligned. 0 if it
 * doesn't fit (below USER_MIN, off the alternate stack, sp not a user
 * address). */
uint64_t sig_frame_addr(uint64_t sp, uint64_t alt_base, uint64_t alt_size, int onstack, uint64_t size);
/* The registers of f (and mask) into uc; the FP part is the caller's. */
void sig_uc_from_frame(struct c2o_ucontext *uc, const struct trap_frame *f, uint64_t mask);
/* uc's registers back into f: x0-x30, sp, pc, and only NZCV of pstate
 * (EL0t, AArch64, nothing masked). 0, or -1 with f untouched (pc not a
 * user address, flags not 0). */
int sig_uc_to_frame(struct trap_frame *f, const struct c2o_ucontext *uc);
/* A frame a hook rewrote: SPSR down to NZCV; 0, or -1 if the pc isn't a
 * user address. */
int sig_frame_sanitize(struct trap_frame *f);
#endif
