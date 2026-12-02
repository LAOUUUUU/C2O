/* libSystem v0 (Mac track M2): the Darwin system call stubs. Each one puts
 * the call number in x16 and enters the kernel with svc #0x80 (the Darwin
 * gate); the arguments are already in x0-x5. On failure the kernel sets the
 * carry flag and puts a positive errno in x0: the stub stores it in errno
 * and returns -1 (MAP_FAILED for mmap). Mach traps have negative numbers
 * and return their value in x0 with no carry convention. Numbers are XNU's
 * (research/mac-track/RESEARCH.md, recommendation 3). Our own code. */

.macro BSD name, nr
    .globl \name
    .p2align 2
\name:
    mov     x16, #\nr
    svc     #0x80
    b.cs    __ls_cerror
    ret
.endm

/* Hidden helpers (C wrappers handle variadic or unusual calls). */
.macro BSDH name, nr
    .private_extern \name
    BSD \name, \nr
.endm

    .text
BSD _read, 3
BSD _write, 4
BSDH ___ls_sys_open, 5          /* open(path, flags, mode): mode is variadic for C callers */
BSD _close, 6
BSD _getpid, 20
BSD _munmap, 73
BSD _mprotect, 74
BSD _pread, 153
BSDH ___ls_sys_mmap, 197          /* mmap: the C wrapper refuses length 0 */
BSD _lseek, 199
BSDH ___ls_sys_sysctlbyname, 274  /* (name, namelen, old, oldlenp, new, newlen): see exit.c */
BSD _issetugid, 327
BSD _fstat, 339                  /* fstat64: the 64-bit-inode struct stat */
BSD _getentropy, 500

    .globl __exit
    .p2align 2
__exit:
    mov     x16, #1
    svc     #0x80
    brk     #1                   /* exit doesn't return */

/* errno = x0, return -1 */
    .private_extern __ls_cerror
    .p2align 2
__ls_cerror:
    stp     x29, x30, [sp, #-32]!
    mov     x29, sp
    str     x0, [sp, #16]
    bl      ___error
    ldr     x1, [sp, #16]
    str     w1, [x0]
    mov     x0, #-1
    ldp     x29, x30, [sp], #32
    ret

/* The platform call: x3 = 2 sets this thread's TSD base (TPIDRRO_EL0). */
    .private_extern ___ls_set_tsd
    .p2align 2
___ls_set_tsd:
    mov     x3, #2
    mov     x16, #0x80000000
    svc     #0x80
    ret

/* x3 = 3 reads it back into x0. */
    .private_extern ___ls_get_tsd
    .p2align 2
___ls_get_tsd:
    mov     x3, #3
    mov     x16, #0x80000000
    svc     #0x80
    ret

/* Mach traps -3 (mach_absolute_time: nanoseconds; the timebase is 1/1)
 * and -89 (mach_timebase_info(info *)). */
    .globl _mach_absolute_time
    .p2align 2
_mach_absolute_time:
    mov     x16, #-3
    svc     #0x80
    ret

    .globl _mach_timebase_info
    .p2align 2
_mach_timebase_info:
    mov     x16, #-89
    svc     #0x80
    ret

/* Stack probe: clang calls this before a frame bigger than a page, with
 * the frame's size in bytes in x9 (measured: Xcode clang, macOS 27.2). It
 * touches each 4 KiB page from sp down, so a frame can't jump over the
 * stack's guard page. Only x16, x17 and the flags change. */
    .globl ___chkstk_darwin
    .p2align 2
___chkstk_darwin:
    mov     x16, sp
    mov     x17, x9
1:  cmp     x17, #0x1000
    b.lo    2f
    sub     x16, x16, #0x1000
    ldrb    wzr, [x16]
    sub     x17, x17, #0x1000
    b       1b
2:  sub     x16, x16, x17
    ldrb    wzr, [x16]
    ret
