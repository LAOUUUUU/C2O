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
/* 8- and 16-bit device registers (virtio over PCI: 4.1.3.1 asks for
 * accesses as wide as the field). */
static inline uint8_t mmio_read8(uintptr_t addr) {
    uint32_t v;
    __asm__ volatile("ldrb %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    return (uint8_t)v;
}
static inline void mmio_write8(uintptr_t addr, uint8_t v) {
    __asm__ volatile("strb %w0, [%1]" : : "r"((uint32_t)v), "r"(addr) : "memory");
}
static inline uint16_t mmio_read16(uintptr_t addr) {
    uint32_t v;
    __asm__ volatile("ldrh %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    return (uint16_t)v;
}
static inline void mmio_write16(uintptr_t addr, uint16_t v) {
    __asm__ volatile("strh %w0, [%1]" : : "r"((uint32_t)v), "r"(addr) : "memory");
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
