/* EL1 exception vectors (Arm ARM D1.10.2: 16 entries of 128 bytes). Each
 * entry saves a struct trap_frame (trap.h) on the current stack, calls
 * trap_entry(frame, vector), then restores everything and returns.
 * Our own code. */
#define FRAME 288
#define APIAKEYLO_EL1 S3_0_C2_C1_0
#define APIAKEYHI_EL1 S3_0_C2_C1_1

/* Load one of the APIA keys in pauth_state (start.S: 8 kernel, 24 EL0)
 * if the CPU has PAuth. SCTLR_EL1.EnIA covers EL1 and EL0 alike, so EL0
 * runs with its own key and the kernel's goes back in at every entry from
 * EL0: a program can never sign with the kernel's key. Uses x2-x4. */
.macro pauth_key off, sync
    adrp    x2, pauth_state
    add     x2, x2, :lo12:pauth_state
    ldr     x3, [x2]
    cbz     x3, .Lno_pauth\@
    ldp     x3, x4, [x2, #\off]
    msr     APIAKEYLO_EL1, x3
    msr     APIAKEYHI_EL1, x4
    .if \sync
    isb                                 /* before trap_entry's first PACIASP */
    .endif
.Lno_pauth\@:
.endm

.section .text
.balign 2048
.globl el1_vectors
el1_vectors:
    /* 0-3: from EL1 with SP_EL0 (unused); 8-15: from EL0, where SP_EL1 is
     * a fresh kernel stack. Plain entries. */
    .irp n, 0,1,2,3
    .balign 128
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x1, #\n
    b       trap_common
    .endr
    /* 4-7: from the kernel (EL1h). First check that the frame doesn't land
     * in a stack guard: every kernel stack is the upper half of a 32 KiB
     * slot whose lower half is unmapped (linker.ld, vm.c), so an address is
     * in a guard when its bit 14 is clear. Kernel C code never uses x18
     * (the AAPCS64 platform register; built with -ffixed-x18), so it is
     * free here as scratch. */
    .irp n, 4,5,6,7
    .balign 128
    sub     x18, sp, #FRAME
    tbz     x18, #14, 1f
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x1, #\n
    b       trap_common
    /* Overflow: report from this CPU's exception stack, which ends where
     * TPIDR_EL1 points (its struct cpu). SP_EL0 keeps the old sp: this
     * path never returns. */
1:  mov     x18, sp
    msr     sp_el0, x18
    mrs     x18, tpidr_el1
    mov     sp, x18
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x1, #\n
    b       overflow_common
    .endr
    .irp n, 8,9,10,11,12,13,14,15
    .balign 128
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x1, #\n
    b       trap_common
    .endr

.macro save_rest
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
.endm

overflow_common:
    save_rest
    mov     x0, sp
    mrs     x2, sp_el0                  /* the overflowing sp */
    bl      trap_overflow               /* reports and stops */
3:  wfe
    b       3b

trap_common:
    save_rest
    cmp     x1, #8                      /* from EL0: the kernel's key back in */
    b.lo    1f
    pauth_key 8, 1
1:  mov     x0, sp
    bl      trap_entry
.globl trap_return
trap_return:
    ldp     x21, x22, [sp, #248]
    msr     sp_el0, x21
    msr     elr_el1, x22
    ldr     x23, [sp, #264]
    msr     spsr_el1, x23
    tst     x23, #0xf                   /* M[3:0] = 0: back to EL0t */
    b.ne    1f
    pauth_key 24, 0                     /* EL0's key; the eret synchronises */
1:  ldp     x0, x1, [sp, #0]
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

/* user_return(frame): enter EL0 for the first time. The frame sits at the
 * top of the thread's kernel stack (process.c), so after the eret SP_EL1 is
 * that stack's top again, where the next exception from EL0 pushes its
 * frame. Interrupts masked. */
.globl user_return
user_return:
    mov     sp, x0
    b       trap_return

/* Test helper (c2o.test=frame): load a known value into every general
 * register x0-x30, clear the flags and set sp_el0, then take a BRK #0x77.
 * The handler flips bits 31:16 of every saved register and of sp_el0,
 * inverts N Z C V, and steps over the BRK. Everything must come back with
 * exactly the changed value, which proves each piece of state is restored
 * from the frame. x18 isn't checked: kernel-mode entries use it as scratch.
 * Returns the number of wrong items in x0. */
#define SP_EL0_TEST 0x0c2f00000000c2ff
.globl trap_frame_selftest
trap_frame_selftest:
    sub     sp, sp, #112
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    mrs     x0, sp_el0
    str     x0, [sp, #96]
    movz    x0, #0xc2ff
    movk    x0, #0x0c2f, lsl #48
    msr     sp_el0, x0
    .irp r, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x\r, #(0xc200 + \r)
    movk    x\r, #0x0c2f, lsl #48
    .endr
    msr     nzcv, xzr
    brk     #0x77
    /* Park x16, x17, the flags and sp_el0, then use x16/x17 as scratch and
     * counter. */
    stp     x16, x17, [sp, #-32]!
    mrs     x16, nzcv
    str     x16, [sp, #16]
    mrs     x16, sp_el0
    str     x16, [sp, #24]
    mov     x17, #0
    .irp r, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x16, #(0xc200 + \r)
    movk    x16, #0xffff, lsl #16
    movk    x16, #0x0c2f, lsl #48
    cmp     x\r, x16
    cinc    x17, x17, ne
    .endr
    ldp     x0, x1, [sp, #0]            /* the parked x16, x17 */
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
    ldp     x0, x1, [sp, #16]           /* the parked flags and sp_el0 */
    movz    x16, #0xf000, lsl #16       /* N Z C V all set */
    cmp     x0, x16
    cinc    x17, x17, ne
    movz    x16, #0xc2ff
    movk    x16, #0xffff, lsl #16
    movk    x16, #0x0c2f, lsl #48
    cmp     x1, x16
    cinc    x17, x17, ne
    add     sp, sp, #32
    mov     x0, x17
    ldr     x1, [sp, #96]
    msr     sp_el0, x1
    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #112
    ret

/* Test helper (c2o.test=frame): with interrupts on, hold a known value in
 * every register except x0 (counter address), x1 (target) and x3 (scratch),
 * and spin until *x0 reaches x1, so timer interrupts land in the middle.
 * x18 isn't checked (kernel-mode entry scratch). Also run by threads that
 * get preempted and moved between CPUs (c2o.test=preempt).
 * Returns the number of registers that changed. */
.globl irq_frame_selftest
irq_frame_selftest:
    sub     sp, sp, #96
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    .irp r, 2,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x\r, #(0xc200 + \r)
    movk    x\r, #0x0c2e, lsl #48
    .endr
1:  ldr     x3, [x0]
    cmp     x3, x1
    b.lo    1b
    mov     x1, #0
    .irp r, 2,4,5,6,7,8,9,10,11,12,13,14,15,16,17,19,20,21,22,23,24,25,26,27,28,29,30
    movz    x3, #(0xc200 + \r)
    movk    x3, #0x0c2e, lsl #48
    cmp     x\r, x3
    cinc    x1, x1, ne
    .endr
    mov     x0, x1
    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #96
    ret

/* vm_switch_ttbr1(root): called at its physical (identity-mapped) address
 * with interrupts masked. Turns TTBR1 walks off (TCR_EL1.EPD1), empties the
 * TLB, installs the new TTBR1 and turns walks back on, so old and new
 * kernel mappings never meet in the TLB. Touches no memory: the stack is a
 * TTBR1 address. Returns to the caller's (high) address. */
.globl vm_switch_ttbr1
vm_switch_ttbr1:
    mrs     x1, tcr_el1
    orr     x2, x1, #(1 << 23)          /* EPD1 */
    msr     tcr_el1, x2
    isb
    tlbi    vmalle1
    dsb     nsh
    isb
    msr     ttbr1_el1, x0
    isb
    msr     tcr_el1, x1
    isb
    ret

/* Test helper (c2o.test=preempt): hold known values in x19-x28 (the
 * registers a called function must preserve) across a call to fn, which
 * switches threads; returns how many came back changed. */
.globl callee_saved_selftest
callee_saved_selftest:
    sub     sp, sp, #96
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    .irp r, 19,20,21,22,23,24,25,26,27,28
    movz    x\r, #(0xc500 + \r)
    movk    x\r, #0x0c25, lsl #48
    .endr
    blr     x0
    mov     x0, #0
    .irp r, 19,20,21,22,23,24,25,26,27,28
    movz    x1, #(0xc500 + \r)
    movk    x1, #0x0c25, lsl #48
    cmp     x\r, x1
    cinc    x0, x0, ne
    .endr
    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #96
    ret
