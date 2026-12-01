/* Context switch between kernel threads. Our own code, from the AAPCS64
 * (x19-x29, x30 and sp are what a called function must preserve). */

/* cpu_switch(from, to): save this thread's callee-saved registers, sp and
 * return address in *from, load *to's and return into it. Layout matches
 * struct context (thread.h). Called with interrupts masked and the
 * scheduler lock held. */
.section .text
.globl cpu_switch
cpu_switch:
    stp     x19, x20, [x0, #0]
    stp     x21, x22, [x0, #16]
    stp     x23, x24, [x0, #32]
    stp     x25, x26, [x0, #48]
    stp     x27, x28, [x0, #64]
    stp     x29, x30, [x0, #80]
    mov     x2, sp
    str     x2, [x0, #96]
    ldp     x19, x20, [x1, #0]
    ldp     x21, x22, [x1, #16]
    ldp     x23, x24, [x1, #32]
    ldp     x25, x26, [x1, #48]
    ldp     x27, x28, [x1, #64]
    ldp     x29, x30, [x1, #80]
    ldr     x2, [x1, #96]
    mov     sp, x2
    ret

/* A new thread's first return lands here, x19 = its struct thread. */
.globl thread_entry
thread_entry:
    mov     x0, x19
    mov     x29, #0                     /* end of the frame chain */
    bl      thread_start
1:  wfe
    b       1b
