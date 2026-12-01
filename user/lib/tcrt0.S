/* Entry for test-personality programs: exit through that ABI. */
.section .text.start, "ax"
.globl _start
_start:
    mov     x29, #0
    mov     x30, #0
    bl      main
    bl      texit
1:  b       1b
