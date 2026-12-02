/* The personality service table (K8): one versioned table of kernel
 * functions for the modules that bring binary formats and personalities
 * (Mac and Windows packs), instead of dozens of loose exports. A module
 * asks for it once, in init:
 *
 *     const struct c2o_services *S = c2o_services(C2O_SERVICES_VERSION);
 *     if (!S || S->size < sizeof *S) return -1;
 *
 * and calls through its pointers (no veneers). Within one version the
 * table only grows at its end; `size` says how much of it this kernel has.
 * A function pointer is never 0 in a table that includes it.
 *
 * Contexts: exec_* only inside a format's fixup or a personality's
 * exec_setup/build_stack, with the context they were handed (it is gone
 * once the hook returns: never keep it); svc_* and proc_* from a
 * personality's dispatch or hooks on the calling process. proc_exit and
 * proc_kill are not allowed inside exec_setup, build_stack or a fixup (the
 * kernel panics: the build would be abandoned); return an error instead.
 * In exec hooks proc_current() is the caller (the spawner, or the process
 * exec'ing with its old program), not the process being built. */
#ifndef C2O_SERVICES_H
#define C2O_SERVICES_H
#include <stddef.h>
#include <stdint.h>
#include "binfmt.h"
#include "exec.h"
#include "c2o_abi.h"
#include "personality.h"

#define C2O_SERVICES_VERSION 1

struct trap_frame;
struct process;

struct c2o_services {
    uint32_t version;            /* C2O_SERVICES_VERSION */
    uint32_t size;               /* sizeof the table this kernel has */

    /* log and memory */
    int (*kprintf)(const char *fmt, ...);
    void *(*kmalloc)(size_t n);
    void (*kfree)(void *p);

    /* registries (registry.h: entries belong to the module whose init runs) */
    int (*binfmt_register)(const struct binfmt *fmt);
    int (*binfmt_unregister)(const struct binfmt *fmt);
    int (*personality_register)(const struct personality *p);
    int (*personality_unregister)(const struct personality *p);

    /* building an address space (exec.h) */
    int (*exec_map)(struct exec_ctx *x, uint64_t *va, uint64_t size, unsigned prot, unsigned how);
    int (*exec_reserve)(struct exec_ctx *x, uint64_t va, uint64_t size);
    int (*exec_write)(struct exec_ctx *x, uint64_t va, const void *src, uint64_t len);
    int (*exec_read)(struct exec_ctx *x, uint64_t va, void *dst, uint64_t len);
    int (*exec_push)(struct exec_ctx *x, const void *data, uint64_t len, uint64_t *va);
    int (*exec_load_image)(struct exec_ctx *x, const char *path, uint64_t hint, struct exec_loaded *out);

    /* system calls: run a native call (number nr, arguments x0-x5 of f)
     * and return its result without touching f; report a result in the
     * calling personality's convention (PERS_RET_*). After an exec that
     * worked, svc_result leaves the new program's registers alone. */
    long (*svc_native)(struct trap_frame *f, uint64_t nr);
    void (*svc_result)(struct trap_frame *f, long r);

    /* the calling process */
    struct process *(*proc_current)(void);
    int (*proc_pid)(const struct process *p);
    void *(*proc_data)(const struct process *p);          /* its pers_data */
    /* End it with a 32-bit exit value; its status is value & 0xff. */
    __attribute__((noreturn)) void (*proc_exit)(uint32_t value);
    /* End it with a kill status (C2O_STATUS_*, or another negative value
     * a personality defines), the exit value then the same number. */
    __attribute__((noreturn)) void (*proc_kill)(int status);
    /* TPIDRRO_EL0 for it (personalities without PERS_TPIDRRO_CPU). */
    void (*proc_set_tpidrro)(uint64_t value);
    /* Wait for a child (process_wait's rules) and get its status and
     * 32-bit exit value. */
    int (*proc_wait)(int pid, int *status, uint32_t *value, int flags);
    /* Start a child of the calling process (exec.h's spawn_req): its pid,
     * or a negative C2O_E* error. */
    int (*proc_spawn)(const struct spawn_req *req);

    /* the calling process's memory: 0, or -1 (nothing copied) */
    int (*copy_from_user)(void *dst, uint64_t src, uint64_t len);
    int (*copy_to_user)(uint64_t dst, const void *src, uint64_t len);

    /* threads and CPUs */
    void (*thread_yield)(void);
    int (*cpu_id)(void);

    /* K8 part b (still version 1: the table grew; check size): the calling
     * process's memory, as the native mmap/munmap/mprotect (c2o_abi.h:
     * C2O_PROT_*, C2O_MAP_*; kernel-picked addresses are 64 KiB aligned).
     * Windows-style reserve = C2O_MAP_RESERVE, commit = C2O_MAP_FIXED over
     * a reservation, decommit = C2O_MAP_FIXED | C2O_MAP_RESERVE, guard
     * pages = C2O_MAP_GUARD; vm_query describes the region (or gap) at va. */
    long (*vm_map)(uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off);
    int (*vm_unmap)(uint64_t addr, uint64_t len);
    int (*vm_protect)(uint64_t addr, uint64_t len, unsigned prot);
    int (*vm_query)(uint64_t va, struct c2o_vminfo *info);
};

/* The table for version, or 0 if this kernel doesn't serve it. */
const struct c2o_services *c2o_services(uint32_t version);
#endif
