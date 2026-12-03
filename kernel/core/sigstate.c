/* Signal rules (sigstate.h). Our own code, from the K9 design note and the
 * Arm ARM (ESR_EL1 exception classes and data fault status codes, the
 * SPSR_EL1 layout: N Z C V are bits 31-28). */
#include "sigstate.h"

#define EC_WFX    0x01
#define EC_SYSREG 0x18
#define EC_FP32   0x28
#define EC_FP64   0x2c
#define DFSC_ALIGN 0x21

/* user/lib/thr.S's restorer finds the context 32 bytes into the frame. */
_Static_assert(__builtin_offsetof(struct c2o_sigframe, uc) == 32, "c2o_sigframe layout");
_Static_assert(sizeof(struct c2o_sigframe) % 16 == 0, "c2o_sigframe keeps sp aligned");
_Static_assert(__builtin_offsetof(struct c2o_ucontext, v) % 16 == 0, "q registers aligned");

int sig_valid(int sig) { return sig > 0 && sig < C2O_NSIG; }

int sig_disposition(int sig, const struct c2o_sigaction *a) {
    if (sig == C2O_SIGKILL) return SIGACT_TERM;
    if (a->handler == C2O_SIG_IGN) return SIGACT_IGNORE;
    if (a->handler != C2O_SIG_DFL) return SIGACT_HANDLER;
    return sig == C2O_SIGCHLD ? SIGACT_IGNORE : SIGACT_TERM;
}

int sig_pick(uint64_t pending, uint64_t mask) {
    uint64_t ready = pending & SIG_ALL & ~(mask & SIG_BLOCKABLE);
    return ready ? __builtin_ctzll(ready) : 0;
}

int sig_mask_apply(uint64_t *mask, int how, uint64_t set) {
    uint64_t m = *mask;
    switch (how) {
    case C2O_SIG_BLOCK: m |= set; break;
    case C2O_SIG_UNBLOCK: m &= ~set; break;
    case C2O_SIG_SETMASK: m = set; break;
    default: return -1;
    }
    *mask = m & SIG_BLOCKABLE;
    return 0;
}

static int user_addr(uint64_t a) { return a >= USER_MIN && a < USER_TOP; }

int sig_action_check(int sig, const struct c2o_sigaction *a) {
    if (!sig_valid(sig) || sig == C2O_SIGKILL) return C2O_EINVAL;
    if (a->flags & ~(uint64_t)(C2O_SA_ONSTACK | C2O_SA_RESETHAND | C2O_SA_NODEFER)) return C2O_EINVAL;
    if (a->handler == C2O_SIG_DFL || a->handler == C2O_SIG_IGN) return 0;
    return user_addr(a->handler) && user_addr(a->restorer) ? 0 : C2O_EINVAL;
}

void sig_action_clean(struct c2o_sigaction *a) { a->mask &= SIG_BLOCKABLE; }

uint64_t sig_handler_mask(uint64_t cur, int sig, const struct c2o_sigaction *a) {
    uint64_t m = cur | a->mask;
    if (!(a->flags & C2O_SA_NODEFER)) m |= C2O_SIGBIT(sig);
    return m & SIG_BLOCKABLE;
}

int sig_from_fault(uint64_t esr, int *code) {
    uint32_t ec = (uint32_t)(esr >> 26);
    *code = C2O_SI_FAULT;
    switch (ec) {
    case EC_DABT_LOWER:
    case EC_IABT_LOWER:
        return (esr & 0x3f) == DFSC_ALIGN ? C2O_SIGBUS : C2O_SIGSEGV;
    case EC_PC_ALIGN:
    case EC_SP_ALIGN:
        return C2O_SIGBUS;
    case EC_BRK64:
        return C2O_SIGTRAP;
    case EC_FP32:
    case EC_FP64:
        return C2O_SIGFPE;
    case EC_SVC64:
    case EC_SERROR:
        return 0;
    default:   /* undefined instruction, WFI/WFE, system registers, FPAC, ... */
        (void)EC_WFX;
        (void)EC_SYSREG;
        return C2O_SIGILL;
    }
}

uint64_t sig_frame_addr(uint64_t sp, uint64_t alt_base, uint64_t alt_size, int onstack, uint64_t size) {
    uint64_t lo = USER_MIN, top = sp;
    if (onstack && alt_size) {
        int on_alt = sp > alt_base && sp <= alt_base + alt_size;
        lo = alt_base;
        top = on_alt ? sp : alt_base + alt_size;
    }
    if (top > USER_TOP || top < lo || top - lo < size) return 0;
    uint64_t at = (top - size) & ~15ull;
    return at >= lo && at >= USER_MIN ? at : 0;
}

void sig_uc_from_frame(struct c2o_ucontext *uc, const struct trap_frame *f, uint64_t mask) {
    for (int i = 0; i < 31; i++) uc->x[i] = f->x[i];
    uc->sp = f->sp_el0;
    uc->pc = f->elr;
    uc->pstate = f->spsr & SIG_NZCV;
    uc->sigmask = mask;
    uc->flags = 0;
}

int sig_uc_to_frame(struct trap_frame *f, const struct c2o_ucontext *uc) {
    if (uc->pc >= USER_TOP || uc->flags) return -1;
    for (int i = 0; i < 31; i++) f->x[i] = uc->x[i];
    f->sp_el0 = uc->sp;
    f->elr = uc->pc;
    f->spsr = uc->pstate & SIG_NZCV;
    return 0;
}

int sig_frame_sanitize(struct trap_frame *f) {
    f->spsr &= SIG_NZCV;
    return f->elr < USER_TOP ? 0 : -1;
}
