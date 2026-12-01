/* System call entry and the two built-in personalities. Our own code.
 *
 * Every SVC from EL0 lands in syscall_entry. The immediate (ESR_EL1
 * ISS[15:0] for an SVC from AArch64, Arm ARM D23.2.41) must be the gate of
 * the process's personality; otherwise the program was built for another
 * ABI and is killed. The call then runs with interrupts on, through that
 * personality's own table.
 *
 * K6: file calls go through the process's descriptor table to the VFS;
 * paths and arguments are copied in first (never used in place). */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "pack.h"
#include "personality.h"
#include "process.h"
#include "sysreg.h"
#include "thread.h"
#include "timer.h"
#include "trap.h"
#include "uaccess.h"
#include "vfs.h"

void syscall_entry(struct trap_frame *f) {
    struct process *p = process_current();
    if (!p) panic("SVC from EL0 without a process");
    uint16_t imm = (uint16_t)(f->esr & 0xffff);
    if (imm != p->pers->svc_imm) {
        kprintf("c2o: process %d '%s' killed: svc #0x%x is not the gate of its personality '%s' "
                "(svc #0x%x)\n", p->pid, p->name, imm, p->pers->name, p->pers->svc_imm);
        process_kill(C2O_STATUS_GATE);
    }
    irq_enable_local();
    p->pers->dispatch(f);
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
    struct iobuf io = { &p->pt, buf };
    return vfs_write(f, &io, len > 4096 ? 4096 : len);
}

/* A (pointer, length) path from user memory into buf[C2O_PATH_MAX]. */
static int copy_path(struct process *p, uint64_t at, uint64_t len, char *buf) {
    if (len == 0) return C2O_EINVAL;
    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    if (copy_from_user(&p->pt, buf, at, len)) return C2O_EFAULT;
    buf[len] = 0;
    return strlen(buf) == len ? (int)len : C2O_EINVAL;
}

static uint64_t ms_now(void) {
    uint64_t c = counter_now(), hz = counter_freq();
    return c / hz * 1000 + c % hz * 1000 / hz;
}

/* ---- native C2O: svc #0xC2, number in x8, arguments x0-x5 ---- */
static long sys_exit(struct process *p, struct trap_frame *f) { (void)p; process_exit((int)(f->x[0] & 0xff)); }

static long sys_write(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    struct iobuf io = { &p->pt, f->x[1] };
    return vfs_write(fl, &io, f->x[2]);
}

static long sys_read(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    struct iobuf io = { &p->pt, f->x[1] };
    /* Only the bytes returned must be writable: ramfs copies what it has,
     * the console checks its own (capped) count before taking a line. */
    return vfs_read(fl, &io, f->x[2]);
}

static long sys_open(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], path);
    if (r < 0) return r;
    if (f->x[2] > 0xffff) return C2O_EINVAL;
    struct file *fl;
    if ((r = vfs_open(p->cwd, path, (size_t)r, (unsigned)f->x[2], &fl))) return r;
    if ((r = fd_install(&p->fds, fl)) < 0) vfs_close(fl);
    return r;
}

static long sys_close(struct process *p, struct trap_frame *f) { return fd_close(&p->fds, (long)f->x[0]); }

static long sys_seek(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    if (!fl) return C2O_EBADF;
    long whence = (long)f->x[2];
    return vfs_seek(fl, (int64_t)f->x[1], whence < 0 || whence > C2O_SEEK_END ? -1 : (int)whence);
}

static long sys_stat(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX];
    struct c2o_stat st;
    int r = copy_path(p, f->x[0], f->x[1], path);
    if (r < 0) return r;
    if (uaccess_check(&p->pt, f->x[2], sizeof st, 1)) return C2O_EFAULT;
    if ((r = vfs_stat(p->cwd, path, (size_t)r, &st))) return r;
    return copy_to_user(&p->pt, f->x[2], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_fstat(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    struct c2o_stat st;
    if (!fl) return C2O_EBADF;
    if (uaccess_check(&p->pt, f->x[1], sizeof st, 1)) return C2O_EFAULT;
    vfs_fstat(fl, &st);
    return copy_to_user(&p->pt, f->x[1], &st, sizeof st) ? C2O_EFAULT : 0;
}

static long sys_readdir(struct process *p, struct trap_frame *f) {
    struct file *fl = fd_get(&p->fds, (long)f->x[0]);
    struct c2o_dirent e;
    if (!fl) return C2O_EBADF;
    if (uaccess_check(&p->pt, f->x[1], sizeof e, 1)) return C2O_EFAULT;
    int r = vfs_readdir(fl, &e);
    if (r == 1 && copy_to_user(&p->pt, f->x[1], &e, sizeof e)) return C2O_EFAULT;
    return r;
}

static long sys_mkdir(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], path);
    return r < 0 ? r : vfs_mkdir(p->cwd, path, (size_t)r);
}

static long sys_unlink(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], path);
    return r < 0 ? r : vfs_unlink(p->cwd, path, (size_t)r);
}

static long sys_chdir(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX], dir[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], path);
    if (r < 0) return r;
    if ((r = vfs_resolve_dir(p->cwd, path, (size_t)r, dir))) return r;
    memcpy(p->cwd, dir, strlen(dir) + 1);
    return 0;
}

static long sys_getcwd(struct process *p, struct trap_frame *f) {
    size_t n = strlen(p->cwd);
    if (f->x[1] < n + 1) return C2O_E2BIG;
    return copy_to_user(&p->pt, f->x[0], p->cwd, n + 1) ? C2O_EFAULT : (long)n;
}

static long sys_yield(struct process *p, struct trap_frame *f) { (void)p; (void)f; thread_yield(); return 0; }

static long sys_sleep_ms(struct process *p, struct trap_frame *f) {
    (void)p;
    uint64_t ms = f->x[0];
    if (ms > 3600 * 1000) return C2O_EINVAL;
    thread_sleep_ms(ms);
    return 0;
}

static long sys_getpid(struct process *p, struct trap_frame *f) { (void)f; return p->pid; }

/* Path and arguments for spawn and exec, copied in and checked. */
static int copy_prog(struct process *p, struct trap_frame *f, char *path, char *args) {
    int r = copy_path(p, f->x[0], f->x[1], path);
    if (r < 0) return r;
    if (f->x[3] > C2O_ARGS_MAX) return C2O_E2BIG;
    if (copy_from_user(&p->pt, args, f->x[2], f->x[3])) return C2O_EFAULT;
    r = process_args_check(args, f->x[3]);
    return r < 0 ? r : 0;
}

static long sys_spawn(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX], args[C2O_ARGS_MAX];
    int r = copy_prog(p, f, path, args);
    return r ? r : process_spawn(path, args, f->x[3], p);
}

static long sys_exec(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX], args[C2O_ARGS_MAX];
    int r = copy_prog(p, f, path, args);
    return r ? r : process_exec(f, path, args, f->x[3]);
}

static long sys_wait(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[1];
    int status;
    long pid = (long)f->x[0];
    if (pid != -1 && (pid <= 0 || pid > 0x7fffffff)) return C2O_ECHILD;
    if (f->x[2] & ~(uint64_t)C2O_WNOHANG) return C2O_EINVAL;
    if (at && uaccess_check(&p->pt, at, sizeof status, 1)) return C2O_EFAULT;
    int r = process_wait((int)pid, &status, (int)f->x[2]);
    if (r > 0 && at && copy_to_user(&p->pt, at, &status, sizeof status)) return C2O_EFAULT;
    return r;
}

static long sys_clock_ms(struct process *p, struct trap_frame *f) { (void)p; (void)f; return (long)ms_now(); }

/* ---- support packs (K7) ---- */
static long sys_pack_install(struct process *p, struct trap_frame *f) {
    char path[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], path);
    return r < 0 ? r : pack_install(p->cwd, path);
}

static long sys_pack_remove(struct process *p, struct trap_frame *f) {
    char name[C2O_PATH_MAX];
    int r = copy_path(p, f->x[0], f->x[1], name);
    if (r < 0) return r;
    return r >= C2PACK_NAME_MAX ? C2O_ENOENT : pack_remove(name);
}

static long sys_pack_list(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[0], max = f->x[1];
    if (max > PACK_MAX) max = PACK_MAX;
    if (max && uaccess_check(&p->pt, at, max * sizeof(struct c2o_packinfo), 1)) return C2O_EFAULT;
    struct c2o_packinfo *buf = kmalloc(PACK_MAX * sizeof *buf);
    if (!buf) return C2O_ENOMEM;
    int n = pack_list(buf, PACK_MAX);
    uint64_t give = (uint64_t)n < max ? (uint64_t)n : max;
    int bad = give && copy_to_user(&p->pt, at, buf, give * sizeof *buf);
    kfree(buf);
    return bad ? C2O_EFAULT : n;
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
};

static void native_dispatch(struct trap_frame *f) {
    uint64_t nr = f->x[native_personality.nr_reg];
    long r = C2O_ENOSYS;
    if (nr < SYS_COUNT && native_calls[nr]) r = native_calls[nr](process_current(), f);
    f->x[0] = (uint64_t)r;
}

const struct personality native_personality = { "c2o", C2O_SVC_IMM, 8, native_dispatch };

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

const struct personality test_personality = { "test", 0x7E, 16, test_dispatch };
