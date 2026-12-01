/* Native C2O program entry: x0 = the argument spawn passed, sp = the top of
 * a 16-byte-aligned stack. main's return value is the exit code; output
 * still buffered (lib.c) is written first. */
#include "c2o_abi.h"
.section .text.start, "ax"
.globl _start
_start:
    mov     x29, #0
    mov     x30, #0
    bl      main
    mov     x19, x0
    bl      print_flush
    mov     x0, x19
    mov     x8, #SYS_EXIT
    svc     #C2O_SVC_IMM
1:  b       1b
