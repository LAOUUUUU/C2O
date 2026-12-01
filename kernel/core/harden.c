/* PAN and pointer-authentication keys (harden.h). Our own code, written
 * from the Arm ARM (ID_AA64ISAR0/1/2_EL1, ID_AA64MMFR1_EL1, SCTLR_EL1.SPAN
 * and EnIA, PSTATE.PAN, APIAKey*_EL1, RNDR) and the Devicetree spec
 * (/chosen rng-seed, kaslr-seed). See decision 008. */
#include "fdt.h"
#include "harden.h"
#include "kernel.h"
#include "sha512.h"
#include "sysreg.h"
#include "vm.h"

#define ID_AA64ISAR2_EL1 S3_0_C0_C6_2   /* reads as 0 where it doesn't exist */
#define PAN_REG          S3_0_C4_C2_3   /* PSTATE.PAN as a register, bit 22 */
#define RNDR_REG         S3_3_C2_C4_0
#define SCTLR_ENIA       (1ull << 31)
#define BOOT_RAM_LO      0x40000000ull  /* the boot tables map RAM 1-2 GiB */
#define BOOT_RAM_HI      0x80000000ull
#define DTB_MAX          (2ull << 20)
/* read_sysreg stringifies its argument as written: expand the names first. */
#define rd(r)            read_sysreg(r)
#define XSTR(x)          STR_(x)
#define STR_(x)          #x

enum { SRC_RNDR = 1, SRC_DTB = 2, SRC_COUNTER = 4 };
static unsigned key_sources;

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

static int rndr(uint64_t *v) {
    uint64_t x, ok;
    /* NZCV = 0100 (Z set) when no random number could be returned. */
    __asm__ volatile("mrs %0, " XSTR(RNDR_REG) "\n cset %1, ne" : "=r"(x), "=r"(ok) : : "cc");
    *v = x;
    return (int)ok;
}

/* The DTB's seeds, if the pointer and the tree look sane. kmain checks the
 * tree properly later; here a bad one only means fewer sources. */
static void mix_dtb(struct sha512 *h, uint64_t dtb_phys) {
    if (dtb_phys < BOOT_RAM_LO || dtb_phys >= BOOT_RAM_HI - 40 || (dtb_phys & 7)) return;
    uint64_t room = BOOT_RAM_HI - dtb_phys;
    const void *blob = (const void *)(uintptr_t)phys_to_virt(dtb_phys);
    struct fdt f;
    if (!fdt_total_size(blob) || fdt_open(&f, blob, room < DTB_MAX ? room : DTB_MAX)) return;
    int chosen = fdt_find_path(&f, "/chosen");
    static const char *const seeds[] = { "rng-seed", "kaslr-seed" };
    for (unsigned i = 0; chosen >= 0 && i < 2; i++) {
        uint32_t len;
        const void *v = fdt_prop(&f, chosen, seeds[i], &len);
        if (!v || len < 8) continue;
        sha512_update(h, v, len);
        const uint8_t *b = v;
        for (uint32_t k = 0; k < len; k++)
            if (b[k]) { key_sources |= SRC_DTB; break; }   /* an all-zero seed isn't one */
    }
}

void pauth_make_keys(uint64_t dtb_phys) {
    struct sha512 h;
    uint8_t out[SHA512_DIGEST];
    static const char domain[] = "C2O pauth keys 1";
    sha512_init(&h);
    sha512_update(&h, domain, sizeof domain);
    uint64_t v[4] = { read_sysreg(cntvct_el0), read_sysreg(cntpct_el0), read_sysreg(midr_el1),
                      read_sysreg(mpidr_el1) };
    sha512_update(&h, v, sizeof v);
    key_sources |= SRC_COUNTER;
    if ((read_sysreg(id_aa64isar0_el1) >> 60) & 0xf) {
        for (int i = 0, got = 0; i < 32 && got < 8; i++)
            if (rndr(&v[0])) {
                sha512_update(&h, v, 8);
                got++;
                key_sources |= SRC_RNDR;
            }
    }
    mix_dtb(&h, dtb_phys);
    v[0] = read_sysreg(cntvct_el0);            /* the time all of that took */
    sha512_update(&h, v, 8);
    sha512_final(&h, out);
    if (pauth_level()) {
        memcpy(&pauth_state[1], out, 32);      /* kernel lo, hi; EL0 lo, hi */
        pauth_state[0] = 1;
    }
    volatile uint8_t *wipe = (volatile uint8_t *)v;
    for (unsigned i = 0; i < sizeof v; i++) wipe[i] = 0;
    wipe = out;
    for (unsigned i = 0; i < sizeof out; i++) wipe[i] = 0;
    wipe = (volatile uint8_t *)&h;
    for (unsigned i = 0; i < sizeof h; i++) wipe[i] = 0;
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
    kprintf("c2o: harden: pauth on (level %d%s), kernel key from%s%s%s%s; EL0 has its own key\n", lvl,
            lvl >= 4 ? ", fpac" : "", key_sources & SRC_RNDR ? " rndr" : "",
            key_sources & SRC_DTB ? " dtb-seed" : "", key_sources & SRC_COUNTER ? " counter" : "",
            key_sources & (SRC_RNDR | SRC_DTB) ? "" : " only (weak until K10's CSPRNG)");
}
