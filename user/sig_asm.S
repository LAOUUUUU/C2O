/* K9: instructions sigtest needs at known addresses. Our own code. */
#include "c2o_abi.h"
.text
/* x0 = address: load from it (a fault the handler steps over, x0 set). */
.globl fault_load
fault_load:
    ldr     x0, [x0]
    ret
/* brk #0x123; the handler steps over it and sets x0. */
.globl do_brk
do_brk:
    mov     x0, #1
    brk     #0x123
    ret
/* An undefined instruction. */
.globl do_udf
do_udf:
    mov     x0, #1
    udf     #5
    ret
/* Hold x2 in d20 (a register a C handler doesn't have to keep) across a
 * kill(x0, x1) whose handler clobbers it; return what d20 holds after. */
.globl d20_kill
d20_kill:
    fmov    d20, x2
    mov     x8, #SYS_KILL
    svc     #0xC2
    fmov    x0, d20
    ret
/* Set N Z C V, kill(x0, x1), return NZCV afterwards (the handler changes
 * them in its own code; sigreturn must bring ours back). */
.globl nzcv_kill
nzcv_kill:
    mov     x9, #0xf0000000
    msr     nzcv, x9
    mov     x8, #SYS_KILL
    svc     #0xC2
    mrs     x0, nzcv
    ret
.globl ret_target
ret_target:
    mov     x0, #0x55
    ret
