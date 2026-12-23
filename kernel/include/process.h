/* User processes (K5): one thread each, their own TTBR0 tables tagged with
 * an ASID (the kernel half is shared), a personality chosen at exec, and
 * FP/SIMD state saved at every switch. */
#ifndef C2O_PROCESS_H
#define C2O_PROCESS_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "kmutex.h"
#include "pgtable.h"
#include "spinlock.h"
#include "thread.h"
#include "uvm.h"
#include "vfs.h"

struct personality;
struct spawn_req;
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
    int pid;
    volatile int state;        /* enum proc_state, under proc_lock */
    struct process *parent;    /* 0: the kernel */
    /* The program in front it belongs to, by pid (signal.c): inherited, so
     * it holds when a parent in between ends. 0: none (a shell's own). */
    int job;
    struct cred *cred;         /* U1: who it is; set before it runs, never changed */
    int waited;                /* someone is waiting for it */
    int spawned;               /* its spawner has finished with it: it may be waited for */
    /* K9: the thread wait joins: the first one until the process ends,
     * then the one that ended it (every other is reaped by then). */
    struct thread *thread;
    struct uvm vm;             /* TTBR0 tables and regions (vm.pt: the tables) */
    uint16_t asid;
    const struct personality *pers;
    /* K7: the personality an exec just replaced. It is given back by
     * syscall_entry once the old one's dispatch has returned (that code
     * may live in a module), never inside the call. */
    const struct personality *old_pers;
    /* K8: the personality's data for this program (exec_setup made it;
     * its exit hook gets it back exactly once). */
    void *pers_data;
    uint32_t exit_value;       /* the 32-bit value it ended with */
    int exit_status;           /* and its status (value & 0xff, or a kill status) */
    int exiting;               /* its end has begun: the exit hooks ran or are running */
    uint64_t start_pc, start_sp, start_reg[31];   /* the first EL0 registers */
    uint64_t stack_lo;         /* the lowest address of its stack (fault reports) */
    struct waitq child_wq;     /* woken when one of its children ends */
    struct fdtable fds;        /* every thread's (locked) */
    /* K10: the working directory, canonical (path.h): a shared, counted
     * string (0 = "/"), swapped by chdir under fds.lock. Use
     * process_cwd_get/cwd_put around any use: another thread may chdir. */
    struct cwd *cwd;
    char name[PROC_NAME_MAX];  /* the program file's name */
    /* K9: threads (uthread.h), under proc_lock */
    struct uthread *threads;   /* every record not yet freed */
    int nthreads;              /* kernel threads not yet reaped */
    int nrecords;              /* records in the list (C2O_THREAD_MAX) */
    struct uthread *single;    /* the thread ending or exec'ing it: the others end */
    int ending;                /* its exit has begun (single stays set) */
    int kill_req;              /* killed from outside: the first thread to see it ends it */
    int kill_status;
    uint32_t kill_value;
    struct waitq thread_wq;    /* a thread ended or was reaped */
    struct kmutex vm_lock;     /* its address space (uvm) and every copy to or from it */
    /* K9: signals (signal.c), under proc_lock */
    uint64_t sigpending;       /* sent to the process: any thread not blocking one takes it */
    int32_t sigpid[C2O_NSIG];  /* who sent each */
    struct c2o_sigaction sigact[C2O_NSIG];
};

/* K10: working directories (paths up to 4 KiB, so on the heap, shared
 * by a parent and its children until one of them changes it). */
struct cwd {
    uint32_t refs;             /* atomic */
    char s[];                  /* NUL-terminated */
};
/* A new one holding s (one reference), or 0 when out of memory. */
struct cwd *cwd_new(const char *s);
/* A reference to p's working directory (0 means "/"); cwd_put it. */
struct cwd *process_cwd_get(struct process *p);
void cwd_put(struct cwd *c);
static inline const char *cwd_str(const struct cwd *c) { return c ? c->s : "/"; }
/* chdir: p's working directory becomes s. 0 or C2O_ENOMEM. */
int process_set_cwd(struct process *p, const char *s);

/* K9: slots, pids, thread lists, kills and signals (rank LOCK_RANK_PROC). */
extern struct spinlock proc_lock;
extern struct process procs[PROC_MAX];   /* the slots, under proc_lock */
int proc_new_id_locked(void);           /* the next pid or thread id */

/* Register the built-in formats and personalities. */
void process_init(void);
/* Start the program file at path (NUL-terminated, relative to the
 * parent's working directory) with arguments in the spawn format
 * (c2o_abi.h; args_len 0: argv = { path }). parent 0 = the kernel: the
 * child gets the console as fd 0-2 and "/" as its directory; otherwise it
 * inherits the parent's fd 0-2 and directory. Returns the pid, or a
 * negative C2O_E* error. */
int process_spawn(const char *path, const char *args, size_t args_len, struct process *parent);
/* K8: the same with an environment and a start-up block (exec.h). */
int process_spawnx(const struct spawn_req *req, struct process *parent);
/* K9: and with the child's descriptors from the parent's by map
 * (fd_copy; map 0: fd 0-2 as before). */
int process_spawnx_fds(const struct spawn_req *req, struct process *parent, const int32_t *map, long nmap);
/* Replace the calling process's program (from its system call, frame f).
 * On success the frame enters the new program and the result is the argc
 * its x0 must hold; on failure (negative) the old program carries on. */
long process_exec(struct trap_frame *f, const char *path, const char *args, size_t args_len);
/* K8: the same with an environment and a start-up block. On success the
 * frame holds the new program's first registers (p->exec_done is set, so
 * no result is written over them) and the result is 0. */
long process_execx(struct trap_frame *f, const struct spawn_req *req);
/* Check spawn/exec arguments: argc, or C2O_EINVAL / C2O_E2BIG. */
int process_args_check(const char *args, size_t len);
/* Wait for a child of the caller's process (or of the kernel, from a
 * kernel thread) to end and free it: pid > 0 that child, -1 any. Returns
 * its pid, 0 with C2O_WNOHANG when none has ended, or C2O_ECHILD. */
int process_wait(int pid, int *status, int flags);
/* K8: the same, also giving the 32-bit exit value (value may be 0). */
int process_wait_full(int pid, int *status, uint32_t *value, int flags);
/* Wait for every process whose parent is the kernel (orphans included);
 * returns how many. */
int process_reap_kernel_children(void);
/* K11b: 1 if process_wait(pid) would return one now, 0 if not yet,
 * C2O_ECHILD if there is none. A queue to wait on: p->child_wq. */
int process_child_ready(struct process *p, int pid);
/* Make pid the init process: processes whose parent ends become its
 * children (the kernel's once it has ended too). */
void process_set_init(int pid);
__attribute__((noreturn)) void process_exit(int code);
/* K8: end with a 32-bit exit value; the status is value & 0xff. */
__attribute__((noreturn)) void process_exit_value(uint32_t value);
/* K9: end with both a status and a 32-bit value (kills from outside). */
__attribute__((noreturn)) void process_exit_status(int status, uint32_t value);
/* K8: TPIDRRO_EL0 for the calling thread (K9: per thread), and this CPU now. */
void process_set_tpidrro(uint64_t value);

/* K8 part b (vmcall.c): the process's memory. Results as the native calls
 * (c2o_abi.h): an address or 0, or a negative C2O_E* error. */
struct c2o_vminfo;
void vm_calls_init(void);
long vm_mmap(struct process *p, uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off);
int vm_munmap(struct process *p, uint64_t addr, uint64_t len);
int vm_mprotect(struct process *p, uint64_t addr, uint64_t len, unsigned prot);
int vm_query(struct process *p, uint64_t va, struct c2o_vminfo *out);
/* A fault from EL0 the address space can serve (demand page, file page,
 * guard page): 1 if served; *guard tells whether a guard page was used
 * up (2: and the guard moved down: a stack growing). */
int vm_user_fault(struct process *p, struct trap_frame *f, int *guard);
/* vfs_read/vfs_write on user memory, through a kernel buffer: no user
 * memory is touched while the VFS lock is held (K9: the address space's
 * lock is taken outside the VFS's, never inside). */
long vm_vfs_io(struct process *p, struct file *fl, uint64_t buf, uint64_t len, int to_user);
/* Kill the current process for a fault taken in it (report already printed). */
__attribute__((noreturn)) void process_kill(int status);
struct process *process_current(void);   /* 0 in a kernel thread */
int process_count(void);
/* U1: may the caller end or change the process pid: 0, C2O_EPRIV or C2O_ESRCH.
 * Pids are never reused and credentials never change, so the answer holds. */
int process_may_control(int pid);                 /* slots in use */
int process_alive(int pid);              /* started and not yet ended */

/* From the scheduler, lock held: switch FP/SIMD, TPIDR_EL0 and TTBR0. */
void proc_switch(struct thread *prev, struct thread *next);

/* EL0 traps (trap.c). user_fault returns only when the fault was served
 * (a page brought in): the program then retries the access. */
void syscall_entry(struct trap_frame *f);
void user_fault(struct trap_frame *f, uint64_t vector);

void fpsimd_save(struct fpstate *s);
void fpsimd_load(const struct fpstate *s);
#endif
