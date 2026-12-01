/* EL1 exception vectors (Arm ARM D1.10.2: 16 entries of 128 bytes).
 * K1 only reports and stops; K2 adds real handling. Our own code. */
.section .text
.balign 2048
.globl el1_vectors
el1_vectors:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    .balign 128
    mov     x0, #\n
    b       vector_report
    .endr

vector_report:
    mrs     x1, esr_el1
    mrs     x2, elr_el1
    mrs     x3, far_el1
    mrs     x4, spsr_el1
    bl      exception_report
1:  wfe
    b       1b
