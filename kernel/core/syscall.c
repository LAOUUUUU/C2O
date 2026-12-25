/* System call entry and the two built-in personalities. Our own code.
 *
 * Every SVC from EL0 lands in syscall_entry. The immediate (ESR_EL1
 * ISS[15:0] for an SVC from AArch64, Arm ARM D23.2.41) must be the gate of
 * the process's personality; otherwise the program was built for another
 * ABI and is killed. The call then runs with interrupts on, through that
 * personality's own table.
 *
 * K6: file calls go through the process's descriptor table to the VFS;
 * paths and arguments are copied in first (never used in place).
 *
 * K8: a dispatcher may change x0-x30 and the SPSR's NZCV flags (Darwin
 * reports errors in C); every other SPSR bit (the exception level, the
 * interrupt masks, PAN, single step...) is put back after it returns.
 * Results go out in the personality's convention (svc_result); after an
 * exec that worked the frame already holds the new program's registers. */
#include "c2o_abi.h"
#include "cred.h"
#include "chan.h"
#include "clock.h"
#include "disk_boot.h"
#include "exec.h"
#include "futex.h"
#include "kernel.h"
#include "kmalloc.h"
#include "netk.h"
#include "pack.h"
#include "path.h"
#include "personality.h"
#include "pipe.h"
#include "process.h"
#include "shm.h"
#include "random.h"
#include "signal.h"
#include "sysreg.h"
#include "thread.h"
#include "timerfd.h"
#include "waitmany.h"
#include "timer.h"
#include "trap.h"
#include "uaccess.h"
#include "uthread.h"
#include "vfs.h"

#define SPSR_NZCV (0xfull << 28)
#define SPSR_C    (1ull << 29)

void syscall_entry(struct trap_frame *f) {
    struct process *p = process_current();
    if (!p) panic("SVC from EL0 without a process");
    uint16_t imm = (uint16_t)(f->esr & 0xffff);
    if (imm != p->pers->svc_imm) {
        kprintf("c2o: process %d '%s' killed: svc #0x%x is not the gate of its personality '%s' "
                "(svc #0x%x)\n", p->pid, p->name, imm, p->pers->name, p->pers->svc_imm);
        process_kill(C2O_STATUS_GATE);
    }
    uint64_t keep = f->spsr & ~SPSR_NZCV;
    struct uthread *ut = uthread_current();
    ut->exec_done = 0;
    irq_enable_local();
    p->pers->dispatch(f);
    if (ut->exec_done) keep = 0;             /* a new program (or sigreturn): the frame's SPSR is fresh */
    ut->exec_done = 0;
    f->spsr = keep | (f->spsr & SPSR_NZCV);
    /* After an exec, the old personality's dispatch (perhaps a module's
     * code) has returned: only now may its module unload. */
    if (p->old_pers) {
        personality_put(p->old_pers);
        p->old_pers = 0;
    }
    irq_disable_local();
}

/* Console output for the test personality (no descriptor table there). */
static long write_console(struct process *p, uint64_t buf, uint64_t len) {
    struct file *f = fd_get(&p->fds, 1);
    if (!f) return C2O_EBADF;
    long r = vm_vfs_io(p, f, buf, len > 4096 ? 4096 : len, 0);
    vfs_close(f);
    return r;
}

/* A (pointer, length) path from user memory into buf[C2O_PATH_MAX]. */
static int copy_path(struct process *p, uint64_t at, uint64_t len, char *buf) {
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    if (copy_from_user(&p->vm.pt, buf, at, len)) return C2O_EFAULT;
    buf[len] = 0;
    return strlen(buf) == len ? (int)len : C2O_EINVAL;
}

/* K10: a user path into a fresh page-sized buffer (4 KiB paths can't sit
 * on a 16 KiB kernel stack): its length and *out (path_put it), or an
 * error and nothing to put. */
static int get_path(struct process *p, uint64_t at, uint64_t len, char **out) {
    *out = 0;
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    char *b = path_get();
    if (!b) return C2O_ENOMEM;
    int r = copy_path(p, at, len, b);
    if (r < 0) path_put(b);
    else *out = b;
    return r;
}

static uint64_t ms_now(void) {
    uint64_t c = counter_now(), hz = counter_freq();
    return c / hz * 1000 + c % hz * 1000 / hz;
}

/* ---- native C2O: svc #0xC2, number in x8, arguments x0-x5 ---- */
/* The parent sees code & 0xff; the full 32 bits are kept as its exit value. */
static long sys_exit(struct process *p, struct trap_frame *f) { (void)p; process_exit_value((uint32_t)f->x[0]); }

/* K9: fd_get gives a reference of our own (another thread may close the
 * fd meanwhile); every call gives it back. */
static long sys_write(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    long r = vm_vfs_io(p, fl, f->x[1], f->x[2], 0);
    vfs_close(fl);
    return r;
}

static long sys_read(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    /* Only the bytes returned must be writable: the read asks for no more
     * than the writable bytes at buf hold (vm_vfs_io). */
    long r = vm_vfs_io(p, fl, f->x[1], f->x[2], 1);
    vfs_close(fl);
    return r;
}

static long sys_open(struct process *p, struct trap_frame *f) {
    /* K10: x3 is the new file's mode, read only with CREATE (callers
     * from before K10, and personality modules, may leave it unset). */
    uint64_t mode = f->x[2] & C2O_O_CREATE ? f->x[3] : 0;
    if (f->x[2] > 0xffff || (mode & ~(uint64_t)C2O_MODE_SET) > 07777) return C2O_EINVAL;
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    struct file *fl;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_open_mode(cwd_str(cw), path, (size_t)r, (unsigned)f->x[2], (uint32_t)mode, &fl);
        cwd_put(cw);
    }
    path_put(path);
    if (r) return r;
    if ((r = fd_install(&p->fds, fl)) < 0) vfs_close(fl);
    return r;
}

static long sys_close(struct process *p, struct trap_frame *f) { return fd_close(&p->fds, (long)f->x[0]); }

static long sys_seek(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    long whence = (long)f->x[2];
    long r = vfs_seek(fl, (int64_t)f->x[1], whence < 0 || whence > C2O_SEEK_END ? -1 : (int)whence);
    vfs_close(fl);
    return r;
}

static long sys_stat(struct process *p, struct trap_frame *f) {
    struct c2o_stat st;
    if (uaccess_check(&p->vm.pt, f->x[2], sizeof st, 1)) return C2O_EFAULT;
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_stat(cwd_str(cw), path, (size_t)r, &st);
        cwd_put(cw);
    }
    path_put(path);
    if (r) return r;
    return copy_to_user(&p->vm.pt, f->x[2], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_fstat(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    struct c2o_stat st;
    if (!fl) return C2O_EBADF;
    vfs_fstat(fl, &st);
    vfs_close(fl);
    return copy_to_user(&p->vm.pt, f->x[1], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_readdir(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    struct c2o_dirent e;
    if (!fl) return C2O_EBADF;
    int r = C2O_EFAULT;
    if (!uaccess_check(&p->vm.pt, f->x[1], sizeof e, 1)) {   /* before an entry is used up */
        r = vfs_readdir(fl, &e);
        if (r == 1 && copy_to_user(&p->vm.pt, f->x[1], &e, sizeof e)) r = C2O_EFAULT;
    }
    vfs_close(fl);
    return r;
}

static long sys_mkdir(struct process *p, struct trap_frame *f) {
    char *path;
    if ((f->x[2] & ~(uint64_t)C2O_MODE_SET) > 07777) return C2O_EINVAL;   /* U1: x2 is the mode */
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_mkdir_mode(cwd_str(cw), path, (size_t)r, (uint32_t)f->x[2]);
        cwd_put(cw);
    }
    path_put(path);
    return r;
}

static long sys_unlink(struct process *p, struct trap_frame *f) {
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_unlink(cwd_str(cw), path, (size_t)r);
        cwd_put(cw);
    }
    path_put(path);
    return r;
}

static long sys_chdir(struct process *p, struct trap_frame *f) {
    char *path, *dir = path_get();
    if (!dir) return C2O_ENOMEM;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r >= 0) {
        {
            struct cwd *cw = process_cwd_get(p);
            r = vfs_resolve_dir(cwd_str(cw), path, (size_t)r, dir);
            cwd_put(cw);
        }
        path_put(path);
        if (!r) r = process_set_cwd(p, dir);   /* K10: swapped, never written in place */
    }
    path_put(dir);
    return r;
}

static long sys_getcwd(struct process *p, struct trap_frame *f) {
    struct cwd *cw = process_cwd_get(p);
    const char *s = cwd_str(cw);
    size_t n = strlen(s);
    long r = f->x[1] < n + 1 ? C2O_E2BIG : copy_to_user(&p->vm.pt, f->x[0], s, n + 1) ? C2O_EFAULT : (long)n;
    cwd_put(cw);
    return r;
}

static long sys_yield(struct process *p, struct trap_frame *f) { (void)p; (void)f; thread_yield(); return 0; }

static long sys_sleep_ms(struct process *p, struct trap_frame *f) {
    (void)p;
    uint64_t ms = f->x[0];
    if (ms > 3600 * 1000) return C2O_EINVAL;
    return thread_sleep_intr(ms) == SCHED_INTR ? C2O_EINTR : 0;   /* K9: a signal ends it */
}

/* U1 */
static long sys_getcred(struct process *p, struct trap_frame *f) {
    struct c2o_cred c;
    cred_describe(p->cred, &c);
    return copy_to_user(&p->vm.pt, f->x[0], &c, sizeof c) ? C2O_EFAULT : 0;
}
static long sys_getpid(struct process *p, struct trap_frame *f) { (void)f; return p->pid; }

/* Path and arguments for spawn and exec, copied in and checked. */
static int copy_prog(struct process *p, struct trap_frame *f, char *path, char *args) {
    if (!path) return C2O_ENOMEM;
    int r = copy_path(p, f->x[0], f->x[1], path);
    if (r < 0) return r;
    if (f->x[3] > C2O_ARGS_MAX) return C2O_E2BIG;
    if (copy_from_user(&p->vm.pt, args, f->x[2], f->x[3])) return C2O_EFAULT;
    r = process_args_check(args, f->x[3]);
    return r < 0 ? r : 0;
}

static long sys_spawn(struct process *p, struct trap_frame *f) {
    char *path = path_get(), args[C2O_ARGS_MAX];
    int r = copy_prog(p, f, path, args);
    if (!r) r = process_spawn(path, args, f->x[3], p);
    path_put(path);
    return r;
}

static long sys_exec(struct process *p, struct trap_frame *f) {
    char *path = path_get(), args[C2O_ARGS_MAX];
    long r = copy_prog(p, f, path, args);
    if (!r) r = process_exec(f, path, args, f->x[3]);
    path_put(path);
    return r;
}

/* ---- K8: spawnx / execx ---- */
struct xreq {
    struct spawn_req r;
    char path[C2O_PATH_MAX];
    char *args, *env;
    void *startup;
    int32_t map[C2O_FD_MAX];  /* K9: C2O_SPAWNX_FDMAP */
    struct c2o_cred cred;     /* U1: C2O_SPAWNX_CRED */
    long nmap;                /* -1: none */
};

static void xreq_free(struct xreq *q) {
    kfree(q->args);
    kfree(q->env);
    kfree(q->startup);
}

/* A user block of len bytes (at most max) into a fresh kernel buffer. */
static int copy_block(struct process *p, uint64_t at, uint64_t len, uint64_t max, void **out) {
    *out = 0;
    if (!len) return 0;
    if (len > max) return C2O_E2BIG;
    if (!(*out = kmalloc(len))) return C2O_ENOMEM;
    return copy_from_user(&p->vm.pt, *out, at, len) ? C2O_EFAULT : 0;
}

static int copy_xreq(struct process *p, uint64_t at, struct xreq *q) {
    struct c2o_spawnx u;
    memset(q, 0, sizeof *q);
    q->nmap = -1;
    if (copy_from_user(&p->vm.pt, &u, at, sizeof u)) return C2O_EFAULT;
    if (u.flags & ~(uint64_t)(C2O_SPAWNX_FDMAP | C2O_SPAWNX_CRED)) return C2O_EINVAL;
    if (u.flags & C2O_SPAWNX_CRED) {
        struct c2o_spawnx_cred cx;
        if (copy_from_user(&p->vm.pt, &cx, at, sizeof cx) ||
            copy_from_user(&p->vm.pt, &q->cred, cx.cred, sizeof q->cred))
            return C2O_EFAULT;
    }
    if (u.flags & C2O_SPAWNX_FDMAP) {
        struct c2o_spawnx_fds fx;
        if (copy_from_user(&p->vm.pt, &fx, at, sizeof fx)) return C2O_EFAULT;
        if (fx.map_len > C2O_FD_MAX) return C2O_EINVAL;
        if (copy_from_user(&p->vm.pt, q->map, fx.map, fx.map_len * sizeof q->map[0])) return C2O_EFAULT;
        q->nmap = (long)fx.map_len;
    }
    int r = copy_path(p, u.path, u.path_len, q->path);
    if (r < 0) return r;
    if ((r = copy_block(p, u.args, u.args_len, C2O_ARGSX_MAX, (void **)&q->args)) ||
        (r = copy_block(p, u.env, u.env_len, C2O_ARGSX_MAX, (void **)&q->env)) ||
        (r = copy_block(p, u.startup, u.startup_len, C2O_STARTUP_MAX, &q->startup)))
        return r;
    if ((r = exec_strings_check(q->args, u.args_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX)) < 0 ||
        (r = exec_strings_check(q->env, u.env_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX)) < 0)
        return r;
    q->r = (struct spawn_req){ q->path, q->args, u.args_len, q->env, u.env_len, q->startup, u.startup_len,
                               u.flags & C2O_SPAWNX_CRED ? &q->cred : 0 };
    return 0;
}

static long sys_spawnx(struct process *p, struct trap_frame *f) {
    struct xreq *q = kmalloc(sizeof *q);
    if (!q) return C2O_ENOMEM;
    int r = copy_xreq(p, f->x[0], q);
    if (!r) r = q->nmap >= 0 ? process_spawnx_fds(&q->r, p, q->map, q->nmap) : process_spawnx(&q->r, p);
    xreq_free(q);
    kfree(q);
    return r;
}

static long sys_execx(struct process *p, struct trap_frame *f) {
    struct xreq *q = kmalloc(sizeof *q);
    if (!q) return C2O_ENOMEM;
    long r = copy_xreq(p, f->x[0], q);
    if (!r && (q->nmap >= 0 || q->r.cred)) r = C2O_EINVAL;   /* exec keeps the process's own descriptors, and who it is */
    if (!r) r = process_execx(f, &q->r);
    xreq_free(q);
    kfree(q);
    return r;
}

/* ---- K8 part b: memory ---- */
static long sys_mmap(struct process *p, struct trap_frame *f) {
    if (f->x[2] > 0xffff || f->x[3] > 0xffff) return C2O_EINVAL;
    return vm_mmap(p, f->x[0], f->x[1], (unsigned)f->x[2], (unsigned)f->x[3], (long)f->x[4], f->x[5]);
}

static long sys_munmap(struct process *p, struct trap_frame *f) { return vm_munmap(p, f->x[0], f->x[1]); }

static long sys_mprotect(struct process *p, struct trap_frame *f) {
    if (f->x[2] > 0xffff) return C2O_EINVAL;
    return vm_mprotect(p, f->x[0], f->x[1], (unsigned)f->x[2]);
}

static long sys_wait(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[1];
    int status;
    long pid = (long)f->x[0];
    if (pid != -1 && (pid <= 0 || pid > 0x7fffffff)) return C2O_ECHILD;
    if (f->x[2] & ~(uint64_t)C2O_WNOHANG) return C2O_EINVAL;
    if (at && uaccess_check(&p->vm.pt, at, sizeof status, 1)) return C2O_EFAULT;
    int r = process_wait((int)pid, &status, (int)f->x[2]);
    if (r > 0 && at && copy_to_user(&p->vm.pt, at, &status, sizeof status)) return C2O_EFAULT;
    return r;
}

static long sys_clock_ms(struct process *p, struct trap_frame *f) { (void)p; (void)f; return (long)ms_now(); }

/* ---- support packs (K7) ---- */
static long sys_pack_install(struct process *p, struct trap_frame *f) {
    char *path;
    if (!cred_has(p->cred, C2O_PRIV_PACKS)) return C2O_EPRIV;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = pack_install(cwd_str(cw), path);
        cwd_put(cw);
    }
    path_put(path);
    return r;
}

static long sys_pack_remove(struct process *p, struct trap_frame *f) {
    char name[C2PACK_NAME_MAX];
    if (!cred_has(p->cred, C2O_PRIV_PACKS)) return C2O_EPRIV;
    if (f->x[1] >= C2PACK_NAME_MAX) return f->x[1] >= C2O_PATH_MAX ? C2O_ENAMETOOLONG : C2O_ENOENT;
    int r = copy_path(p, f->x[0], f->x[1], name);
    if (r < 0) return r;
    return pack_remove(name);
}

static long sys_pack_list(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[0], max = f->x[1];
    if (max > PACK_MAX) max = PACK_MAX;
    if (max && uaccess_check(&p->vm.pt, at, max * sizeof(struct c2o_packinfo), 1)) return C2O_EFAULT;
    struct c2o_packinfo *buf = kmalloc(PACK_MAX * sizeof *buf);
    if (!buf) return C2O_ENOMEM;
    int n = pack_list(buf, PACK_MAX);
    uint64_t give = (uint64_t)n < max ? (uint64_t)n : max;
    int bad = give && copy_to_user(&p->vm.pt, at, buf, give * sizeof *buf);
    kfree(buf);
    return bad ? C2O_EFAULT : n;
}

/* ---- K9: threads, futex waits, signals, pipes ---- */
static long sys_thread_create(struct process *p, struct trap_frame *f) {
    struct c2o_thread_req req;
    if (copy_from_user(&p->vm.pt, &req, f->x[0], sizeof req)) return C2O_EFAULT;
    return uthread_create(p, &req, 0);
}

static long sys_thread_exit(struct process *p, struct trap_frame *f) {
    (void)p;
    uthread_exit((uint32_t)f->x[0]);
}

static long sys_thread_join(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[1];
    uint32_t v;
    long tid = (long)f->x[0];
    if (tid <= 0 || tid > 0x7fffffff || f->x[2] > 0xffff) return tid <= 0 || tid > 0x7fffffff ? C2O_ESRCH : C2O_EINVAL;
    if (at && uaccess_check(&p->vm.pt, at, sizeof v, 1)) return C2O_EFAULT;
    int r = uthread_join((int)tid, &v, (int)f->x[2]);
    if (r > 0 && at && !(f->x[2] & C2O_JOIN_DETACH) && copy_to_user(&p->vm.pt, at, &v, sizeof v)) return C2O_EFAULT;
    return r;
}

static long sys_gettid(struct process *p, struct trap_frame *f) {
    (void)p;
    (void)f;
    return uthread_current()->tid;
}

static long sys_futex_wait(struct process *p, struct trap_frame *f) {
    if (f->x[2] > 8) return C2O_EINVAL;
    return futex_wait(p, f->x[0], f->x[1], (unsigned)f->x[2], f->x[3]);
}

static long sys_futex_wake(struct process *p, struct trap_frame *f) {
    if (f->x[0] >= USER_TOP) return C2O_EINVAL;
    return futex_wake(p, f->x[0], (long)f->x[1]);
}

static long sys_sigaction(struct process *p, struct trap_frame *f) {
    struct c2o_sigaction a, old;
    if (f->x[1] && copy_from_user(&p->vm.pt, &a, f->x[1], sizeof a)) return C2O_EFAULT;
    if (f->x[2] && uaccess_check(&p->vm.pt, f->x[2], sizeof old, 1)) return C2O_EFAULT;
    if (f->x[0] >= C2O_NSIG) return C2O_EINVAL;
    int r = signal_action((int)f->x[0], f->x[1] ? &a : 0, f->x[2] ? &old : 0);
    if (!r && f->x[2] && copy_to_user(&p->vm.pt, f->x[2], &old, sizeof old)) return C2O_EFAULT;
    return r;
}

static long sys_sigmask(struct process *p, struct trap_frame *f) {
    uint64_t old;
    if (f->x[2] && uaccess_check(&p->vm.pt, f->x[2], sizeof old, 1)) return C2O_EFAULT;
    if (f->x[0] > C2O_SIG_SETMASK) return C2O_EINVAL;
    int r = signal_mask((int)f->x[0], f->x[1], &old);
    if (!r && f->x[2] && copy_to_user(&p->vm.pt, f->x[2], &old, sizeof old)) return C2O_EFAULT;
    return r;
}

static long sys_sigreturn(struct process *p, struct trap_frame *f) {
    (void)p;
    return signal_return(f, f->x[0]);
}

static long sys_kill(struct process *p, struct trap_frame *f) {
    (void)p;
    long pid = (long)f->x[0];
    if (pid <= 0 || pid > 0x7fffffff) return C2O_ESRCH;
    if (f->x[1] >= C2O_NSIG) return C2O_EINVAL;
    return signal_send((int)pid, 0, (int)f->x[1]);
}

static long sys_tkill(struct process *p, struct trap_frame *f) {
    (void)p;
    long tid = (long)f->x[0];
    if (tid <= 0 || tid > 0x7fffffff) return C2O_ESRCH;
    if (f->x[1] >= C2O_NSIG) return C2O_EINVAL;
    return signal_send(0, (int)tid, (int)f->x[1]);
}

static long sys_sigaltstack(struct process *p, struct trap_frame *f) {
    (void)p;
    return signal_altstack(f->x[0], f->x[1], f->sp_el0);
}

static long sys_pipe(struct process *p, struct trap_frame *f) {
    int32_t out[2];
    int fds[2];
    struct file *rd, *wr;
    if (uaccess_check(&p->vm.pt, f->x[0], sizeof out, 1)) return C2O_EFAULT;
    int r = pipe_create(&rd, &wr);
    if (r) return r;
    /* An extra reference each until the result is out: another thread may
     * close the new fds meanwhile, and the files must not be freed (and
     * their addresses reused) under us. */
    vfs_dup(rd);
    vfs_dup(wr);
    if ((r = fd_install2(&p->fds, rd, wr, fds))) {
        vfs_close(rd);
        vfs_close(wr);
    } else {
        out[0] = fds[0];
        out[1] = fds[1];
        if (copy_to_user(&p->vm.pt, f->x[0], out, sizeof out)) {
            fd_close_file(&p->fds, fds[0], rd);   /* only if no other thread reused the numbers */
            fd_close_file(&p->fds, fds[1], wr);
            r = C2O_EFAULT;
        }
    }
    vfs_close(rd);
    vfs_close(wr);
    return r;
}

static long sys_dup2(struct process *p, struct trap_frame *f) { return fd_dup2(&p->fds, (long)f->x[0], (long)f->x[1]); }

/* ---- K11a: shared-memory objects (shmcall.c) ---- */
static long sys_shm_create(struct process *p, struct trap_frame *f) { return shm_call_create(p, f->x[0], f->x[1]); }
static long sys_shm_restrict(struct process *p, struct trap_frame *f) { return shm_call_restrict(p, (long)f->x[0]); }
static long sys_vm_stats(struct process *p, struct trap_frame *f) { return vm_stats_call(p, (long)f->x[0], f->x[1]); }
/* ---- K10: metadata, links, rename, free space, time, randomness ---- */
static long sys_statx(struct process *p, struct trap_frame *f) {
    struct c2o_statx st;
    if (uaccess_check(&p->vm.pt, f->x[3], sizeof st, 1)) return C2O_EFAULT;
    if (f->x[2] > 0xffff) return C2O_EINVAL;
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_statx(cwd_str(cw), path, (size_t)r, (unsigned)f->x[2], &st);
        cwd_put(cw);
    }
    path_put(path);
    if (r) return r;
    return copy_to_user(&p->vm.pt, f->x[3], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_fstatx(struct process *p, struct trap_frame *f) {
    struct c2o_statx st;
    if (uaccess_check(&p->vm.pt, f->x[1], sizeof st, 1)) return C2O_EFAULT;
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    vfs_fstatx(fl, &st);
    vfs_close(fl);
    return copy_to_user(&p->vm.pt, f->x[1], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_setattr(struct process *p, struct trap_frame *f) {
    struct c2o_setattr a;
    if (copy_from_user(&p->vm.pt, &a, f->x[3], sizeof a)) return C2O_EFAULT;
    if (f->x[2] > 0xffff) return C2O_EINVAL;
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_setattr(cwd_str(cw), path, (size_t)r, (unsigned)f->x[2], &a);
        cwd_put(cw);
    }
    path_put(path);
    return r;
}

static long sys_fsetattr(struct process *p, struct trap_frame *f) {
    struct c2o_setattr a;
    if (copy_from_user(&p->vm.pt, &a, f->x[1], sizeof a)) return C2O_EFAULT;
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    int r = vfs_fsetattr(fl, &a);
    vfs_close(fl);
    return r;
}

static long sys_rename(struct process *p, struct trap_frame *f) {
    if (f->x[4] > 0xffff) return C2O_EINVAL;
    char *a, *b;
    int la = get_path(p, f->x[0], f->x[1], &a);
    if (la < 0) return la;
    int lb = get_path(p, f->x[2], f->x[3], &b);
    struct cwd *cw = process_cwd_get(p);
    int r = lb < 0 ? lb : vfs_rename(cwd_str(cw), a, (size_t)la, b, (size_t)lb, (unsigned)f->x[4]);
    cwd_put(cw);
    path_put(a);
    path_put(b);
    return r;
}

static long sys_symlink(struct process *p, struct trap_frame *f) {
    char *t, *path;
    if (f->x[1] == 0) return C2O_ENOENT;                   /* an empty target */
    int lt = get_path(p, f->x[0], f->x[1], &t);
    if (lt < 0) return lt;
    int lp = get_path(p, f->x[2], f->x[3], &path);
    struct cwd *cw = process_cwd_get(p);
    int r = lp < 0 ? lp : vfs_symlink(cwd_str(cw), t, (size_t)lt, path, (size_t)lp);
    cwd_put(cw);
    path_put(t);
    path_put(path);
    return r;
}

/* D6: mount(source, slen, path, plen, kind, flags), umount(path, plen, flags). */
static long sys_mount(struct process *p, struct trap_frame *f) {
    if (f->x[4] > 0xffffffffu || f->x[5] > 0xffffffffu) return C2O_EINVAL;
    if (!cred_has(p->cred, C2O_PRIV_MOUNT)) return C2O_EPRIV;
    char *a, *b;
    int la = get_path(p, f->x[0], f->x[1], &a);
    if (la < 0) return la;
    int lb = get_path(p, f->x[2], f->x[3], &b);
    struct cwd *cw = process_cwd_get(p);
    int r = lb < 0 ? lb
                   : disk_mount(cwd_str(cw), a, (size_t)la, b, (size_t)lb, (unsigned)f->x[4], (unsigned)f->x[5]);
    cwd_put(cw);
    path_put(a);
    if (lb >= 0) path_put(b);
    return r;
}

static long sys_umount(struct process *p, struct trap_frame *f) {
    if (f->x[2]) return C2O_EINVAL;
    if (!cred_has(p->cred, C2O_PRIV_MOUNT)) return C2O_EPRIV;
    char *a;
    int la = get_path(p, f->x[0], f->x[1], &a);
    if (la < 0) return la;
    struct cwd *cw = process_cwd_get(p);
    int r = vfs_umount(cwd_str(cw), a, (size_t)la, 0);
    cwd_put(cw);
    path_put(a);
    return r;
}

/* D5: link(old, olen, new, nlen). */
static long sys_link(struct process *p, struct trap_frame *f) {
    char *a, *b;
    int la = get_path(p, f->x[0], f->x[1], &a);
    if (la < 0) return la;
    int lb = get_path(p, f->x[2], f->x[3], &b);
    struct cwd *cw = process_cwd_get(p);
    int r = lb < 0 ? lb : vfs_link(cwd_str(cw), a, (size_t)la, b, (size_t)lb);
    cwd_put(cw);
    path_put(a);
    if (lb >= 0) path_put(b);
    return r;
}

static long sys_fsync(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    int r = f->x[1] > 0xffffffffu ? C2O_EINVAL : vfs_fsync(fl, (unsigned)f->x[1]);
    vfs_close(fl);
    return r;
}

static long sys_sync(struct process *p, struct trap_frame *f) {
    (void)p;
    return f->x[0] ? C2O_EINVAL : vfs_sync();
}

static long sys_readlink(struct process *p, struct trap_frame *f) {
    char *path, *buf = path_get();
    if (!buf) return C2O_ENOMEM;
    long r = get_path(p, f->x[0], f->x[1], &path);
    if (r >= 0) {
        {
            struct cwd *cw = process_cwd_get(p);
            r = vfs_readlink(cwd_str(cw), path, (size_t)r, buf, C2O_PATH_MAX);
            cwd_put(cw);
        }
        path_put(path);
        uint64_t give = r > 0 && (uint64_t)r < f->x[3] ? (uint64_t)r : f->x[3];
        if (r > 0 && give && copy_to_user(&p->vm.pt, f->x[2], buf, give)) r = C2O_EFAULT;
    }
    path_put(buf);
    return r;
}

static long sys_statfs(struct process *p, struct trap_frame *f) {
    struct c2o_statfs st;
    if (uaccess_check(&p->vm.pt, f->x[2], sizeof st, 1)) return C2O_EFAULT;
    char *path;
    int r = get_path(p, f->x[0], f->x[1], &path);
    if (r < 0) return r;
    {
        struct cwd *cw = process_cwd_get(p);
        r = vfs_statfs(cwd_str(cw), path, (size_t)r, &st);
        cwd_put(cw);
    }
    path_put(path);
    if (r) return r;
    return copy_to_user(&p->vm.pt, f->x[2], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_ftruncate(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    int r = vfs_ftruncate(fl, f->x[1]);
    vfs_close(fl);
    return r;
}

static long sys_clock_ns(struct process *p, struct trap_frame *f) {
    (void)p;
    if (f->x[0] == C2O_CLOCK_MONOTONIC) return (long)clock_monotonic_ns();
    if (f->x[0] != C2O_CLOCK_REALTIME) return C2O_EINVAL;
    int64_t ns;
    int r = clock_realtime(&ns);
    return r ? r : (long)ns;
}

static long sys_getentropy(struct process *p, struct trap_frame *f) {
    uint8_t buf[C2O_ENTROPY_MAX];
    uint64_t n = f->x[1];
    if (n > C2O_ENTROPY_MAX || (f->x[2] & ~(uint64_t)C2O_GRND_NONBLOCK)) return C2O_EINVAL;
    if (uaccess_check(&p->vm.pt, f->x[0], n, 1)) return C2O_EFAULT;
    int r = random_wait_seeded(f->x[2] & C2O_GRND_NONBLOCK);
    if (r) return r;
    random_bytes(buf, (size_t)n);
    r = n && copy_to_user(&p->vm.pt, f->x[0], buf, n) ? C2O_EFAULT : 0;
    volatile uint8_t *w = buf;                             /* no copy left on the kernel stack */
    for (uint64_t i = 0; i < n; i++) w[i] = 0;
    return r;
}

/* G5: devctl(fd, op, arg, len) on a device file (decision 025). */
static long sys_devctl(struct process *p, struct trap_frame *f) {
    if (f->x[1] > 0xffffffffull) return C2O_EINVAL;
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    struct iobuf io = { &p->vm.pt, f->x[2] };
    long r = vfs_devctl(fl, (uint32_t)f->x[1], &io, f->x[3]);
    vfs_close(fl);
    return r;
}

static long sys_thread_class(struct process *p, struct trap_frame *f) {
    if (f->x[0] || f->x[1] > C2O_CLASS_URGENT) return C2O_EINVAL;
    if (f->x[1] == C2O_CLASS_URGENT && !cred_has(p->cred, C2O_PRIV_URGENT)) return C2O_EPRIV;
    return thread_set_class(f->x[1] == C2O_CLASS_URGENT ? THREAD_URGENT : THREAD_NORMAL);
}
static long sys_channel_create(struct process *p, struct trap_frame *f) { return chan_create(p, f->x[0]); }
static long sys_channel_write(struct process *p, struct trap_frame *f) {
    return chan_write(p, (long)f->x[0], f->x[1], f->x[2]);
}
static long sys_channel_read(struct process *p, struct trap_frame *f) {
    return chan_read(p, (long)f->x[0], f->x[1], f->x[2]);
}
static long sys_wait_many(struct process *p, struct trap_frame *f) {
    return wait_many(p, f->x[0], f->x[1], f->x[2], f->x[3]);
}
static long sys_timer_create(struct process *p, struct trap_frame *f) { return timerfd_create(p, f->x[0]); }
static long sys_timer_set(struct process *p, struct trap_frame *f) {
    return timerfd_set(p, (long)f->x[0], f->x[1], f->x[2], f->x[3]);
}

/* ---- N1: sockets and the network's setup (kernel/net) ---- */
static long sys_socket(struct process *p, struct trap_frame *f) {
    return sock_create(p, f->x[0], f->x[1], f->x[2], f->x[3]);
}
static long sys_bind(struct process *p, struct trap_frame *f) { return sock_bind(p, (long)f->x[0], f->x[1], f->x[2]); }
static long sys_connect(struct process *p, struct trap_frame *f) {
    return sock_connect(p, (long)f->x[0], f->x[1], f->x[2], f->x[3], f->x[4]);
}
static long sys_send_batch(struct process *p, struct trap_frame *f) {
    return sock_send_batch(p, (long)f->x[0], f->x[1], f->x[2], f->x[3], f->x[4]);
}
static long sys_recv_batch(struct process *p, struct trap_frame *f) {
    return sock_recv_batch(p, (long)f->x[0], f->x[1], f->x[2], f->x[3], f->x[4]);
}
static long sys_sock_name(struct process *p, struct trap_frame *f) {
    return sock_name(p, (long)f->x[0], f->x[1], f->x[2], f->x[3]);
}
static long sys_sock_opt(struct process *p, struct trap_frame *f) {
    return sock_opt(p, (long)f->x[0], f->x[1], f->x[2], f->x[3], f->x[4]);
}
static long sys_listen(struct process *p, struct trap_frame *f) {
    return sock_listen(p, (long)f->x[0], f->x[1], f->x[2]);
}
static long sys_accept(struct process *p, struct trap_frame *f) {
    return sock_accept(p, (long)f->x[0], f->x[1], f->x[2], f->x[3], f->x[4]);
}
static long sys_shutdown(struct process *p, struct trap_frame *f) { return sock_shutdown(p, (long)f->x[0], f->x[1]); }
static long sys_net_config(struct process *p, struct trap_frame *f) {
    return netk_config(p, f->x[0], f->x[1], f->x[2]);
}

static long (*const native_calls[SYS_COUNT])(struct process *, struct trap_frame *) = {
    [SYS_EXIT] = sys_exit,         [SYS_WRITE] = sys_write,   [SYS_YIELD] = sys_yield,
    [SYS_SLEEP_MS] = sys_sleep_ms, [SYS_GETPID] = sys_getpid, [SYS_SPAWN] = sys_spawn,
    [SYS_WAIT] = sys_wait,         [SYS_CLOCK_MS] = sys_clock_ms, [SYS_OPEN] = sys_open,
    [SYS_CLOSE] = sys_close,       [SYS_READ] = sys_read,     [SYS_SEEK] = sys_seek,
    [SYS_STAT] = sys_stat,         [SYS_FSTAT] = sys_fstat,   [SYS_READDIR] = sys_readdir,
    [SYS_MKDIR] = sys_mkdir,       [SYS_UNLINK] = sys_unlink, [SYS_CHDIR] = sys_chdir,
    [SYS_GETCWD] = sys_getcwd,     [SYS_EXEC] = sys_exec,
    [SYS_PACK_INSTALL] = sys_pack_install, [SYS_PACK_REMOVE] = sys_pack_remove,
    [SYS_PACK_LIST] = sys_pack_list,
    [SYS_SPAWNX] = sys_spawnx,     [SYS_EXECX] = sys_execx,
    [SYS_MMAP] = sys_mmap,         [SYS_MUNMAP] = sys_munmap, [SYS_MPROTECT] = sys_mprotect,
    [SYS_THREAD_CREATE] = sys_thread_create, [SYS_THREAD_EXIT] = sys_thread_exit,
    [SYS_THREAD_JOIN] = sys_thread_join,     [SYS_GETTID] = sys_gettid,
    [SYS_FUTEX_WAIT] = sys_futex_wait,       [SYS_FUTEX_WAKE] = sys_futex_wake,
    [SYS_SIGACTION] = sys_sigaction,         [SYS_SIGMASK] = sys_sigmask,
    [SYS_SIGRETURN] = sys_sigreturn,         [SYS_KILL] = sys_kill,
    [SYS_TKILL] = sys_tkill,                 [SYS_SIGALTSTACK] = sys_sigaltstack,
    [SYS_PIPE] = sys_pipe,                   [SYS_DUP2] = sys_dup2,
    [SYS_SHM_CREATE] = sys_shm_create,       [SYS_SHM_RESTRICT] = sys_shm_restrict,
    [SYS_VM_STATS] = sys_vm_stats,
    [SYS_STATX] = sys_statx,                 [SYS_FSTATX] = sys_fstatx,
    [SYS_SETATTR] = sys_setattr,             [SYS_FSETATTR] = sys_fsetattr,
    [SYS_RENAME] = sys_rename,               [SYS_SYMLINK] = sys_symlink,
    [SYS_READLINK] = sys_readlink,           [SYS_STATFS] = sys_statfs,
    [SYS_FTRUNCATE] = sys_ftruncate,         [SYS_CLOCK_NS] = sys_clock_ns,
    [SYS_GETENTROPY] = sys_getentropy,
    [SYS_DEVCTL] = sys_devctl,
    [SYS_WAIT_MANY] = sys_wait_many,
    [SYS_CHANNEL_CREATE] = sys_channel_create, [SYS_CHANNEL_WRITE] = sys_channel_write,
    [SYS_CHANNEL_READ] = sys_channel_read,   [SYS_THREAD_CLASS] = sys_thread_class,
    [SYS_TIMER_CREATE] = sys_timer_create,   [SYS_TIMER_SET] = sys_timer_set,
    [SYS_FSYNC] = sys_fsync,                 [SYS_SYNC] = sys_sync,
    [SYS_MOUNT] = sys_mount,
    [SYS_UMOUNT] = sys_umount,
    [SYS_LINK] = sys_link, [SYS_GETCRED] = sys_getcred,
    [SYS_SOCKET] = sys_socket,               [SYS_BIND] = sys_bind,
    [SYS_CONNECT] = sys_connect,             [SYS_SEND_BATCH] = sys_send_batch,
    [SYS_RECV_BATCH] = sys_recv_batch,       [SYS_SOCK_NAME] = sys_sock_name,
    [SYS_SOCK_OPT] = sys_sock_opt,           [SYS_NET_CONFIG] = sys_net_config,
    [SYS_LISTEN] = sys_listen,               [SYS_ACCEPT] = sys_accept,
    [SYS_SHUTDOWN] = sys_shutdown,
};

long svc_native(struct trap_frame *f, uint64_t nr) {
    if (nr < SYS_COUNT && native_calls[nr]) return native_calls[nr](process_current(), f);
    return C2O_ENOSYS;
}

void svc_result(struct trap_frame *f, long r) {
    struct process *p = process_current();
    if (!p || uthread_current()->exec_done) return;   /* the frame is the new program's (or sigreturn's) */
    const struct pers_ops *o = p->pers->ops;
    if (!o || o->ret != PERS_RET_CARRY) {
        f->x[0] = (uint64_t)r;
    } else if (r < 0) {
        f->x[0] = (uint64_t)o->map_error(r);
        f->spsr |= SPSR_C;
    } else {
        f->x[0] = (uint64_t)r;
        f->spsr &= ~SPSR_C;
    }
}

/* The native table with native results (x0, negative = error), whichever
 * personality's gate it came through (pktest uses it). */
static void native_dispatch(struct trap_frame *f) {
    long r = svc_native(f, f->x[native_personality.nr_reg]);
    if (!uthread_current()->exec_done) f->x[0] = (uint64_t)r;
}

const struct personality native_personality = { "c2o", C2O_SVC_IMM, 8, native_dispatch, 0 };

/* ---- test: a second, deliberately different table (svc #0x7E, number in
 * x16, 1 write, 2 exit, 3 getpid) that proves two ABIs live side by side.
 * Later personalities (Darwin, NT, Linux) come from Hub packs. ---- */
static void test_dispatch(struct trap_frame *f) {
    struct process *p = process_current();
    long r;
    switch (f->x[test_personality.nr_reg]) {
    case 1: r = write_console(p, f->x[0], f->x[1]); break;
    case 2: process_exit((int)(f->x[0] & 0xff));
    case 3: r = p->pid; break;
    default: r = -1;
    }
    f->x[0] = (uint64_t)r;
}

const struct personality test_personality = { "test", 0x7E, 16, test_dispatch, 0 };
