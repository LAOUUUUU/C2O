/* System call entry and the two built-in personalities. Our own code.
 *
 * Every SVC from EL0 lands in syscall_entry. The immediate (ESR_EL1
 * ISS[15:0] for an SVC from AArch64, Arm ARM D23.2.41) must be the gate of
 * the process's personality; otherwise the program was built for another
 * ABI and is killed. The call then runs with interrupts on, through that
 * personality's own table. */
#include "c2o_abi.h"
#include "kernel.h"
#include "personality.h"
#include "process.h"
#include "sysreg.h"
#include "thread.h"
#include "timer.h"
#include "trap.h"
#include "uaccess.h"

#define WRITE_MAX 4096           /* bytes per write call; the rest is the caller's to retry */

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
    irq_disable_local();
}

/* Console output from user memory, copied in pieces through a kernel
 * buffer (never through the user address). */
static long write_console(struct process *p, uint64_t buf, uint64_t len) {
    if (len > WRITE_MAX) len = WRITE_MAX;
    if (uaccess_check(&p->pt, buf, len, 0)) return C2O_EFAULT;
    char chunk[256];
    for (uint64_t done = 0; done < len;) {
        uint64_t n = len - done < sizeof chunk ? len - done : sizeof chunk;
        if (copy_from_user(&p->pt, chunk, buf + done, n)) return done ? (long)done : C2O_EFAULT;
        console_write(chunk, n);
        done += n;
    }
    return (long)len;
}

static uint64_t ms_now(void) {
    uint64_t c = counter_now(), hz = counter_freq();
    return c / hz * 1000 + c % hz * 1000 / hz;
}

/* ---- native C2O: svc #0xC2, number in x8, arguments x0-x5 ---- */
static long sys_exit(struct process *p, struct trap_frame *f) { (void)p; process_exit((int)(f->x[0] & 0xff)); }

static long sys_write(struct process *p, struct trap_frame *f) {
    if (f->x[0] != 1 && f->x[0] != 2) return C2O_EBADF;
    return write_console(p, f->x[1], f->x[2]);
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

static long sys_spawn(struct process *p, struct trap_frame *f) {
    char name[PROC_NAME_MAX];
    uint64_t len = f->x[1];
    if (len == 0 || len >= sizeof name) return C2O_EINVAL;
    if (copy_from_user(&p->pt, name, f->x[0], len)) return C2O_EFAULT;
    name[len] = 0;
    if (strlen(name) != len) return C2O_EINVAL;
    return process_spawn(name, f->x[2], p);
}

static long sys_wait(struct process *p, struct trap_frame *f) {
    uint64_t at = f->x[1];
    int status;
    if (f->x[0] > 0x7fffffff) return C2O_ECHILD;
    if (at && uaccess_check(&p->pt, at, sizeof status, 1)) return C2O_EFAULT;
    int r = process_wait((int)f->x[0], &status);
    if (r > 0 && at && copy_to_user(&p->pt, at, &status, sizeof status)) return C2O_EFAULT;
    return r;
}

static long sys_clock_ms(struct process *p, struct trap_frame *f) { (void)p; (void)f; return (long)ms_now(); }

static long (*const native_calls[SYS_COUNT])(struct process *, struct trap_frame *) = {
    [SYS_EXIT] = sys_exit,         [SYS_WRITE] = sys_write,   [SYS_YIELD] = sys_yield,
    [SYS_SLEEP_MS] = sys_sleep_ms, [SYS_GETPID] = sys_getpid, [SYS_SPAWN] = sys_spawn,
    [SYS_WAIT] = sys_wait,         [SYS_CLOCK_MS] = sys_clock_ms,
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
