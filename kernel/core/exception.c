/* Report an exception taken through el1_vectors and stop. K2 replaces this
 * with real handling (decoding ESR, user faults, interrupts). */
#include "kernel.h"

static const char *const kinds[] = { "sync", "irq", "fiq", "serror" };
static const char *const sources[] = { "EL1t", "EL1h", "EL0 (AArch64)", "EL0 (AArch32)" };

void exception_report(uint64_t vector, uint64_t esr, uint64_t elr, uint64_t far, uint64_t spsr) {
    panic("\nC2O EXCEPTION: %s from %s\n  ESR 0x%016lx ELR %p FAR %p SPSR 0x%lx",
          kinds[vector & 3], sources[(vector >> 2) & 3], (unsigned long)esr, (void *)elr,
          (void *)far, (unsigned long)spsr);
}
