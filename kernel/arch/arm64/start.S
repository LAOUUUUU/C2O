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
    mov     x0, #HCR_EL2_RW
    msr     hcr_el2, x0
    mrs     x0, cnthctl_el2
    orr     x0, x0, #(CNTHCTL_EL1PCTEN | CNTHCTL_EL1PCEN)
    msr     cnthctl_el2, x0
    msr     cntvoff_el2, xzr
    ldr     x0, =SCTLR_EL1_RES1
    msr     sctlr_el1, x0
    mov     x0, #SPSR_EL1H_MASKED
    msr     spsr_el2, x0
    adr     x0, at_el1
    msr     elr_el2, x0
    eret

at_el1:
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
    adr     x1, wrong_msg
    bl      early_puts_asm
4:  wfe
    b       4b

/* Print the string at x1 on QEMU virt's PL011 (0x09000000). The only
 * hard-coded device address in C2O: used only when nothing else works. */
early_puts_asm:
    mov     x2, #0x09000000
5:  ldrb    w3, [x1], #1
    cbz     w3, 6f
    str     w3, [x2]
    b       5b
6:  ret

.section .rodata
wrong_msg:
    .asciz  "C2O PANIC: loaded at the wrong address (need 0x40200000)\r\n"
