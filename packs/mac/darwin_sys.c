/* The Darwin system call layer (Mac track M1): decode, run through
 * darwin_ops, return the XNU way. The convention is in darwin_sys.h; it
 * matches what probes on macOS 27.2 showed (research/mac-track/
 * EXTERNAL-local-probes.md) and the dispatch shape of xnu's sleh.c and
 * systemcalls.c, read as a specification. Our own code. */
#include "darwin_sys.h"
#include "c2o_abi.h"

int darwin_errno(long e) {
    switch (e) {
    case C2O_ENOSYS: return DARWIN_ENOSYS;
    case C2O_EFAULT: return DARWIN_EFAULT;
    case C2O_EBADF: return DARWIN_EBADF;
    case C2O_EINVAL: return DARWIN_EINVAL;
    case C2O_ENOENT: return DARWIN_ENOENT;
    case C2O_ECHILD: return DARWIN_ECHILD;
    case C2O_ENOMEM: return DARWIN_ENOMEM;
    case C2O_ENOEXEC: return DARWIN_ENOEXEC;
    case C2O_ENOTDIR: return DARWIN_ENOTDIR;
    case C2O_EISDIR: return DARWIN_EISDIR;
    case C2O_EEXIST: return DARWIN_EEXIST;
    case C2O_ENOTEMPTY: return DARWIN_ENOTEMPTY;
    case C2O_ENAMETOOLONG: return DARWIN_ENAMETOOLONG;
    case C2O_EMFILE: return DARWIN_EMFILE;
    case C2O_EBUSY: return DARWIN_EBUSY;
    case C2O_E2BIG: return DARWIN_E2BIG;
    case C2O_ENOSPC: return DARWIN_ENOSPC;
    case C2O_EROFS: return DARWIN_EROFS;
    case C2O_EBADPACK: return DARWIN_EFTYPE;   /* "inappropriate file type or format" */
    case C2O_ESIG: return DARWIN_EAUTH;        /* "authentication error" */
    case C2O_ESTALE: return DARWIN_ESTALE;
    default: return DARWIN_EIO;                /* an error this table doesn't know yet */
    }
}

/* The result of a BSD call into the frame: x0, x1 = 0, PSTATE.C. Only bit
 * 29 of the saved SPSR changes. */
static void bsd_return(struct trap_frame *f, long r) {
    if (r < 0) {
        f->x[0] = (uint64_t)darwin_errno(r);
        f->spsr |= DARWIN_SPSR_C;
    } else {
        f->x[0] = (uint64_t)r;
        f->spsr &= ~DARWIN_SPSR_C;
    }
    f->x[1] = 0;
}

void darwin_syscall(struct trap_frame *f, const struct darwin_ops *ops) {
    uint64_t x16 = f->x[DARWIN_NR_REG];
    int32_t t = (int32_t)(uint32_t)x16;
    if (t == DARWIN_PLATFORM) {
        ops->kill_badsys(0x80000000u, x16);      /* thread pointer calls come in M2 */
        return;
    }
    if (t < 0) {
        f->x[0] = KERN_INVALID_ARGUMENT;          /* no Mach traps in M1 */
        return;
    }
    uint32_t nr = (uint32_t)x16 & 0xffff;
    const uint64_t *a = &f->x[0];
    if (nr == 0) {                                /* indirect: syscall(nr, ...) */
        nr = (uint32_t)f->x[0] & 0xffff;
        a = &f->x[1];
    }
    long r;
    switch (nr) {
    case DARWIN_SYS_EXIT:
        ops->exit((int)(a[0] & 0xff));
        return;
    case DARWIN_SYS_WRITE:
        /* write(int fd, const void *buf, size_t n): XNU refuses n > INT_MAX. */
        r = a[2] > 0x7fffffff ? C2O_EINVAL : ops->write((int32_t)(uint32_t)a[0], a[1], a[2]);
        break;
    case DARWIN_SYS_GETPID:
        r = ops->getpid();
        break;
    default:
        ops->kill_badsys(nr, x16);
        return;
    }
    bsd_return(f, r);
}
