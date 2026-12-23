/* The personality service table (services.h). Our own code. Each entry is
 * a kernel function or a thin wrapper that applies it to the calling
 * process, so a module never needs struct process's layout. */
#include "chan.h"
#include "cred.h"
#include "binfmt.h"
#include "futex.h"
#include "kernel.h"
#include "kmalloc.h"
#include "percpu.h"
#include "personality.h"
#include "process.h"
#include "shm.h"
#include "services.h"
#include "vfs.h"
#include "registry.h"
#include "random.h"
#include "clock.h"
#include "signal.h"
#include "thread.h"
#include "uaccess.h"
#include "uthread.h"
#include "timerfd.h"
#include "waitmany.h"

static int s_pid(const struct process *p) { return p ? p->pid : 0; }
static void *s_data(const struct process *p) { return p ? p->pers_data : 0; }

static int s_copy_from_user(void *dst, uint64_t src, uint64_t len) {
    struct process *p = process_current();
    return p ? copy_from_user(&p->vm.pt, dst, src, len) : -1;
}

static int s_copy_to_user(uint64_t dst, const void *src, uint64_t len) {
    struct process *p = process_current();
    return p ? copy_to_user(&p->vm.pt, dst, src, len) : -1;
}

/* Ending the caller from inside an exec hook would abandon the build (its
 * pages, the new slot, the personality's use): a module bug, stopped here. */
static void no_end_in_build(const char *what) {
    struct uthread *ut = uthread_current();
    if (ut && ut->building) panic("module: %s inside an exec hook (pid %d)", what, ut->p->pid);
}

static __attribute__((noreturn)) void s_exit(uint32_t value) {
    no_end_in_build("proc_exit");
    process_exit_value(value);
}

static __attribute__((noreturn)) void s_kill(int status) {
    no_end_in_build("proc_kill");
    process_kill(status);
}

/* ---- K9 ---- */
static int s_thread_create(const struct c2o_thread_req *req, void *data) {
    struct process *p = process_current();
    return p && req ? uthread_create(p, req, data) : C2O_EINVAL;
}
static __attribute__((noreturn)) void s_thread_exit(uint32_t value) {
    no_end_in_build("thread_exit");
    uthread_exit(value);
}
static int s_thread_id(void) {
    struct uthread *ut = uthread_current();
    return ut ? ut->tid : 0;
}
static void *s_thread_data(void) {
    struct uthread *ut = uthread_current();
    return ut ? ut->pers_tdata : 0;
}
/* U1: the services below ask the rules their system calls ask. */
static int s_proc_terminate(int pid, uint32_t value) {
    int r = process_may_control(pid);
    return r ? r : process_terminate(pid, (int)(value & 0xff), value);
}
static int s_thread_terminate(int tid, uint32_t value) {
    int pid = uthread_pid(tid), r = pid < 0 ? pid : process_may_control(pid);
    return r ? r : uthread_terminate(tid, value);
}
static int s_mount_ram(const char *path, unsigned flags) {
    return cred_has(vfs_cred(), C2O_PRIV_MOUNT) ? vfs_mount_ram(path, flags) : C2O_EPRIV;
}
static int s_thread_set_class(int cls) {
    return cls != C2O_CLASS_URGENT || cred_has(vfs_cred(), C2O_PRIV_URGENT) ? thread_set_class(cls) : C2O_EPRIV;
}
static int s_futex_wait(uint64_t addr, uint64_t expected, unsigned size, uint64_t timeout_ns) {
    struct process *p = process_current();
    return p ? futex_wait(p, addr, expected, size, timeout_ns) : C2O_EINVAL;
}
static int s_futex_wake(uint64_t addr, long n) {
    struct process *p = process_current();
    return p ? futex_wake(p, addr, n) : C2O_EINVAL;
}

static int s_spawn(const struct spawn_req *req) {
    if (!req || !req->path) return C2O_EINVAL;
    int r = exec_strings_check(req->args, req->args_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX);
    if (r < 0) return r;
    return process_spawnx(req, process_current());
}

static long s_vm_map(uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off) {
    struct process *p = process_current();
    return p ? vm_mmap(p, addr, len, prot, flags, fd, off) : C2O_EINVAL;
}
static int s_vm_unmap(uint64_t addr, uint64_t len) {
    struct process *p = process_current();
    return p ? vm_munmap(p, addr, len) : C2O_EINVAL;
}
static int s_vm_protect(uint64_t addr, uint64_t len, unsigned prot) {
    struct process *p = process_current();
    return p ? vm_mprotect(p, addr, len, prot) : C2O_EINVAL;
}
static int s_vm_query(uint64_t va, struct c2o_vminfo *info) {
    struct process *p = process_current();
    return p && info ? vm_query(p, va, info) : C2O_EINVAL;
}

static long s_shm_create(uint64_t size, uint64_t flags) {
    struct process *p = process_current();
    return p ? shm_call_create(p, size, flags) : C2O_EINVAL;
}
static long s_shm_restrict(long fd) {
    struct process *p = process_current();
    return p ? shm_call_restrict(p, fd) : C2O_EINVAL;
}
static int s_vm_stats(long pid, struct c2o_vmstats *out) {
    return out ? vm_stats_get(process_current(), pid, out) : C2O_EINVAL;
}
/* K10 */
static int s_overlay_add(const struct personality *p, const char *prefix, const char *target) {
    return p ? vfs_overlay_add_owned(p, registry_owner(), prefix, target) : C2O_EINVAL;
}

/* K11b */
static long s_wait_many(uint64_t items, uint64_t n, uint64_t deadline_ns, uint64_t flags) {
    struct process *p = process_current();
    return p ? wait_many(p, items, n, deadline_ns, flags) : C2O_EINVAL;
}
static long s_timer_create(uint64_t flags) {
    struct process *p = process_current();
    return p ? timerfd_create(p, flags) : C2O_EINVAL;
}
static long s_timer_set(long fd, uint64_t deadline_ns, uint64_t period_ns, uint64_t flags) {
    struct process *p = process_current();
    return p ? timerfd_set(p, fd, deadline_ns, period_ns, flags) : C2O_EINVAL;
}
static long s_channel_create(uint64_t fds) {
    struct process *p = process_current();
    return p ? chan_create(p, fds) : C2O_EINVAL;
}
static long s_channel_write(long fd, uint64_t msg, uint64_t flags) {
    struct process *p = process_current();
    return p ? chan_write(p, fd, msg, flags) : C2O_EINVAL;
}
static long s_channel_read(long fd, uint64_t msg, uint64_t flags) {
    struct process *p = process_current();
    return p ? chan_read(p, fd, msg, flags) : C2O_EINVAL;
}

static const struct c2o_services table = {
    .version = C2O_SERVICES_VERSION,
    .size = sizeof(struct c2o_services),
    .kprintf = kprintf,
    .kmalloc = kmalloc,
    .kfree = kfree,
    .binfmt_register = binfmt_register,
    .binfmt_unregister = binfmt_unregister,
    .personality_register = personality_register,
    .personality_unregister = personality_unregister,
    .exec_map = exec_map,
    .exec_reserve = exec_reserve,
    .exec_write = exec_write,
    .exec_read = exec_read,
    .exec_push = exec_push,
    .exec_load_image = exec_load_image,
    .svc_native = svc_native,
    .svc_result = svc_result,
    .proc_current = process_current,
    .proc_pid = s_pid,
    .proc_data = s_data,
    .proc_exit = s_exit,
    .proc_kill = s_kill,
    .proc_set_tpidrro = process_set_tpidrro,
    .proc_wait = process_wait_full,
    .proc_spawn = s_spawn,
    .copy_from_user = s_copy_from_user,
    .copy_to_user = s_copy_to_user,
    .thread_yield = thread_yield,
    .cpu_id = cpu_id,
    .vm_map = s_vm_map,
    .vm_unmap = s_vm_unmap,
    .vm_protect = s_vm_protect,
    .vm_query = s_vm_query,
    .thread_create = s_thread_create,
    .thread_exit = s_thread_exit,
    .thread_id = s_thread_id,
    .thread_data = s_thread_data,
    .thread_terminate = s_thread_terminate,
    .proc_terminate = s_proc_terminate,
    .futex_wait = s_futex_wait,
    .futex_wake = s_futex_wake,
    .sig_action = signal_action,
    .sig_mask = signal_mask,
    .sig_send = signal_send,
    .frame_restore = signal_frame_restore,
    .frame_capture = signal_frame_capture,
    .shm_create = s_shm_create,
    .shm_restrict = s_shm_restrict,
    .vm_stats = s_vm_stats,
    .vfs_overlay_add = s_overlay_add,
    .vfs_mount_ram = s_mount_ram,
    .random_bytes = random_bytes,
    .clock_monotonic_ns = clock_monotonic_ns,
    .clock_realtime = clock_realtime,
    .wait_many = s_wait_many,
    .timer_create = s_timer_create,
    .timer_set = s_timer_set,
    .channel_create = s_channel_create,
    .channel_write = s_channel_write,
    .channel_read = s_channel_read,
    .thread_set_class = s_thread_set_class,
};

const struct c2o_services *c2o_services(uint32_t version) {
    return version == C2O_SERVICES_VERSION ? &table : 0;
}
