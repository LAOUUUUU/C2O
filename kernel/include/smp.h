/* Starting the other CPUs (PSCI CPU_ON). */
#ifndef C2O_SMP_H
#define C2O_SMP_H
#include "fdt.h"
/* After sched_init: start every enabled CPU in the device tree (up to
 * MAX_CPUS); returns how many CPUs are online, the boot CPU included. */
int smp_start(const struct fdt *f);
#endif
