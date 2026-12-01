/* fp_check(in, out, rounds, fpcr, fpsr, ctl): load q0-q31 from in, set
 * FPCR/FPSR, then rounds times: yield, and spin ~2 ms of instructions; then
 * store q0-q31 to out and FPCR/FPSR/TPIDR_EL0 to ctl (TPIDR_EL0 starts as in[0]). Only x registers are used in
 * between, so any change to the vector state is the kernel's doing. */
#include "c2o_abi.h"
.text
.globl fp_check
fp_check:
    mov     x9, x0
    ldp     q0, q1, [x9, #0]
    ldp     q2, q3, [x9, #32]
    ldp     q4, q5, [x9, #64]
    ldp     q6, q7, [x9, #96]
    ldp     q8, q9, [x9, #128]
    ldp     q10, q11, [x9, #160]
    ldp     q12, q13, [x9, #192]
    ldp     q14, q15, [x9, #224]
    ldp     q16, q17, [x9, #256]
    ldp     q18, q19, [x9, #288]
    ldp     q20, q21, [x9, #320]
    ldp     q22, q23, [x9, #352]
    ldp     q24, q25, [x9, #384]
    ldp     q26, q27, [x9, #416]
    ldp     q28, q29, [x9, #448]
    ldp     q30, q31, [x9, #480]
    msr     fpcr, x3
    msr     fpsr, x4
    ldr     x13, [x9]
    msr     tpidr_el0, x13              /* the thread pointer must survive too */
    mov     x10, x1
    mov     x11, x2
    mov     x12, x5
1:  mov     x8, #SYS_YIELD
    svc     #C2O_SVC_IMM
    movz    x13, #0x8, lsl #16          /* ~0.5M iterations */
2:  subs    x13, x13, #1
    b.ne    2b
    subs    x11, x11, #1
    b.ne    1b
    stp     q0, q1, [x10, #0]
    stp     q2, q3, [x10, #32]
    stp     q4, q5, [x10, #64]
    stp     q6, q7, [x10, #96]
    stp     q8, q9, [x10, #128]
    stp     q10, q11, [x10, #160]
    stp     q12, q13, [x10, #192]
    stp     q14, q15, [x10, #224]
    stp     q16, q17, [x10, #256]
    stp     q18, q19, [x10, #288]
    stp     q20, q21, [x10, #320]
    stp     q22, q23, [x10, #352]
    stp     q24, q25, [x10, #384]
    stp     q26, q27, [x10, #416]
    stp     q28, q29, [x10, #448]
    stp     q30, q31, [x10, #480]
    mrs     x0, fpcr
    mrs     x1, fpsr
    stp     x0, x1, [x12]
    mrs     x0, tpidr_el0
    str     x0, [x12, #16]
    mov     x0, #0
    ret

/* fp_read(out, ctl): store q0-q31 to out and FPCR, FPSR, TPIDR_EL0 to ctl. */
.globl fp_read
fp_read:
    stp     q0, q1, [x0, #0]
    stp     q2, q3, [x0, #32]
    stp     q4, q5, [x0, #64]
    stp     q6, q7, [x0, #96]
    stp     q8, q9, [x0, #128]
    stp     q10, q11, [x0, #160]
    stp     q12, q13, [x0, #192]
    stp     q14, q15, [x0, #224]
    stp     q16, q17, [x0, #256]
    stp     q18, q19, [x0, #288]
    stp     q20, q21, [x0, #320]
    stp     q22, q23, [x0, #352]
    stp     q24, q25, [x0, #384]
    stp     q26, q27, [x0, #416]
    stp     q28, q29, [x0, #448]
    stp     q30, q31, [x0, #480]
    mrs     x2, fpcr
    mrs     x3, fpsr
    stp     x2, x3, [x1]
    mrs     x2, tpidr_el0
    str     x2, [x1, #16]
    ret
