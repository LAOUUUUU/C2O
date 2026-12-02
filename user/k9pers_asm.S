/* K9: instructions k9pers needs at known addresses. Our own code. */
.text
.globl k9_brk, k9_brk_at
k9_brk:
    mov     x0, #1
k9_brk_at:
    brk     #9
    ret
.globl k9_load, k9_load_at
k9_load:
k9_load_at:
    ldr     x0, [x0]
    ret
.globl k9_udf
k9_udf:
    udf     #1
    ret
.globl k9_x18
k9_x18:
    mov     x0, x18
    ret
/* A k9test signal handler returns here with sp at the saved context:
 * frame_restore(sp) (call 200). */
.globl k9_restorer
k9_restorer:
    mov     x0, sp
    mov     x8, #200
    svc     #0x7B
    mov     x0, #98
    mov     x8, #0
    svc     #0x7B
1:  b       1b
