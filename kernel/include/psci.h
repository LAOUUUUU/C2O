/* PSCI (Arm DEN 0022): power control through firmware or the hypervisor. */
#ifndef C2O_PSCI_H
#define C2O_PSCI_H
#include "fdt.h"
int psci_init(const struct fdt *f);   /* 0 if a usable /psci node exists */
const char *psci_method(void);        /* "hvc" or "smc" */
uint32_t psci_version(void);          /* major << 16 | minor */
__attribute__((noreturn)) void psci_system_off(void);
/* CPU_ON: start the CPU with this MPIDR at entry_phys with x0 = context.
 * 0 on success, else the PSCI error (-2 invalid, -4 already on, ...). */
int psci_cpu_on(uint64_t mpidr, uint64_t entry_phys, uint64_t context);
#endif
