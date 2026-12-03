/* PAN and pointer-authentication keys (harden.h). Our own code, written
 * from the Arm ARM (ID_AA64ISAR0/1/2_EL1, ID_AA64MMFR1_EL1, SCTLR_EL1.SPAN
 * and EnIA, PSTATE.PAN, APIAKey*_EL1). See decision 008; the keys come
 * from the random generator since K10 (decision 024). */
#include "harden.h"
#include "kernel.h"
#include "random.h"
#include "sysreg.h"
#include "vm.h"

#define ID_AA64ISAR2_EL1 S3_0_C0_C6_2   /* reads as 0 where it doesn't exist */
#define PAN_REG          S3_0_C4_C2_3   /* PSTATE.PAN as a register, bit 22 */
#define SCTLR_ENIA       (1ull << 31)
/* read_sysreg stringifies its argument as written: expand the names first. */
#define rd(r)            read_sysreg(r)
#define XSTR(x)          STR_(x)
#define STR_(x)          #x


int pan_level(void) { return (int)((read_sysreg(id_aa64mmfr1_el1) >> 20) & 0xf); }

int pauth_level(void) {
    uint64_t i1 = read_sysreg(id_aa64isar1_el1), i2 = rd(ID_AA64ISAR2_EL1);
    int apa = (int)((i1 >> 4) & 0xf), api = (int)((i1 >> 8) & 0xf), apa3 = (int)((i2 >> 12) & 0xf);
    int m = apa > api ? apa : api;
    return m > apa3 ? m : apa3;
}

int pan_on(void) { return pan_level() && (rd(PAN_REG) & (1ull << 22)); }

int pauth_on(void) { return pauth_state[0] && (read_sysreg(sctlr_el1) & SCTLR_ENIA); }

/* PACIA1716 is in the hint space: a NOP where PAuth is missing or off. */
uint64_t pac_sign(uint64_t ptr, uint64_t mod) {
    register uint64_t x17 __asm__("x17") = ptr;
    register uint64_t x16 __asm__("x16") = mod;
    __asm__ volatile("hint #8" : "+r"(x17) : "r"(x16));
    return x17;
}

/* K10: the keys come from the kernel's random generator's early stage
 * (random.c: the DTB seed, RNDR, the counters, and timer jitter when those
 * give less than 256 bits), which seeds the generator from the same pool.
 * The first 16 bytes are the kernel key, the next 16 EL0's. */
void pauth_make_keys(uint64_t dtb_phys) {
    uint8_t out[32];
    random_early(dtb_phys, out);
    if (pauth_level()) {
        memcpy(&pauth_state[1], out, 32);      /* kernel lo, hi; EL0 lo, hi */
        pauth_state[0] = 1;
    }
    volatile uint8_t *wipe = out;
    for (unsigned i = 0; i < sizeof out; i++) wipe[i] = 0;
}

void harden_report(void) {
    if (!pan_level()) kprintf("c2o: harden: no PAN on this cpu (user memory not fenced off)\n");
    else if (!pan_on()) panic("harden: the cpu has PAN but PSTATE.PAN is clear");
    else kprintf("c2o: harden: pan on (level %d)\n", pan_level());
    int lvl = pauth_level();
    if (!lvl) {
        kprintf("c2o: harden: no pointer authentication on this cpu (return addresses unsigned)\n");
        return;
    }
    if (!pauth_on()) panic("harden: the cpu has PAuth but the kernel key isn't on");
    kprintf("c2o: harden: pauth on (level %d%s), keys from the random generator%s; EL0 has its own key\n", lvl,
            lvl >= 4 ? ", fpac" : "", random_seeded() ? "" : " before it was seeded (weak)");
}
