/* Device register access. Plain LDR/STR in inline asm on purpose: Apple's
 * hypervisor (HVF) can only emulate simple loads and stores, so the compiler
 * must never turn these into LDP/STP or indexed forms. */
#ifndef C2O_MMIO_H
#define C2O_MMIO_H
#include <stdint.h>

static inline uint32_t mmio_read32(uintptr_t addr) {
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    return v;
}

static inline void mmio_write32(uintptr_t addr, uint32_t v) {
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
}
static inline uint64_t mmio_read64(uintptr_t addr) {
    uint64_t v;
    __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    return v;
}

static inline void mmio_write64(uintptr_t addr, uint64_t v) {
    __asm__ volatile("str %0, [%1]" : : "r"(v), "r"(addr) : "memory");
}
#endif
