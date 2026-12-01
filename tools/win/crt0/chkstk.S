/* __chkstk for ARM64 Windows programs: touch every whole 4 KiB page of a
 * new stack frame, top down, before the caller moves sp, so a guard page
 * below the stack is hit in order. Contract (Microsoft's "Overview of ARM64
 * ABI conventions"): the frame size divided by 16 arrives in x15; x16 and
 * x17 may be clobbered; sp and every other register are kept. Our own code. */
    .text
    .globl __chkstk
    .p2align 2
__chkstk:
    lsl     x16, x15, #4            // frame size in bytes
    mov     x17, sp
1:  cmp     x16, #4096
    b.lo    2f
    sub     x17, x17, #4096
    ldr     xzr, [x17]              // the probe
    sub     x16, x16, #4096
    b       1b
2:  ret
