/* The Darwin system call layer of the darwin pack (Mac track M1): how a
 * Darwin program's `svc #0x80` is decoded, which call runs, and how the
 * result goes back (XNU's convention, measured on macOS 27.2 and read in
 * xnu's source as a specification, see research/mac-track/). Pure code:
 * the calls themselves come in through struct darwin_ops, so the host
 * tests drive it with fakes and the kernel module with the native kernel.
 *
 *   x16, low 32 bits as a signed int:
 *     0x80000000  platform call (M2: thread pointer); M1: unknown, killed
 *     < 0         Mach trap -x16; M1 has none: x0 = KERN_INVALID_ARGUMENT
 *     >= 0        BSD call (x16 & 0xffff); 0 = indirect: the number is
 *                 x0 & 0xffff and the arguments start at x1
 *   BSD results: success: carry clear, x0 = value, x1 = 0
 *                failure: carry set, x0 = positive Darwin errno, x1 = 0
 *   An unknown BSD number kills the process (XNU: SIGSYS).
 *   Every other register comes back unchanged. */
#ifndef C2O_DARWIN_SYS_H
#define C2O_DARWIN_SYS_H
#include <stdint.h>
#include "trap.h"

#define DARWIN_SVC_IMM   0x80
#define DARWIN_NR_REG    16
#define DARWIN_PLATFORM  ((int32_t)0x80000000u)
#define DARWIN_SPSR_C    (1ull << 29)       /* PSTATE.C in the saved SPSR */
#define KERN_INVALID_ARGUMENT 4

/* BSD call numbers M1 has (XNU's numbering). */
#define DARWIN_SYS_EXIT   1
#define DARWIN_SYS_WRITE  4
#define DARWIN_SYS_GETPID 20

/* Darwin errno values the translation can produce. */
#define DARWIN_EPERM 1
#define DARWIN_ENOENT 2
#define DARWIN_EIO 5
#define DARWIN_E2BIG 7
#define DARWIN_ENOEXEC 8
#define DARWIN_EBADF 9
#define DARWIN_ECHILD 10
#define DARWIN_ENOMEM 12
#define DARWIN_EFAULT 14
#define DARWIN_EBUSY 16
#define DARWIN_EEXIST 17
#define DARWIN_ENOTDIR 20
#define DARWIN_EISDIR 21
#define DARWIN_EINVAL 22
#define DARWIN_EMFILE 24
#define DARWIN_ENOSPC 28
#define DARWIN_EROFS 30
#define DARWIN_ENAMETOOLONG 63
#define DARWIN_ENOTEMPTY 66
#define DARWIN_ESTALE 70
#define DARWIN_ENOSYS 78
#define DARWIN_EFTYPE 79
#define DARWIN_EAUTH 80

/* What the layer needs from the kernel. Results of write/getpid are
 * native: >= 0, or a negative C2O_E* error. exit and kill don't return in
 * the kernel (the host fakes may). result puts a BSD result into the frame
 * the Darwin way (x0 and the carry flag): in the kernel that is
 * svc_result with the personality's PERS_RET_CARRY and darwin_errno as
 * map_error; darwin_result below is the same convention in plain code. */
struct darwin_ops {
    long (*write)(int64_t fd, uint64_t buf, uint64_t len);
    long (*getpid)(void);
    void (*exit)(uint32_t value);           /* exit(int): the 32-bit value; the status is its low 8 bits */
    void (*kill_badsys)(uint32_t nr, uint64_t x16);
    void (*result)(struct trap_frame *f, long r);
};

/* r >= 0: carry clear, x0 = r; r < 0: carry set, x0 = darwin_errno(r).
 * Only x0 and SPSR bit 29 change (x1 is the call layer's). */
void darwin_result(struct trap_frame *f, long r);

/* Run the call in f (from `svc #0x80`) and write its results into f. */
void darwin_syscall(struct trap_frame *f, const struct darwin_ops *ops);

/* A native C2O_E* error (negative) as a Darwin errno (positive). */
int darwin_errno(long c2o_err);
#endif
