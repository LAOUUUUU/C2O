/* C2O entry point. Our own code, written from the arm64 boot protocol
 * (docs.kernel.org/arch/arm64/booting.html) for the Image header and the
 * Arm Architecture Reference Manual for the EL2 -> EL1 drop.
 *
 * Entry: x0 = physical address of the device tree, MMU off, interrupts
 * masked, at EL2 or EL1. Only the boot CPU arrives here: QEMU and PSCI
 * firmware keep the other CPUs off until we start them (K4). */

#define HCR_EL2_RW       (1 << 31)          /* EL1 runs AArch64 */
#define CNTHCTL_EL1PCTEN (1 << 0)           /* EL1 may read the counter */
#define CNTHCTL_EL1PCEN  (1 << 1)           /* EL1 may use the timer */
#define SCTLR_EL1_RES1   0x30d00800         /* MMU and caches off */
#define SPSR_EL1H_MASKED 0x3c5              /* EL1h, D A I F masked */
#define CPTR_EL2_RES1    0x22ff             /* bits 13, 9, 7:0: no FP/SIMD traps */
#define CPTR_EL2_TZ      (1 << 8)           /* RES1 when SVE is absent */
#define CPTR_EL2_TSM     (1 << 12)          /* RES1 when SME is absent */
#define ICC_SRE_EL2      S3_4_C12_C9_5
#define HCRX_EL2         S3_4_C1_C2_2

.section .text.head, "ax"
.globl _start
_start:
    b       real_start                  /* code0 */
    .long   0                           /* code1 */
    .quad   0x200000                    /* text_offset */
    .quad   __image_size                /* image_size, includes .bss */
    .quad   0x2                         /* flags: LE, 4K pages, 2 MB base */
    .quad   0, 0, 0                     /* res2-res4 */
    .ascii  "ARM\x64"                   /* magic */
    .long   0                           /* res5 */

real_start:
    mov     x19, x0                     /* keep the DTB address */
    mrs     x20, CurrentEL
    ubfx    x20, x20, #2, #2            /* x20 = EL we were entered at */

    cmp     x20, #2
    b.ne    at_el1

    /* EL2 -> EL1. Every EL2 register that changes what EL1 sees gets a
     * known value: firmware may leave them UNKNOWN (Arm ARM, D1/D19). */
    mov     x0, #HCR_EL2_RW
    msr     hcr_el2, x0
    isb
    mrs     x0, midr_el1                /* EL1 reads MIDR/MPIDR through these */
    msr     vpidr_el2, x0
    mrs     x0, mpidr_el1
    msr     vmpidr_el2, x0
    mov     x0, #(CNTHCTL_EL1PCTEN | CNTHCTL_EL1PCEN)
    msr     cnthctl_el2, x0             /* whole register: no timer traps */
    msr     cntvoff_el2, xzr

    ldr     x0, =CPTR_EL2_RES1          /* FP/SIMD, SVE, SME untrapped */
    mrs     x1, id_aa64pfr0_el1
    ubfx    x2, x1, #32, #4             /* SVE */
    cbnz    x2, 1f
    orr     x0, x0, #CPTR_EL2_TZ
1:  mrs     x1, id_aa64pfr1_el1
    ubfx    x2, x1, #24, #4             /* SME */
    cbnz    x2, 2f
    orr     x0, x0, #CPTR_EL2_TSM
2:  msr     cptr_el2, x0

    mov     x0, #0                      /* MDCR_EL2: no debug/PMU traps */
    mrs     x1, id_aa64dfr0_el1
    ubfx    x2, x1, #8, #4              /* PMUVer */
    cbz     x2, 3f
    cmp     x2, #0xf
    b.eq    3f
    mrs     x1, pmcr_el0
    ubfx    x0, x1, #11, #5             /* HPMN = all counters to EL1 */
3:  msr     mdcr_el2, x0

    mrs     x1, id_aa64pfr0_el1
    ubfx    x2, x1, #24, #4             /* GIC system registers? */
    cbz     x2, 4f
    mrs     x0, ICC_SRE_EL2
    orr     x0, x0, #0x1                /* SRE */
    orr     x0, x0, #0x8                /* Enable: EL1 may use them */
    msr     ICC_SRE_EL2, x0
    isb
4:  mrs     x1, id_aa64mmfr1_el1
    ubfx    x2, x1, #40, #4             /* HCRX_EL2 present? */
    cbz     x2, 5f
    msr     HCRX_EL2, xzr
5:  msr     hstr_el2, xzr
    msr     vttbr_el2, xzr
    adr     x0, el2_vectors             /* a stray HVC returns an error */
    msr     vbar_el2, x0

    mov     x0, #SPSR_EL1H_MASKED
    msr     spsr_el2, x0
    adr     x0, at_el1
    msr     elr_el2, x0
    eret

at_el1:
    msr     spsel, #1                   /* use SP_EL1 */
    ldr     x0, =SCTLR_EL1_RES1         /* known state even when entered at EL1 */
    msr     sctlr_el1, x0
    adr     x0, el1_vectors
    msr     vbar_el1, x0
    isb

    /* The image is linked at one address; refuse to run anywhere else
     * until the MMU is on (K3). */
    adr     x0, _start
    ldr     x1, =_start
    cmp     x0, x1
    b.ne    wrong_address

    ldr     x0, =__stack_top
    mov     sp, x0

    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
1:  cmp     x0, x1
    b.hs    2f
    str     xzr, [x0], #8
    b       1b

2:  mov     x0, x19
    mov     x1, x20
    bl      kmain
3:  wfe
    b       3b

wrong_address:
#ifdef C2O_EARLY_UART
    adr     x1, wrong_msg
    bl      early_puts_asm
#endif
4:  wfe
    b       4b

#ifdef C2O_EARLY_UART
/* Print the string at x1 on the board's known UART (C2O_EARLY_UART, set by
 * the Makefile for QEMU virt). Only used when nothing else works. */
early_puts_asm:
    ldr     x2, =C2O_EARLY_UART
5:  ldrb    w3, [x1], #1
    cbz     w3, 6f
    str     w3, [x2]
    b       5b
6:  ret
#endif

/* EL2 vectors, used only after the drop. A trap from EL1 (an HVC: this
 * kernel is its own hypervisor) returns PSCI NOT_SUPPORTED (-1) instead of
 * hanging; anything else stops. */
.balign 2048
el2_vectors:
    .rept 8
    b       .
    .balign 128
    .endr
    mov     x0, #-1                     /* lower EL, AArch64, sync */
    eret
    .balign 128
    .rept 7
    b       .
    .balign 128
    .endr

.section .rodata
wrong_msg:
    .asciz  "C2O PANIC: loaded at the wrong address (need 0x40200000)\r\n"
