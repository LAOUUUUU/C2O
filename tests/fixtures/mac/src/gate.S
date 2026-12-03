// M1 fixture: a Darwin program that uses the native C2O gate (svc #0xC2,
// getpid in x8). The kernel must kill it: the immediate isn't its
// personality's gate. Our own code.
#include "darwin.inc"
.text
// The strings first: their lengths are used as immediates below.
msg: .ascii "mac-gate: using the native gate\n"
.set msg_len, . - msg
bad: .ascii "mac-gate: FAIL survived\n"
.set bad_len, . - bad
.p2align 2
.globl _start
_start:
    say msg, msg_len
    mov x8, #4
    svc #0xC2
    say bad, bad_len
    dexit 1
