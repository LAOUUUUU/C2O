/* Kernel hardening set up at boot (see docs/modules/hardening.md and
 * decision 008): PAN (the kernel can't touch user memory except through
 * uaccess.c) and pointer authentication of the kernel's return addresses
 * (PAuth, APIA key; built with -mbranch-protection=pac-ret). */
#ifndef C2O_HARDEN_H
#define C2O_HARDEN_H

/* Shared with user/pacuser.c (the EL0 half of c2o.test=pauth-cpus): the
 * pointer and modifier both sides sign, and the marker in x2 of the
 * getpid call that hands the user's signatures to the kernel test. */
#define C2O_PAC_PTR   0x0000000000401000ull
#define C2O_PAC_MOD   0x00000000000002c0ull
#define C2O_PAC_MAGIC 0x0c2000000000a5a5ull

#ifndef __ASSEMBLER__
#include <stdint.h>

struct trap_frame;

/* start.S keeps the keys in .rodata (read-only once vm_init has run):
 * 0 on (1 when the CPU has address authentication), 8/16 the kernel's
 * APIA key (lo, hi), 24/32 the key EL0 runs with. */
extern uint64_t pauth_state[5];

/* Boot CPU, from start.S before kmain, MMU on with the boot tables, no C
 * frame live: derive both keys (SHA-512 of RNDR, the DTB's rng-seed and
 * kaslr-seed, the counters) and fill pauth_state. cpu_harden (start.S)
 * then loads the kernel key and sets SCTLR_EL1.EnIA on every CPU. */
void pauth_make_keys(uint64_t dtb_phys);

int pan_level(void);       /* ID_AA64MMFR1_EL1.PAN: 0 none, 1-3 PAN/PAN2/PAN3 */
int pauth_level(void);     /* highest of APA, API, APA3: 0 none, >= 4 FPAC */
int pan_on(void);          /* PSTATE.PAN set on this CPU */
int pauth_on(void);        /* keys made and SCTLR_EL1.EnIA set on this CPU */
uint64_t pac_sign(uint64_t ptr, uint64_t mod);   /* PACIA1716 with the current key */
void harden_report(void);  /* boot lines: what is on, the key's sources */

/* Boot-test probes (ktest_harden.c): while ktest_el0_mode is non-zero,
 * trap.c calls ktest_el0_entry at every entry from EL0. */
extern volatile int ktest_el0_mode;
void ktest_el0_entry(struct trap_frame *f);
#endif
#endif
