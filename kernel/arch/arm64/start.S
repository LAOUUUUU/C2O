/* C2O entry point. Our own code, written from the arm64 boot protocol
 * (docs.kernel.org/arch/arm64/booting.html) for the Image header and the
 * Arm Architecture Reference Manual for the EL2 -> EL1 drop.
 *
 * Entry: x0 = physical address of the device tree, MMU off, interrupts
 * masked, at EL2 or EL1. Only the boot CPU arrives here: QEMU and PSCI
 * firmware keep the other CPUs off until we start them (K4). */

#define HCR_EL2_RW       (1 << 31)          /* EL1 runs AArch64 */
#define HCR_EL2_APK_API  (3 << 40)          /* EL1 may use PAuth keys and instructions */
#define CNTHCTL_EL1PCTEN (1 << 0)           /* EL1 may read the counter */
#define CNTHCTL_EL1PCEN  (1 << 1)           /* EL1 may use the timer */
#define SCTLR_EL1_RES1   0x30d00800         /* MMU and caches off */
#define SPSR_EL1H_MASKED 0x3c5              /* EL1h, D A I F masked */
#define CPTR_EL2_RES1    0x22ff             /* bits 13, 9, 7:0: no FP/SIMD traps */
#define CPTR_EL2_TZ      (1 << 8)           /* RES1 when SVE is absent */
#define CPTR_EL2_TSM     (1 << 12)          /* RES1 when SME is absent */
#define ICC_SRE_EL2      S3_4_C12_C9_5
#define KERNEL_VBASE     0xffff000000000000
/* Boot translation tables (see vm.h for the address space): */
#define MAIR_VALUE       0xff04             /* attr 0 Device-nGnRE, attr 1 Normal WB */
/* T0SZ=T1SZ=16 (48-bit), 4 KiB granules, walks inner/outer WB-WA,
 * inner shareable; IPS filled in from ID_AA64MMFR0_EL1.PARange. */
#define TCR_VALUE        0xb5103510
#define BLOCK_NORMAL     0x0040000000000705 /* AttrIndx 1, SH inner, AF, UXN */
#define BLOCK_DEVICE     0x0060000000000401 /* AttrIndx 0, AF, PXN, UXN */
#define SCTLR_MMU_C      (SCTLR_EL1_RES1 | (1 << 0) | (1 << 2) | (1 << 3)) /* M C SA */
#define SCTLR_MMU_ON     (SCTLR_MMU_C | (1 << 12))                         /* + I */
#define HCRX_EL2         S3_4_C1_C2_2
#define CPU_AREA         1024               /* percpu.h */
#define TCR_EPD0         (1 << 7)
#define CPACR_FPEN_ALL   (3 << 20)          /* no FP/SIMD traps at EL0 or EL1 */
#define ID_AA64ISAR2_EL1 S3_0_C0_C6_2       /* reads as 0 where it doesn't exist */
#define PAN_REG          S3_0_C4_C2_3       /* PSTATE.PAN, bit 22 */
#define APIAKEYLO_EL1    S3_0_C2_C1_0
#define APIAKEYHI_EL1    S3_0_C2_C1_1
#define SCTLR_SPAN       (1 << 23)          /* 0: every exception to EL1 sets PAN */
#define SCTLR_ENIA       (1 << 31)          /* PAuth with the APIA key, EL1 and EL0 */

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
    bl      drop_to_el1                 /* returns at EL1, to at_el1 */

at_el1:
    msr     spsel, #1                   /* use SP_EL1 */
    ldr     x0, =SCTLR_EL1_RES1         /* MMU and caches off, known state */
    msr     sctlr_el1, x0
    mov     x0, #CPACR_FPEN_ALL         /* FP/SIMD untrapped (user threads use it) */
    msr     cpacr_el1, x0
    bl      el0_lockdown
    adr     x0, el1_vectors_phys
    ldr     x0, [x0]
    msr     vbar_el1, x0                /* faults before the MMU is on */
    isb

    /* The image is linked at KERNEL_VBASE + 0x40200000 and must be loaded
     * at physical 0x40200000: the boot tables below assume it. */
    adr     x0, _start
    ldr     x1, =_start
    ldr     x2, =KERNEL_VBASE
    sub     x1, x1, x2
    cmp     x0, x1
    b.ne    wrong_address

    /* Clean and invalidate the image and .bss from the data cache before
     * writing anything: firmware may have left dirty lines there, which
     * could later be written back over what we write with caches off. */
    adr     x4, _start
    adrp    x5, __bss_end
    add     x5, x5, :lo12:__bss_end
    bl      dcache_civac_range

    /* Clear .bss (it holds the boot tables and stack), by physical address:
     * adrp/add are PC-relative, so they give physical addresses here. */
    adrp    x0, __bss_start
    add     x0, x0, :lo12:__bss_start
    adrp    x1, __bss_end
    add     x1, x1, :lo12:__bss_end
1:  cmp     x0, x1
    b.hs    2f
    str     xzr, [x0], #8
    b       1b

    /* Boot tables, shared by TTBR0 (identity, for the jump) and TTBR1:
     * L0[0] -> L1: 0-1 GiB devices, 1-2 GiB normal RAM (the kernel);
     * L0[256] (the device window) -> L1: 0-1 GiB devices. */
2:  adrp    x0, boot_l0
    adrp    x1, boot_l1_ram
    adrp    x2, boot_l1_dev
    orr     x3, x1, #3
    str     x3, [x0]
    orr     x3, x2, #3
    str     x3, [x0, #(256 * 8)]
    ldr     x3, =BLOCK_DEVICE
    str     x3, [x1]
    str     x3, [x2]
    ldr     x3, =(0x40000000 | BLOCK_NORMAL)
    str     x3, [x1, #8]

    /* Then invalidate .bss again, so no line fetched meanwhile hides the
     * tables and zeros just written (Apple's hypervisor runs real caches). */
    dsb     sy
    adrp    x4, __bss_start
    add     x4, x4, :lo12:__bss_start
    adrp    x5, __bss_end
    add     x5, x5, :lo12:__bss_end
    bl      dcache_civac_range

    ldr     x3, =MAIR_VALUE
    msr     mair_el1, x3
    ldr     x3, =TCR_VALUE
    mrs     x4, id_aa64mmfr0_el1
    ubfx    x4, x4, #0, #4              /* PARange */
    mov     x5, #5                      /* 48 bits: more needs 52-bit (LPA2) tables */
    cmp     x4, x5
    csel    x4, x4, x5, lo
    bfi     x3, x4, #32, #3             /* IPS */
    msr     tcr_el1, x3
    msr     ttbr0_el1, x0
    msr     ttbr1_el1, x0
    isb
    tlbi    vmalle1
    dsb     nsh
    isb
    ic      iallu                       /* empty the I-cache before turning it on */
    dsb     nsh
    isb
    ldr     x3, =SCTLR_MMU_ON
    msr     sctlr_el1, x3
    isb

    ldr     x3, =high_entry             /* now jump to the linked address */
    br      x3

high_entry:
    ldr     x0, =__stack_top
    mov     sp, x0
    ldr     x0, =(__exc_slots + 32768 - CPU_AREA)
    msr     tpidr_el1, x0               /* boot CPU's struct cpu (percpu.h) */
    ldr     x0, =el1_vectors
    msr     vbar_el1, x0
    isb
    /* Pointer-authentication keys, then PAN and the kernel key on: before
     * kmain, so no C frame signed without the key returns with it. */
    mov     x0, x19
    bl      pauth_make_keys
    bl      cpu_harden
    mov     x0, x19                     /* device tree, physical */
    mov     x1, x20
    bl      kmain
4:  wfe
    b       4b

/* Secondary CPUs start here from PSCI CPU_ON, at EL2 or EL1, MMU and
 * caches off, with x0 = the physical address of their struct smp_boot
 * (smp.c): 0 ttbr1, 8 tcr, 16 mair, 24 stack top, 32 struct cpu, all
 * cleaned to memory by the boot CPU. TTBR0 uses the boot tables' identity
 * map for the jump to the high half, then low walks go off again. */
.globl secondary_entry
secondary_entry:
    mov     x19, x0
    mrs     x0, CurrentEL
    ubfx    x0, x0, #2, #2
    cmp     x0, #2
    b.ne    1f
    bl      drop_to_el1
1:  msr     spsel, #1
    ldr     x0, =SCTLR_EL1_RES1
    msr     sctlr_el1, x0
    mov     x0, #CPACR_FPEN_ALL         /* FP/SIMD untrapped (user threads use it) */
    msr     cpacr_el1, x0
    bl      el0_lockdown
    adr     x0, el1_vectors_phys
    ldr     x0, [x0]
    msr     vbar_el1, x0
    isb
    ldr     x1, [x19, #0]
    ldr     x2, [x19, #8]
    ldr     x3, [x19, #16]
    msr     mair_el1, x3
    msr     tcr_el1, x2
    adrp    x0, boot_l0
    msr     ttbr0_el1, x0
    msr     ttbr1_el1, x1
    isb
    tlbi    vmalle1                     /* nothing stale from before */
    dsb     nsh
    isb
    ic      iallu
    dsb     nsh
    isb
    ldr     x3, =SCTLR_MMU_ON
    msr     sctlr_el1, x3
    isb
    ldr     x3, =secondary_high
    br      x3

secondary_high:
    ldr     x0, =KERNEL_VBASE
    add     x19, x19, x0                /* the struct through the linear map */
    ldr     x0, [x19, #24]
    mov     sp, x0
    ldr     x0, [x19, #32]
    msr     tpidr_el1, x0
    ldr     x0, =el1_vectors
    msr     vbar_el1, x0
    mrs     x0, tcr_el1                 /* low addresses fault again */
    orr     x0, x0, #TCR_EPD0
    msr     tcr_el1, x0
    isb
    tlbi    vmalle1
    dsb     nsh
    isb
    bl      cpu_harden                  /* PAN, the kernel's PAuth key */
    ldr     x0, [x19, #32]
    bl      secondary_main
2:  wfe
    b       2b

/* Called at EL2 with the MMU off (boot CPU and secondaries): set up EL2
 * and drop to EL1h, returning to the caller there. Uses x0-x2 only.
 */
drop_to_el1:
    /* EL2 -> EL1. Every EL2 register that changes what EL1 sees gets a
     * known value: firmware may leave them UNKNOWN (Arm ARM, D1/D19). */
    mov     x0, #HCR_EL2_RW
    mrs     x1, id_aa64isar1_el1        /* address authentication: APA, API */
    ubfx    x2, x1, #4, #8
    mrs     x1, ID_AA64ISAR2_EL1        /* APA3 */
    ubfx    x1, x1, #12, #4
    orr     x2, x2, x1
    cbz     x2, 0f
    orr     x0, x0, #HCR_EL2_APK_API    /* else key writes and PAC trap to EL2 */
0:  msr     hcr_el2, x0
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
    msr     elr_el2, x30                /* "return" to the caller, at EL1 */
    eret


wrong_address:
#ifdef C2O_EARLY_UART
    adr     x1, wrong_msg
    bl      early_puts_asm
#endif
5:  wfe
    b       5b

#ifdef C2O_EARLY_UART
/* Print the string at x1 on the board's known UART (C2O_EARLY_UART, set by
 * the Makefile for QEMU virt). Only used when nothing else works. */
early_puts_asm:
    ldr     x2, =C2O_EARLY_UART
6:  ldrb    w3, [x1], #1
    cbz     w3, 7f
    str     w3, [x2]
    b       6b
7:  ret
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

/* Clean and invalidate the data cache by address over [x4, x5), by line.
 * Uses x3, x4, x6; no stack. */
dcache_civac_range:
    mrs     x3, ctr_el0
    ubfx    x3, x3, #16, #4
    mov     x6, #4
    lsl     x3, x6, x3                  /* smallest data cache line, bytes */
    sub     x6, x3, #1
    bic     x4, x4, x6
1:  dc      civac, x4
    add     x4, x4, x3
    cmp     x4, x5
    b.lo    1b
    dsb     sy
    ret

/* el1_vectors' physical address, for faults before the MMU is on. */
.balign 8
el1_vectors_phys:
    .quad   el1_vectors - KERNEL_VBASE

.section .bss
.balign 4096
boot_l0:     .space 4096
boot_l1_ram: .space 4096
boot_l1_dev: .space 4096

/* Pointer-authentication keys (harden.h): written once by pauth_make_keys
 * while the boot tables map everything writable, read-only once vm_init
 * has set the kernel's permissions. 0 on, 8/16 kernel key, 24/32 EL0 key. */
.section .rodata
.balign 64
.globl pauth_state
pauth_state: .space 40

wrong_msg:
    .asciz  "C2O PANIC: loaded at the wrong address (need 0x40200000)\r\n"

/* Per CPU, MMU on, before any C runs there (boot CPU: after
 * pauth_make_keys filled pauth_state): SCTLR_EL1.SPAN = 0 and PSTATE.PAN =
 * 1, so EL1 never loads or stores user memory directly (uaccess.c goes
 * through the linear map); then the kernel's APIA key and SCTLR_EL1.EnIA.
 * EnIA covers EL0 too: vectors.S swaps in EL0's own key on the way out.
 * Clobbers x0-x3. */
.section .text
cpu_harden:
    mrs     x1, sctlr_el1
    mrs     x0, id_aa64mmfr1_el1
    ubfx    x0, x0, #20, #4             /* PAN (without it, bit 23 is RES1) */
    cbz     x0, 1f
    bic     x1, x1, #SCTLR_SPAN
    mov     x0, #(1 << 22)
    msr     PAN_REG, x0
1:  adrp    x0, pauth_state
    add     x0, x0, :lo12:pauth_state
    ldr     x2, [x0]
    cbz     x2, 2f                      /* no PAuth: EnIA stays clear (RES0) */
    ldp     x2, x3, [x0, #8]
    msr     APIAKEYLO_EL1, x2
    msr     APIAKEYHI_EL1, x3
    orr     x1, x1, #SCTLR_ENIA
2:  msr     sctlr_el1, x1
    isb
    ret

/* EL0 gets no timer, counter or PMU access: CNTKCTL_EL1 and PMUSERENR_EL0
 * reset to UNKNOWN values, and the kernel's tick is the virtual timer, so
 * a program that could write CNTV_CTL_EL0 could stop preemption on its
 * CPU. PMUSERENR_EL0 exists only with a PMU (ID_AA64DFR0_EL1.PMUVer).
 * Clobbers x0 only; runs with the MMU off or on. */
.section .text
el0_lockdown:
    msr     cntkctl_el1, xzr
    mrs     x0, id_aa64dfr0_el1
    ubfx    x0, x0, #8, #4              /* PMUVer: 0 none, 0xf IMPLEMENTATION DEFINED */
    cbz     x0, 1f
    cmp     x0, #0xf
    b.eq    1f
    msr     pmuserenr_el0, xzr
1:  isb
    ret
