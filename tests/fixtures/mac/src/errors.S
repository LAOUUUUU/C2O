// M1 fixture: the Darwin call convention, checked from inside a program.
// A failing check prints its letter and the program exits 1; when all
// pass it prints "mac-errors: all checks passed" and exits 0. Our own code.
//   a  write(99): carry set, x0 = 9 (EBADF), x1 = 0
//   b  write(1, 0x10, 4): carry set, x0 = 14 (EFAULT)
//   c  write(1, msg): carry cleared (it was set before), x0 = length, x1 = 0
//   d  x16 = 0x1_0000_0014: getpid (only the low 32 bits of x16 count)
//   e  x16 = 0x10014: getpid (a BSD number is the low 16 bits)
//   f  x16 = 0, x0 = 20: indirect getpid
//   g  x16 = 0, x0 = 4: indirect write, arguments from x1
//   h  x2-x15 and x17-x28 come back unchanged from a call
//   i  x16 = -31 (a Mach trap M1 doesn't have): x0 = 4 (KERN_INVALID_ARGUMENT)
#include "darwin.inc"

.macro carry_on
    cmp xzr, xzr                // C = 1
.endm
.macro carry_off
    adds xzr, xzr, xzr          // C = 0
.endm
// Jump to fail with x20 pointing at the check's letter.
.macro failed letter
    adr x20, 9f
    b fail
9:  .ascii "\letter"
    .p2align 2
.endm

.text
// The strings first: their lengths are used as immediates below.
msg: .ascii "mac-errors: write works\n"
.set msg_len, . - msg
ind: .ascii "mac-errors: indirect write works\n"
.set ind_len, . - ind
ok:  .ascii "mac-errors: all checks passed\n"
.set ok_len, . - ok
bad: .ascii "mac-errors: FAIL check "
.set bad_len, . - bad
nl:  .ascii "\n"
.p2align 2

.globl _start
_start:
    // a
    carry_off
    mov x0, #99
    mov x1, #0x55
    mov x2, #1
    mov x16, #SYS_write
    svc #0x80
    b.cc 1f
    cmp x0, #9
    b.ne 1f
    cbnz x1, 1f
    b 2f
1:  failed a
2:
    // b
    carry_off
    mov x0, #1
    mov x1, #0x10
    mov x2, #4
    mov x16, #SYS_write
    svc #0x80
    b.cc 1f
    cmp x0, #14
    b.eq 2f
1:  failed b
2:
    // c
    carry_on
    mov x0, #1
    adr x1, msg
    mov x2, #msg_len
    mov x16, #SYS_write
    svc #0x80
    b.cs 1f
    mov x9, #msg_len
    cmp x0, x9
    b.ne 1f
    cbz x1, 2f
1:  failed c
2:
    // d
    carry_on
    mov x16, #0x14
    movk x16, #1, lsl #32
    svc #0x80
    b.cs 1f
    cmp x0, #0
    b.gt 2f
1:  failed d
2:  mov x21, x0                 // the pid, for e and f
    // e
    carry_on
    mov x16, #0x14
    movk x16, #1, lsl #16
    svc #0x80
    b.cs 1f
    cmp x0, x21
    b.eq 2f
1:  failed e
2:
    // f
    carry_on
    mov x16, #0
    mov x0, #SYS_getpid
    svc #0x80
    b.cs 1f
    cmp x0, x21
    b.eq 2f
1:  failed f
2:
    // g
    carry_on
    mov x16, #0
    mov x0, #SYS_write
    mov x1, #1
    adr x2, ind
    mov x3, #ind_len
    svc #0x80
    b.cs 1f
    mov x9, #ind_len
    cmp x0, x9
    b.eq 2f
1:  failed g
2:
    // h: x2-x15 and x17-x28 hold their own number + 0x100 across a call
    .irp r, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,17,18,19,20,21,22,23,24,25,26,27,28
    mov x\r, #(0x100 + \r)
    .endr
    mov x16, #SYS_getpid
    svc #0x80
    .irp r, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,17,18,19,20,21,22,23,24,25,26,27,28
    cmp x\r, #(0x100 + \r)
    b.ne 1f
    .endr
    b 2f
1:  failed h
2:
    // i
    mov x16, #-31
    mov x0, #0
    svc #0x80
    cmp x0, #4
    b.eq 2f
    failed i
2:
    say ok, ok_len
    dexit 0

// x20 = the failed check's letter
fail:
    say bad, bad_len
    mov x0, #1
    mov x1, x20
    mov x2, #1
    mov x16, #SYS_write
    svc #0x80
    say nl, 1
    dexit 1
