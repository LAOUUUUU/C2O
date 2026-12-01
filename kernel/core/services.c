/* The personality service table (services.h). Our own code. Each entry is
 * a kernel function or a thin wrapper that applies it to the calling
 * process, so a module never needs struct process's layout. */
#include "binfmt.h"
#include "kernel.h"
#include "kmalloc.h"
#include "percpu.h"
#include "personality.h"
#include "process.h"
#include "services.h"
#include "thread.h"
#include "uaccess.h"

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
static __attribute__((noreturn)) void s_exit(uint32_t value) {
    struct process *p = process_current();
    if (p && p->building) panic("module: proc_exit inside an exec hook (pid %d)", p->pid);
    process_exit_value(value);
}

static __attribute__((noreturn)) void s_kill(int status) {
    struct process *p = process_current();
    if (p && p->building) panic("module: proc_kill inside an exec hook (pid %d)", p->pid);
    process_kill(status);
}

static int s_spawn(const struct spawn_req *req) {
    if (!req || !req->path) return C2O_EINVAL;
    int r = exec_strings_check(req->args, req->args_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX);
    if (r < 0) return r;
    return process_spawnx(req, process_current());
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
};

const struct c2o_services *c2o_services(uint32_t version) {
    return version == C2O_SERVICES_VERSION ? &table : 0;
}
