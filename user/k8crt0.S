/* K8: entry of k8main: keep the start registers the k8test personality
 * set (x0-x7, x18) for main to check, then exit with main's value. */
.section .text.start, "ax"
.globl _start
_start:
    adrp    x9, k8start
    add     x9, x9, :lo12:k8start
    stp     x0, x1, [x9]
    stp     x2, x3, [x9, #16]
    stp     x4, x5, [x9, #32]
    stp     x6, x7, [x9, #48]
    str     x18, [x9, #64]
    mov     x10, sp
    str     x10, [x9, #72]
    mov     x29, #0
    mov     x30, #0
    bl      k8main
    mov     x16, #2                  /* exit(value) */
    svc     #0x7C
1:  b       1b
