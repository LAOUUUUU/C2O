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

#define PERS_OPS_VERSION 1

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
};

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
