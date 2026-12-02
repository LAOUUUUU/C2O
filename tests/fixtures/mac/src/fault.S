// M1 fixture: faults and exit codes from a Mach-O program, picked by the
// argument count C2O starts it with (x0 = argc): 1 reads address 0
// (__PAGEZERO, never mapped), 2 writes into its own __TEXT (read-only),
// 3 or more exits 7. Each fault must kill only this process. Our own code.
#include "darwin.inc"
.text
// The strings first: their lengths are used as immediates below.
rd:  .ascii "mac-fault: reading page zero\n"
.set rd_len, . - rd
wr:  .ascii "mac-fault: writing __TEXT\n"
.set wr_len, . - wr
ex:  .ascii "mac-fault: exiting with 7\n"
.set ex_len, . - ex
bad: .ascii "mac-fault: FAIL survived\n"
.set bad_len, . - bad
.p2align 2
.globl _start
_start:
    mov x19, x0
    cmp x19, #1
    b.ne 1f
    say rd, rd_len
    mov x1, #0
    ldr x0, [x1]
    b fail
1:  cmp x19, #2
    b.ne 2f
    say wr, wr_len
    adr x1, _start
    str xzr, [x1]
    b fail
2:  say ex, ex_len
    dexit 7
fail:
    say bad, bad_len
    dexit 1
