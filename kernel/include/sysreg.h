/* System register access. */
#ifndef C2O_SYSREG_H
#define C2O_SYSREG_H
#include <stdint.h>

#define read_sysreg(r) ({ uint64_t v_; __asm__ volatile("mrs %0, " #r : "=r"(v_)); v_; })
#define write_sysreg(r, v) __asm__ volatile("msr " #r ", %0" : : "r"((uint64_t)(v)))
#define isb() __asm__ volatile("isb" : : : "memory")

static inline void irq_enable_local(void) { __asm__ volatile("msr daifclr, #2" : : : "memory"); }
static inline void irq_disable_local(void) { __asm__ volatile("msr daifset, #2" : : : "memory"); }
static inline void wfi(void) { __asm__ volatile("wfi" : : : "memory"); }
#endif
