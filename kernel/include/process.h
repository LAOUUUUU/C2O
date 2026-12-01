/* User processes (K5): one thread each, their own TTBR0 tables tagged with
 * an ASID (the kernel half is shared), a personality chosen at exec, and
 * FP/SIMD state saved at every switch. */
#ifndef C2O_PROCESS_H
#define C2O_PROCESS_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "pgtable.h"
#include "thread.h"
#include "vfs.h"

struct personality;
struct thread;
struct trap_frame;

#define PROC_MAX 64
#define PROC_NAME_MAX 16

enum proc_state { P_FREE = 0, P_NEW, P_LIVE, P_ZOMBIE };

struct fpstate {
    uint64_t v[64];            /* q0-q31 */
    uint64_t fpcr, fpsr;
} __attribute__((aligned(16)));

struct process {
    struct fpstate fp;         /* fpsimd.S: q0-q31 at 0, fpcr 512, fpsr 520 */
    int pid;
    volatile int state;        /* enum proc_state, under proc_lock */
    struct process *parent;    /* 0: the kernel */
    int waited;                /* someone is waiting for it */
    int spawned;               /* its spawner has finished with it: it may be waited for */
    struct thread *thread;
    struct pgtable pt;         /* TTBR0 tables */
    uint16_t asid;
    const struct personality *pers;
    /* K7: the personality an exec just replaced. It is given back by
     * syscall_entry once the old one's dispatch has returned (that code
     * may live in a module), never inside the call. */
    const struct personality *old_pers;
    uint64_t entry, sp, argc, argv, tpidr;   /* the first EL0 registers */
    struct waitq child_wq;     /* woken when one of its children ends */
    struct fdtable fds;        /* its own thread's (and its spawner's, before it runs) */
    char cwd[C2O_PATH_MAX];    /* canonical (path.h) */
    char name[PROC_NAME_MAX];  /* the program file's name */
};

/* Register the built-in formats and personalities. */
void process_init(void);
/* Start the program file at path (NUL-terminated, relative to the
 * parent's working directory) with arguments in the spawn format
 * (c2o_abi.h; args_len 0: argv = { path }). parent 0 = the kernel: the
 * child gets the console as fd 0-2 and "/" as its directory; otherwise it
 * inherits the parent's fd 0-2 and directory. Returns the pid, or a
 * negative C2O_E* error. */
int process_spawn(const char *path, const char *args, size_t args_len, struct process *parent);
/* Replace the calling process's program (from its system call, frame f).
 * On success the frame enters the new program and the result is the argc
 * its x0 must hold; on failure (negative) the old program carries on. */
long process_exec(struct trap_frame *f, const char *path, const char *args, size_t args_len);
/* Check spawn/exec arguments: argc, or C2O_EINVAL / C2O_E2BIG. */
int process_args_check(const char *args, size_t len);
/* Wait for a child of the caller's process (or of the kernel, from a
 * kernel thread) to end and free it: pid > 0 that child, -1 any. Returns
 * its pid, 0 with C2O_WNOHANG when none has ended, or C2O_ECHILD. */
int process_wait(int pid, int *status, int flags);
/* Wait for every process whose parent is the kernel (orphans included);
 * returns how many. */
int process_reap_kernel_children(void);
/* Make pid the init process: processes whose parent ends become its
 * children (the kernel's once it has ended too). */
void process_set_init(int pid);
__attribute__((noreturn)) void process_exit(int code);
/* Kill the current process for a fault taken in it (report already printed). */
__attribute__((noreturn)) void process_kill(int status);
struct process *process_current(void);   /* 0 in a kernel thread */
int process_count(void);                 /* slots in use */
int process_alive(int pid);              /* started and not yet ended */

/* From the scheduler, lock held: switch FP/SIMD, TPIDR_EL0 and TTBR0. */
void proc_switch(struct thread *prev, struct thread *next);

/* EL0 traps (trap.c). */
void syscall_entry(struct trap_frame *f);
__attribute__((noreturn)) void user_fault(struct trap_frame *f, uint64_t vector);

void fpsimd_save(struct fpstate *s);
void fpsimd_load(const struct fpstate *s);
#endif
