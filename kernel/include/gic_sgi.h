/* ICC_SGI1R_EL1 values for software-generated interrupts (SGIs), from the
 * GICv3 spec (IHI 0069, ICC_SGI1R_EL1): TargetList 15:0 (one bit per Aff0),
 * Aff1 23:16, INTID 27:24, Aff2 39:32, IRM 40, RS 47:44, Aff3 55:48. */
#ifndef C2O_GIC_SGI_H
#define C2O_GIC_SGI_H
#include <stdint.h>

#define GIC_SGI_MAX 16

/* To the one CPU with this MPIDR; 0 if it can't be expressed with range
 * selector 0 (Aff0 >= 16) or intid isn't an SGI. */
static inline uint64_t gic_sgi1r_value(uint64_t mpidr, unsigned intid) {
    uint64_t aff0 = mpidr & 0xff, aff1 = (mpidr >> 8) & 0xff, aff2 = (mpidr >> 16) & 0xff,
             aff3 = (mpidr >> 32) & 0xff;
    if (aff0 >= 16 || intid >= GIC_SGI_MAX) return 0;
    return aff3 << 48 | aff2 << 32 | (uint64_t)intid << 24 | aff1 << 16 | (1ull << aff0);
}

/* To every CPU except this one (IRM = 1). */
static inline uint64_t gic_sgi1r_others(unsigned intid) {
    return 1ull << 40 | (uint64_t)(intid & 0xf) << 24;
}
#endif
