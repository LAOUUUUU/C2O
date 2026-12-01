/* EL1 exception vectors (Arm ARM D1.10.2: 16 entries of 128 bytes). Each
 * entry saves a struct trap_frame (trap.h) on the current stack, calls
 * trap_entry(frame, vector), then restores everything and returns.
 * Our own code. */
#define FRAME 288

.section .text
.balign 2048
.globl el1_vectors
el1_vectors:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    .balign 128
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x1, #\n
    b       trap_common
    .endr

trap_common:
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    str     x30, [sp, #240]
    mrs     x21, sp_el0
    mrs     x22, elr_el1
    stp     x21, x22, [sp, #248]
    mrs     x23, spsr_el1
    mrs     x24, esr_el1
    stp     x23, x24, [sp, #264]
    mrs     x25, far_el1
    str     x25, [sp, #280]

    mov     x0, sp
    bl      trap_entry

    ldp     x21, x22, [sp, #248]
    msr     sp_el0, x21
    msr     elr_el1, x22
    ldr     x23, [sp, #264]
    msr     spsr_el1, x23
    ldp     x0, x1, [sp, #0]
    ldp     x2, x3, [sp, #16]
    ldp     x4, x5, [sp, #32]
    ldp     x6, x7, [sp, #48]
    ldp     x8, x9, [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x19, [sp, #144]
    ldp     x20, x21, [sp, #160]
    ldp     x22, x23, [sp, #176]
    ldp     x24, x25, [sp, #192]
    ldp     x26, x27, [sp, #208]
    ldp     x28, x29, [sp, #224]
    ldr     x30, [sp, #240]
    add     sp, sp, #FRAME
    eret

/* Test helper (c2o.test=frame): load a known value into every general
 * register x0-x30, take a BRK #0x77; the handler flips bits 31:16 of every
 * saved register and steps over it. Every register must come back with
 * exactly the flipped value, which proves each one is restored from the
 * frame. Returns the number of wrong registers in x0. */
.globl trap_frame_selftest
trap_frame_selftest:
    sub     sp, sp, #96
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    .irp r, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x\r, #(0xc200 + \r)
    movk    x\r, #0x0c2f, lsl #48
    .endr
    brk     #0x77
    /* Park x16/x17 on the stack, use them as scratch and counter, then
     * check the parked values too. */
    stp     x16, x17, [sp, #-16]!
    mov     x17, #0
    .irp r, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,18,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x16, #(0xc200 + \r)
    movk    x16, #0xffff, lsl #16
    movk    x16, #0x0c2f, lsl #48
    cmp     x\r, x16
    cinc    x17, x17, ne
    .endr
    ldp     x0, x1, [sp], #16           /* the parked x16, x17 */
    movz    x16, #(0xc200 + 16)
    movk    x16, #0xffff, lsl #16
    movk    x16, #0x0c2f, lsl #48
    cmp     x0, x16
    cinc    x17, x17, ne
    movz    x16, #(0xc200 + 17)
    movk    x16, #0xffff, lsl #16
    movk    x16, #0x0c2f, lsl #48
    cmp     x1, x16
    cinc    x17, x17, ne
    mov     x0, x17
    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #96
    ret
