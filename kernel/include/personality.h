/* Personalities: the system call ABI a process speaks. Each process carries
 * one, chosen by the binary loader at exec (from the program's ELF note, or
 * by a pack's format), and every SVC it makes goes to that personality's
 * table. The SVC immediate must match the personality's gate, or the
 * process is killed (it is running code built for another ABI).
 *
 * K8 (module API 2): a personality may bring a pers_ops table: hooks into
 * exec (extra pages, an interpreter, its own stack layout and first
 * registers), private data per process with exit and thread hooks, a
 * return convention for errors, and how TPIDRRO_EL0 is filled. No ops (0)
 * means the native behaviour everywhere. See exec.h and services.h. */
#ifndef C2O_PERSONALITY_H
#define C2O_PERSONALITY_H
#include <stdint.h>

struct trap_frame;
struct process;
struct exec_ctx;
struct pers_ops;
struct pers_fault;
struct pers_signal;

struct personality {
    const char *name;
    uint16_t svc_imm;          /* the immediate in `svc #imm` */
    uint8_t nr_reg;            /* which x register holds the call number */
    /* Run the call in f (number in f->x[nr_reg]); results go into f, best
     * through svc_result (services.h). Only x0-x30, sp_el0, elr and the
     * SPSR's NZCV flags may change: syscall_entry puts every other SPSR
     * bit back afterwards. */
    void (*dispatch)(struct trap_frame *f);
    const struct pers_ops *ops;   /* K8; 0 = native behaviour */
};

/* K9: version 2 adds fault and signal at the end; version 1 tables are
 * still taken (and never read past thread_exit/exit). */
#define PERS_OPS_VERSION 2

/* pers_ops.flags */
#define PERS_TPIDRRO_CPU 1     /* TPIDRRO_EL0 = the CPU number (Windows); else the process's value */

/* pers_ops.ret: how svc_result reports a result r */
#define PERS_RET_NATIVE 0      /* x0 = r (negative = C2O_E* error) */
#define PERS_RET_CARRY  1      /* r >= 0: C clear, x0 = r; r < 0: C set, x0 = map_error(r) (Darwin) */

/* exit hook reasons */
#define PERS_EXIT_PROCESS 0    /* the process is ending (its own thread; may sleep) */
#define PERS_EXIT_EXEC    1    /* exec replaced its program; data was the old program's */
#define PERS_EXIT_ABORT   2    /* a build that made data failed, or the process never ran */

struct pers_ops {
    uint32_t version;          /* PERS_OPS_VERSION */
    uint32_t flags;            /* PERS_* flags */
    uint32_t ret;              /* PERS_RET_* */
    uint32_t reserved;         /* 0 */
    /* PERS_RET_CARRY: a C2O_E* error (negative) to the value x0 carries. */
    long (*map_error)(long err);
    /* exec, in this order (each optional; exec.h has the context):
     * exec_setup after the main image is mapped and fixed up (map an
     * interpreter or extra pages, set x->pers_data, x->entry, x->stack_*);
     * build_stack once the stack is mapped (write it, set x->sp and
     * x->reg[]); absent, the native layout is built (argv, envp; x0 = argc,
     * x1 = argv, x2 = envp). 0, or a negative C2O_E* error (exec fails,
     * and the exit hook gets x->pers_data with PERS_EXIT_ABORT). */
    int (*exec_setup)(struct exec_ctx *x);
    int (*build_stack)(struct exec_ctx *x);
    /* A thread of p is about to enter EL0 for the first time with frame f
     * (its first thread too, after exec): set per-thread registers (x18).
     * Interrupts on; it may sleep. The SPSR is reset afterwards. */
    void (*thread_start)(struct process *p, struct trap_frame *f);
    /* A thread of p is ending (before exit, for the last one; also its
     * program's thread when exec replaces it, before exit(PERS_EXIT_EXEC)). */
    void (*thread_exit)(struct process *p);
    /* Give back data (what exec_setup put in pers_data) for p; why is a
     * PERS_EXIT_* reason. Called exactly once per non-0 data. */
    void (*exit)(struct process *p, void *data, int why);
    /* ---- version 2 (K9) ---- */
    /* An exception from EL0 the kernel didn't serve (or a guard page it
     * did: PERS_EXC_GUARD, the access goes ahead when retried). It may
     * rewrite f to run a handler (SEH: CONTEXT and EXCEPTION_RECORD below
     * sp, pc at the dispatcher) and return 1; 0 = the native rule
     * (signals); < 0 = kill. Interrupts on; it may sleep and copy to the
     * process. A rewritten frame is sanitised: SPSR = NZCV only, pc below
     * USER_TOP or the process is killed. */
    int (*fault)(struct process *p, struct trap_frame *f, const struct pers_fault *info);
    /* Build this personality's frame for a caught signal (d has the
     * signal, its info, the action and the context to save in C2O's
     * layout) and point f at the handler: 0, or < 0 to kill. Sanitised
     * as above. Absent: the native frame (struct c2o_sigframe). */
    int (*signal)(struct process *p, struct trap_frame *f, const struct pers_signal *d);
};

/* pers_fault.kind */
#define PERS_EXC_ACCESS     1  /* data or instruction abort: far, access */
#define PERS_EXC_GUARD      2  /* a one-shot guard page was touched (served) */
#define PERS_EXC_ALIGN      3  /* alignment: data, pc or sp */
#define PERS_EXC_ILLEGAL    4  /* undefined instruction, system register, WFI/WFE, FPAC */
#define PERS_EXC_BREAKPOINT 5  /* BRK #imm */
#define PERS_EXC_FP         6  /* a trapped FP exception */

struct pers_fault {
    uint32_t kind;             /* PERS_EXC_* */
    uint32_t access;           /* 1 read, 2 write, 4 fetch (aborts, guards) */
    uint64_t esr, far;         /* far: aborts, guards and alignment only */
    uint32_t brk;              /* the BRK immediate */
    uint32_t growth;           /* guard: a new guard page appeared under it (a stack growing) */
};

#include "c2o_abi.h"
struct pers_signal {
    int sig;
    struct c2o_siginfo info;
    struct c2o_sigaction act;
    struct c2o_ucontext uc;    /* the interrupted registers, FP and mask, ready to save */
};

/* K9: a personality's v2 hooks, or 0 (no ops, or a version 1 table). */
struct personality;
int (*pers_fault_hook(const struct personality *p))(struct process *, struct trap_frame *, const struct pers_fault *);
int (*pers_signal_hook(const struct personality *p))(struct process *, struct trap_frame *, const struct pers_signal *);

#define PERSONALITY_MAX 8

/* 0, or -1 if full, incomplete (ops of another version, an unknown return
 * convention, carry without map_error), or its name or gate is taken. */
int personality_register(const struct personality *p);
const struct personality *personality_find(const char *name);
void personality_reset(void);   /* tests */

extern const struct personality native_personality;   /* "c2o", svc #0xC2, x8 */
extern const struct personality test_personality;     /* "test", svc #0x7E, x16 */
/* K7: a personality found with a use held (a process keeps one for its
 * life, so the module that owns it can't unload), and removal: 0,
 * REG_ENOENT, or REG_EBUSY while used. */
const struct personality *personality_get(const char *name);
void personality_put(const struct personality *p);
int personality_unregister(const struct personality *p);

/* K8 (syscall.c): run native call nr with f's arguments and return its
 * result; report a result in the calling personality's convention. */
long svc_native(struct trap_frame *f, uint64_t nr);
void svc_result(struct trap_frame *f, long r);
#endif
