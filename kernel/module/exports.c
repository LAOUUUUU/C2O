/* The kernel export table: everything a module may call (module API
 * version MODULE_API_VERSION). Our own code. Only functions: modules run
 * in the module window, more than 4 GiB from the kernel's data, and reach
 * these through the loader's veneers; a module that needs kernel state
 * asks a function for it. Within one API version this list only grows;
 * removing or changing an entry means a new version. */
#include "binfmt.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmodule.h"
#include "personality.h"
#include "process.h"
#include "services.h"
#include "spinlock.h"
#include "thread.h"
#include "uaccess.h"

/* Run a system call through the native C2O table (for personalities whose
 * numbering is the native one, behind another gate). */
void syscall_native_dispatch(struct trap_frame *f);
void syscall_native_dispatch(struct trap_frame *f) { native_personality.dispatch(f); }

#define E(sym) { #sym, (uint64_t)(uintptr_t)&sym }

const struct ksym kernel_exports[] = {
    /* console and errors */
    E(kprintf), E(panic),
    /* memory */
    E(memcpy), E(memset), E(memmove), E(memcmp), E(strlen), E(strcmp), E(kmalloc), E(kfree),
    /* registries */
    E(binfmt_register), E(binfmt_unregister), E(personality_register), E(personality_unregister),
    /* processes and system calls */
    E(process_current), E(process_exit), E(copy_from_user), E(copy_to_user), E(syscall_native_dispatch),
    /* threads and locks */
    E(thread_yield), E(spin_lock_irqsave), E(spin_unlock_irqrestore),
    /* K8 (API 2): the personality service table, one versioned entry */
    E(c2o_services),
};
const int kernel_nexports = sizeof kernel_exports / sizeof kernel_exports[0];
