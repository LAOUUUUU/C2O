/* PSCI calls. Our own code, written from Arm DEN 0022 (PSCI) and DEN 0028
 * (SMC Calling Convention). The conduit (hvc or smc) comes from the
 * device tree's /psci "method" property. */
#include "psci.h"
#include "kernel.h"

#define PSCI_VERSION    0x84000000u
#define PSCI_SYSTEM_OFF 0x84000008u
#define PSCI_CPU_ON_64  0xc4000003u

static int use_smc = -1;

int psci_init(const struct fdt *f) {
    int node = fdt_find_path(f, "/psci");
    uint32_t len;
    const char *m = node >= 0 ? fdt_prop(f, node, "method", &len) : 0;
    if (!m || len != 4) return -1;
    if (!strcmp(m, "smc")) use_smc = 1;
    else if (!strcmp(m, "hvc")) use_smc = 0;
    else return -1;
    return 0;
}

const char *psci_method(void) { return use_smc == 1 ? "smc" : use_smc == 0 ? "hvc" : "none"; }

static uint64_t psci_call(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    if (use_smc)
        __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7",
                         "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    else
        __asm__ volatile("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7",
                         "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    return x0;
}

int psci_cpu_on(uint64_t mpidr, uint64_t entry_phys, uint64_t context) {
    if (use_smc < 0) return -1;
    return (int)(int64_t)psci_call(PSCI_CPU_ON_64, mpidr, entry_phys, context);
}

uint32_t psci_version(void) { return use_smc < 0 ? 0 : (uint32_t)psci_call(PSCI_VERSION, 0, 0, 0); }

void psci_system_off(void) {
    if (use_smc < 0) panic("no PSCI in the device tree, can't power off");
    psci_call(PSCI_SYSTEM_OFF, 0, 0, 0);
    panic("PSCI SYSTEM_OFF returned");
}
