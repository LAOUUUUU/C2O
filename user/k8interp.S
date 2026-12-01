/* K8: the boot tests' "interpreter" (like dyld or ntdll): a static PIE the
 * k8test personality maps at a slide next to the program. It announces
 * itself through a pointer the kernel relocated, then jumps to the
 * program's entry (x0) with x0-x7 as the personality set them. Our own
 * code. */
.section .text.start, "ax"
.globl _start
_start:
    mov     x19, x0
    mov     x20, x1
    mov     x21, x2
    mov     x22, x3
    mov     x23, x4
    mov     x24, x5
    mov     x25, x6
    mov     x26, x7
    adrp    x9, msgptr
    ldr     x1, [x9, :lo12:msgptr]   /* the message's address: a RELATIVE relocation */
    mov     x0, #1
    mov     x2, #(msg_end - msg)
    mov     x16, #101                /* 100 + SYS_WRITE */
    svc     #0x7C
    mov     x0, x19
    mov     x1, x20
    mov     x2, x21
    mov     x3, x22
    mov     x4, x23
    mov     x5, x24
    mov     x6, x25
    mov     x7, x26
    br      x19

.section .rodata
msg:
    .ascii  "c2o: user: k8interp: started, handing over to the program\n"
msg_end:

.section .data
.balign 8
msgptr:
    .quad   msg
