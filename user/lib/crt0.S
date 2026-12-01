/* Native C2O program entry: x0 = argc, x1 = argv (on the stack), sp just
 * below argv, 16-byte aligned: main(argc, argv). main's return value is the exit code; output
 * still buffered (lib.c) is written first. */
#include "c2o_abi.h"
#ifndef C2O_USER_SVC
#define C2O_USER_SVC C2O_SVC_IMM   /* -DC2O_USER_SVC=0x7D for pktest */
#endif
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
    svc     #C2O_USER_SVC
1:  b       1b
