/* c2o-dyld (Mac track M2): the entry point and raw Darwin system calls.
 * The kernel starts dyld with sp at XNU's start-up frame ([the program's
 * mach_header], argc, argv..., 0, envp..., 0, apple..., 0) and every
 * register 0. dyld uses no library, so its system calls are here: each
 * returns its value, or minus the Darwin errno when the kernel sets the
 * carry flag. Our own code. */

    .text
    .globl __dyld_start
    .p2align 2
__dyld_start:
    mov     x0, sp                  /* the frame */
    mov     x29, #0
    mov     x30, #0
    bl      _dyld_main              /* never returns */
    brk     #1

.macro CALL name, nr
    .private_extern \name
    .p2align 2
\name:
    mov     x16, #\nr
    svc     #0x80
    b.cc    1f
    neg     x0, x0
1:  ret
.endm

CALL _dy_exit, 1
CALL _dy_read, 3
CALL _dy_write, 4
CALL _dy_open, 5
CALL _dy_close, 6
CALL _dy_munmap, 73
CALL _dy_mprotect, 74
CALL _dy_pread, 153
CALL _dy_mmap, 197
CALL _dy_fstat, 339

/* The stub a missing function is bound to jumps here with x0 = its name
 * (dyld.c writes the stubs; see missing_stub). */
