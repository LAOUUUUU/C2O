// M1 fixture: a BSD call number the Darwin table doesn't have (9999). XNU
// kills the process (SIGSYS); so does C2O. Our own code.
#include "darwin.inc"
.text
// The strings first: their lengths are used as immediates below.
msg: .ascii "mac-unknown: calling 9999\n"
.set msg_len, . - msg
bad: .ascii "mac-unknown: FAIL survived\n"
.set bad_len, . - bad
.p2align 2
.globl _start
_start:
    say msg, msg_len
    mov x16, #9999
    svc #0x80
    say bad, bad_len
    dexit 1
