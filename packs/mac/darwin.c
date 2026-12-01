/* The mac pack's kernel module (Mac track M1): registers the Mach-O binary
 * format and the Darwin personality (svc #0x80, number in x16) with the
 * kernel, and runs Darwin calls on the native kernel. The parser
 * (macho.c) and the call layer (darwin_sys.c) are pure and tested on the
 * host; this file is the glue, and only uses what the module export table
 * (kernel/module/exports.c) offers. Our own code. */
#include <stddef.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "darwin_sys.h"
#include "kernel.h"
#include "macho.h"
#include "module.h"
#include "personality.h"
#include "process.h"
#include "trap.h"

/* In the export table (kernel/module/exports.c), which has no header. */
void syscall_native_dispatch(struct trap_frame *f);

/* The status of a process killed for a call its personality doesn't have
 * (XNU: SIGSYS). Requested from k8 for c2o_abi.h; this is the proposed
 * value until it is there. Negative, so no program's exit code forges it. */
#ifndef C2O_STATUS_BADSYS
#define C2O_STATUS_BADSYS (-130)
#endif

/* ---- Darwin calls on the native kernel ---- */
/* A native call on a frame of its own, so the Darwin frame's registers
 * (x8 included) stay as they were. */
static long native(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    struct trap_frame t;
    memset(&t, 0, sizeof t);
    t.x[0] = a0;
    t.x[1] = a1;
    t.x[2] = a2;
    t.x[8] = nr;
    syscall_native_dispatch(&t);
    return (long)t.x[0];
}

static long d_write(int64_t fd, uint64_t buf, uint64_t len) {
    return fd < 0 ? C2O_EBADF : native(SYS_WRITE, (uint64_t)fd, buf, len);
}
static long d_getpid(void) { return native(SYS_GETPID, 0, 0, 0); }
static void d_exit(int code) { process_exit(code); }

static void d_kill(uint32_t nr, uint64_t x16) {
    long pid = d_getpid();
    if (nr == 0x80000000u)
        kprintf("c2o: darwin: process %ld killed: the platform call isn't there yet (x16 = 0x%llx)\n", pid,
                (unsigned long long)x16);
    else
        kprintf("c2o: darwin: process %ld killed: no Darwin system call %u (x16 = 0x%llx)\n", pid, nr,
                (unsigned long long)x16);
    process_exit(C2O_STATUS_BADSYS);
}

static const struct darwin_ops ops = { d_write, d_getpid, d_exit, d_kill };

static void dispatch(struct trap_frame *f) { darwin_syscall(f, &ops); }

/* ---- registration ---- */
static int load(const void *file, size_t len, struct exec_image *img) {
    int r = macho_load(file, len, img);
    if (r) kprintf("c2o: darwin: Mach-O refused: %s\n", macho_strerror(r));
    return r;
}

static const struct binfmt macho_format = { "mach-o", macho_probe, load };
static const struct personality darwin = { "darwin", DARWIN_SVC_IMM, DARWIN_NR_REG, dispatch };

static int mac_init(void) {
    if (binfmt_register(&macho_format)) {
        kprintf("c2o: darwin: can't register the Mach-O format\n");
        return -1;
    }
    if (personality_register(&darwin)) {
        kprintf("c2o: darwin: can't register the darwin personality (svc #0x80)\n");
        binfmt_unregister(&macho_format);
        return -1;
    }
    kprintf("c2o: darwin: Mach-O format and darwin personality (svc #0x80, x16) registered\n");
    return 0;
}

static void mac_exit(void) {
    int a = personality_unregister(&darwin), b = binfmt_unregister(&macho_format);
    kprintf("c2o: darwin: unregistered (%d, %d)\n", a, b);
}

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, "mac", mac_init, mac_exit };
