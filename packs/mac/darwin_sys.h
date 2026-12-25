/* The Darwin system call layer of the darwin pack (Mac track M1): how a
 * Darwin program's `svc #0x80` is decoded, which call runs, and how the
 * result goes back (XNU's convention, measured on macOS 27.2 and read in
 * xnu's source as a specification, see research/mac-track/). Pure code:
 * the calls themselves come in through struct darwin_ops, so the host
 * tests drive it with fakes and the kernel module with the native kernel.
 *
 *   x16, low 32 bits as a signed int:
 *     0x80000000  platform call: x3 = 2 sets the thread's TSD base
 *                 (TPIDRRO_EL0) to x0, x3 = 3 returns it in x0; any
 *                 other x3 kills (M2)
 *     < 0         Mach trap -x16: x0 = its result (M2: -3, -89); unknown
 *                 traps give x0 = KERN_INVALID_ARGUMENT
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

/* BSD call numbers (XNU's numbering): M1, then M2. */
#define DARWIN_SYS_EXIT   1
#define DARWIN_SYS_WRITE  4
#define DARWIN_SYS_GETPID 20
#define DARWIN_SYS_READ   3
#define DARWIN_SYS_OPEN   5
#define DARWIN_SYS_CLOSE  6
#define DARWIN_SYS_MUNMAP 73
#define DARWIN_SYS_MPROTECT 74
#define DARWIN_SYS_PREAD  153
#define DARWIN_SYS_MMAP   197
#define DARWIN_SYS_LSEEK  199
#define DARWIN_SYS_SYSCTLBYNAME 274
#define DARWIN_SYS_ISSETUGID 327
#define DARWIN_SYS_FSTAT64 339
#define DARWIN_SYS_GETENTROPY 500

/* Mach traps (x16 = -n) and the platform call's operations. */
#define DARWIN_TRAP_ABSTIME  (-3)          /* mach_absolute_time: nanoseconds */
#define DARWIN_TRAP_TIMEBASE (-89)         /* mach_timebase_info(info *): 1/1 */
#define DARWIN_PLAT_SET_TSD 2
#define DARWIN_PLAT_GET_TSD 3
#define KERN_SUCCESS 0
#define KERN_INVALID_ADDRESS 1

/* Darwin values the M2 calls translate (fcntl.h, sys/mman.h). */
#define DARWIN_O_ACCMODE 0x3
#define DARWIN_O_WRONLY 0x1
#define DARWIN_O_RDWR 0x2
#define DARWIN_O_APPEND 0x8
#define DARWIN_O_NOFOLLOW 0x100
#define DARWIN_O_CREAT 0x200
#define DARWIN_O_TRUNC 0x400
#define DARWIN_O_EXCL 0x800
#define DARWIN_PROT_MASK 0x7
#define DARWIN_MAP_SHARED 0x1
#define DARWIN_MAP_PRIVATE 0x2
#define DARWIN_MAP_FIXED 0x10
#define DARWIN_MAP_NORESERVE 0x40
#define DARWIN_MAP_JIT 0x800
#define DARWIN_MAP_ANON 0x1000
#define DARWIN_PAGE 0x4000ull              /* what Darwin programs are told (hw.pagesize) */
#define DARWIN_STAT_SIZE 144
#define DARWIN_SYSCTL_NAME_MAX 64
#define DARWIN_ENTROPY_MAX 256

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
#define DARWIN_ENOTSUP 45
/* An error only the Darwin layer makes (C2O has no ENOTSUP): negative like
 * the C2O_E* codes, far from them, and darwin_errno turns it into ENOTSUP. */
#define DARWIN_ERR_NOTSUP (-0x4e01)
#define DARWIN_ERR_IO (-0x4e02)           /* EIO, said on purpose (getentropy without a source) */
#define DARWIN_EISDIR 21
#define DARWIN_EINVAL 22
#define DARWIN_EMFILE 24
#define DARWIN_ENOSPC 28
#define DARWIN_EROFS 30
#define DARWIN_EACCES 13
#define DARWIN_EPIPE 32
#define DARWIN_EINPROGRESS 36
#define DARWIN_EALREADY 37
#define DARWIN_ENOTSOCK 38
#define DARWIN_EDESTADDRREQ 39
#define DARWIN_EMSGSIZE 40
#define DARWIN_EPROTONOSUPPORT 43
#define DARWIN_EAFNOSUPPORT 47
#define DARWIN_EADDRINUSE 48
#define DARWIN_EADDRNOTAVAIL 49
#define DARWIN_ENETDOWN 50
#define DARWIN_ENETUNREACH 51
#define DARWIN_ECONNRESET 54
#define DARWIN_EISCONN 56
#define DARWIN_ENOTCONN 57
#define DARWIN_ETIMEDOUT 60
#define DARWIN_ECONNREFUSED 61
#define DARWIN_ENAMETOOLONG 63
#define DARWIN_EHOSTUNREACH 65
#define DARWIN_EPROTO 100
#define DARWIN_ENXIO 6
#define DARWIN_ENOTEMPTY 66
#define DARWIN_ESTALE 70
#define DARWIN_ENOSYS 78
#define DARWIN_EFTYPE 79
#define DARWIN_EAUTH 80

/* What the layer needs from the kernel (M1: write, getpid, exit, kill;
 * M2: the rest). Results of write/getpid are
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
    /* M2: a BSD call darwin_bsd_known() lists, other than the M1 three,
     * with the six arguments as the program passed them: >= 0, or a
     * negative C2O_E* error. */
    long (*bsd)(uint32_t nr, const uint64_t *a);
    /* M2: TPIDRRO_EL0 of the calling thread: set, and read. */
    void (*set_tsd)(uint64_t value);
    uint64_t (*get_tsd)(void);
    /* M2: Mach traps -3 and -89 (x0 = their result; a = x0-x5). */
    uint64_t (*abstime)(void);
    uint64_t (*timebase)(uint64_t info);
};

/* 1 for a BSD call this layer runs (M1 and M2). */
int darwin_bsd_known(uint32_t nr);

/* ---- pure translations for the M2 calls (the kernel module and the
 * host tests share them) ---- */
/* Darwin open flags to C2O_O_* (CLOEXEC, NONBLOCK, NOFOLLOW and other
 * hints are ignored until K9/K10). 0, or C2O_EINVAL (O_ACCMODE = 3). */
/* A new file's mode in C2O's open, from the one a program gave: only the
 * nine permission bits, less 022 (macOS's usual umask; C2O has none yet). */
uint32_t darwin_new_mode(uint32_t mode);
int darwin_open_flags(uint32_t dflags, unsigned *cflags);

/* mmap's arguments, checked and translated for vm_map. Darwin programs
 * believe in 16 KiB pages: a fixed address must be 16 KiB aligned and the
 * length is rounded up to 16 KiB (the kernel maps 4 KiB pages). */
struct darwin_map {
    uint64_t addr, len;
    unsigned prot, flags;        /* C2O_PROT_*, C2O_MAP_* */
    long fd;                     /* -1 for anonymous memory */
    uint64_t off;
};
/* 0, or a negative error (C2O_EINVAL, C2O_EBADF; DARWIN_ERR_NOTSUP for
 * shared writable file mappings and MAP_JIT). */
int darwin_mmap_args(uint64_t addr, uint64_t len, uint32_t prot, uint32_t flags, int32_t fd, uint64_t off,
                     struct darwin_map *out);
/* munmap/mprotect ranges: addr 16 KiB aligned, len rounded up to 16 KiB
 * (0 stays 0). 0, or C2O_EINVAL. */
int darwin_range(uint64_t addr, uint64_t len, uint64_t *rlen);
/* Darwin protections to C2O_PROT_*: 0, or C2O_EINVAL for unknown bits. */
int darwin_prot(uint32_t prot, unsigned *cprot);

/* A native stat as Darwin's 144-byte struct stat (out is little-endian bytes). */
struct c2o_stat;
void darwin_stat(const struct c2o_stat *in, uint8_t out[DARWIN_STAT_SIZE]);

/* sysctlbyname's read-only table: the value for name (len bytes, no NUL
 * needed), or 0 if it isn't one we answer. */
const void *darwin_sysctl(const char *name, uint64_t len, uint64_t *vlen);

/* A counter value as nanoseconds, for a counter running at frq Hz. */
uint64_t darwin_ns(uint64_t count, uint64_t frq);

/* r >= 0: carry clear, x0 = r; r < 0: carry set, x0 = darwin_errno(r).
 * Only x0 and SPSR bit 29 change (x1 is the call layer's). */
void darwin_result(struct trap_frame *f, long r);

/* Run the call in f (from `svc #0x80`) and write its results into f. */
void darwin_syscall(struct trap_frame *f, const struct darwin_ops *ops);

/* A native C2O_E* error (negative) as a Darwin errno (positive). */
int darwin_errno(long c2o_err);
#endif
