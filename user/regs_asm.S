/* regs_check(rounds, seed): hold known values in x1-x30 (x8 = the call
 * number; seed < 0x10000 goes into bits 47:32 so processes differ)
 * and sp, then rounds times: set NZCV, yield (svc), check x8 and NZCV
 * came back, and spin long enough to be preempted. Then compare every
 * register. Only x0 may change across a system call. Returns the number
 * of mismatches. */
#include "c2o_abi.h"
#define NZCV_PATTERN 0x60000000         /* Z and C: a valid logical immediate */
.text
.globl regs_check
regs_check:
    sub     sp, sp, #144
    str     x1, [sp, #128]              /* seed */
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    str     x0, [sp, #96]               /* rounds left */
    str     xzr, [sp, #104]             /* mismatches */
    mov     x0, sp
    str     x0, [sp, #112]              /* sp to expect */
    .irp r, 1,2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    ldr     x\r, [sp, #128]
    lsl     x\r, x\r, #32
    movk    x\r, #(0xe000 + \r)
    movk    x\r, #0xc2e0, lsl #48
    .endr
1:  mov     x8, #SYS_YIELD
    movz    x0, #(NZCV_PATTERN >> 16), lsl #16
    msr     nzcv, x0
    svc     #C2O_SVC_IMM
    mrs     x0, nzcv
    str     x0, [sp, #120]
    cmp     x8, #SYS_YIELD
    cset    x0, ne
    ldr     x8, [sp, #120]
    eor     x8, x8, #NZCV_PATTERN
    cmp     x8, #0
    cinc    x0, x0, ne
    ldr     x8, [sp, #104]
    add     x8, x8, x0
    str     x8, [sp, #104]
    movz    x0, #0x4, lsl #16           /* spin: timer interrupts land here */
2:  subs    x0, x0, #1
    b.ne    2b
    ldr     x0, [sp, #96]
    subs    x0, x0, #1
    str     x0, [sp, #96]
    b.ne    1b
    ldr     x0, [sp, #104]
    mov     x8, sp
    ldr     x9, [sp, #112]
    cmp     x8, x9
    cinc    x0, x0, ne
    ldr     x9, [sp, #128]              /* x9 was used above: restore its value */
    lsl     x9, x9, #32
    movk    x9, #(0xe000 + 9)
    movk    x9, #0xc2e0, lsl #48
    .irp r, 1,2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    ldr     x8, [sp, #128]
    lsl     x8, x8, #32
    movk    x8, #(0xe000 + \r)
    movk    x8, #0xc2e0, lsl #48
    cmp     x\r, x8
    cinc    x0, x0, ne
    .endr
    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #144
    ret
