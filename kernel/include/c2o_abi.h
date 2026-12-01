/* The native C2O system call ABI, shared by the kernel and user programs.
 * A program enters the kernel with `svc #0xC2`, the call number in x8 and
 * arguments in x0-x5; the result comes back in x0 (negative = error). */
#ifndef C2O_ABI_H
#define C2O_ABI_H

#define C2O_SVC_IMM 0xC2

/* Call numbers (x8). */
#define SYS_EXIT      0   /* exit(code): never returns; the parent sees code & 0xff */
#define SYS_WRITE     1   /* write(fd, buf, len): fd 1 and 2 are the console; bytes written */
#define SYS_YIELD     2   /* yield(): 0 */
#define SYS_SLEEP_MS  3   /* sleep_ms(ms): 0 */
#define SYS_GETPID    4   /* getpid(): pid */
#define SYS_SPAWN     5   /* spawn(name, name_len, arg): child pid; arg arrives in its x0 */
#define SYS_WAIT      6   /* wait(pid, status_ptr or 0): pid */
#define SYS_CLOCK_MS  7   /* clock_ms(): milliseconds since boot */
#define SYS_COUNT     8

/* Errors (negative results). */
#define C2O_ENOSYS  (-1)  /* no such call */
#define C2O_EFAULT  (-2)  /* a pointer isn't mapped for this access in the process */
#define C2O_EBADF   (-3)
#define C2O_EINVAL  (-4)
#define C2O_ENOENT  (-5)  /* no such program */
#define C2O_ECHILD  (-6)  /* not a child, or already being waited for */
#define C2O_ENOMEM  (-7)
#define C2O_ENOEXEC (-8)  /* not a format or personality the kernel knows */

/* The exit status of a process the kernel killed. Programs' own codes are
 * 0-255, so these can't be forged. */
#define C2O_STATUS_FAULT (-128)   /* a fault (bad access, undefined instruction...) */
#define C2O_STATUS_GATE  (-129)   /* svc with another personality's immediate */

/* Programs name their personality in an ELF note: owner "C2O", type 1,
 * the description a NUL-terminated personality name ("c2o" for native). */
#define C2O_NOTE_PERSONALITY 1

/* The user address space. */
#define USER_MIN        0x10000ull               /* nothing below: null guard */
#define USER_IMAGE_TOP  0x0000700000000000ull    /* program segments end below */
#define USER_STACK_TOP  0x00007ffffff00000ull
#define USER_STACK_SIZE 0x10000ull               /* 64 KiB, a guard page under it */
#define USER_TOP        0x0001000000000000ull    /* 48-bit TTBR0 range */
#define USER_IMAGE_MAX  0x10000000ull            /* 256 MiB of segments per program */
#endif
