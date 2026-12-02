/* The mac pack's kernel module (Mac track M1): registers the Mach-O binary
 * format and the Darwin personality (svc #0x80, number in x16) with the
 * kernel, and runs Darwin calls on the native kernel. The parser
 * (macho.c) and the call layer (darwin_sys.c) are pure and tested on the
 * host; this file is the glue. Module API 2: everything goes through the
 * personality service table (services.h), asked for once in init. Results
 * use the kernel's carry convention (PERS_RET_CARRY, darwin_errno as
 * map_error, svc_result). Our own code. */
#include <stddef.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "darwin_sys.h"
#include "macho.h"
#include "module.h"
#include "personality.h"
#include "services.h"
#include "trap.h"

static const struct c2o_services *S;

/* ---- Darwin calls on the native kernel ---- */
/* A native call on a frame of its own (svc_native reads x0-x5 of it), so
 * the Darwin frame stays as the program left it. */
static long native(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    struct trap_frame t = { 0 };
    t.x[0] = a0;
    t.x[1] = a1;
    t.x[2] = a2;
    return S->svc_native(&t, nr);
}

static long d_write(int64_t fd, uint64_t buf, uint64_t len) {
    return fd < 0 ? C2O_EBADF : native(SYS_WRITE, (uint64_t)fd, buf, len);
}
static long d_getpid(void) { return S->proc_pid(S->proc_current()); }
static void d_exit(uint32_t value) { S->proc_exit(value); }

static void d_kill(uint32_t nr, uint64_t x16) {
    int pid = S->proc_pid(S->proc_current());
    if (nr == 0x80000000u)
        S->kprintf("c2o: darwin: process %d killed: the platform call isn't there yet (x16 = 0x%llx)\n", pid,
                   (unsigned long long)x16);
    else
        S->kprintf("c2o: darwin: process %d killed: no Darwin system call %u (x16 = 0x%llx)\n", pid, nr,
                   (unsigned long long)x16);
    S->proc_kill(C2O_STATUS_BADSYS);
}

static void d_result(struct trap_frame *f, long r) { S->svc_result(f, r); }

static const struct darwin_ops ops = { d_write, d_getpid, d_exit, d_kill, d_result };

static void dispatch(struct trap_frame *f) { darwin_syscall(f, &ops); }

static long map_error(long err) { return darwin_errno(err); }

/* ---- registration ---- */
static int load(const void *file, size_t len, struct exec_image *img) {
    int r = macho_load(file, len, img);
    if (r) S->kprintf("c2o: darwin: Mach-O refused: %s\n", macho_strerror(r));
    return r;
}

static const struct binfmt macho_format = { "mach-o", macho_probe, load, 0 };
/* No exec hooks yet (M2 brings dyld, the Darwin stack and TPIDRRO_EL0):
 * the native stack layout and first registers. */
static const struct pers_ops darwin_ops = { PERS_OPS_VERSION, 0, PERS_RET_CARRY, 0, map_error, 0, 0, 0, 0, 0, 0, 0 };
static const struct personality darwin = { "darwin", DARWIN_SVC_IMM, DARWIN_NR_REG, dispatch, &darwin_ops };

static int mac_init(void) {
    S = c2o_services(C2O_SERVICES_VERSION);
    if (!S || S->size < sizeof *S) return -1;
    if (S->binfmt_register(&macho_format)) {
        S->kprintf("c2o: darwin: can't register the Mach-O format\n");
        return -1;
    }
    if (S->personality_register(&darwin)) {
        S->kprintf("c2o: darwin: can't register the darwin personality (svc #0x80)\n");
        S->binfmt_unregister(&macho_format);
        return -1;
    }
    S->kprintf("c2o: darwin: Mach-O format and darwin personality (svc #0x80, x16) registered\n");
    return 0;
}

static void mac_exit(void) {
    int a = S->personality_unregister(&darwin), b = S->binfmt_unregister(&macho_format);
    S->kprintf("c2o: darwin: unregistered (%d, %d)\n", a, b);
}

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, "mac", mac_init, mac_exit };
