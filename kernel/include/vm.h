/* Kernel address space. Physical RAM appears at KERNEL_VBASE + pa (the
 * linear map, which also holds the kernel image); devices at
 * DEVICE_VBASE + pa. Low addresses (TTBR0) are left for user space and
 * fault in the kernel: address 0 is never mapped. */
#ifndef C2O_VM_H
#define C2O_VM_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define KERNEL_VBASE 0xffff000000000000ull
#define DEVICE_VBASE 0xffff800000000000ull
#define EARLY_DEVICE_LIMIT 0x40000000ull   /* boot tables map devices below 1 GiB */
/* Thread stack slots (32 KiB each: unmapped 16 KiB guard, 16 KiB stack),
 * above the part of the linear map any real RAM can reach (112 TiB). */
#define STACK_VBASE 0xffff700000000000ull
#define STACK_SLOTS 1024

static inline uint64_t phys_to_virt(uint64_t pa) { return pa + KERNEL_VBASE; }
static inline uint64_t virt_to_phys(uint64_t va) { return va - KERNEL_VBASE; }

/* Map device registers; returns their virtual address, or 0. Works before
 * vm_init (from the boot tables) and after (on demand). */
uintptr_t ioremap(uint64_t pa, uint64_t size);

/* A thread stack: maps a fresh 16 KiB stack in a free slot and returns
 * its top (16-byte aligned), or 0; *slot names it for vm_stack_free. */
uintptr_t vm_stack_alloc(int *slot);
/* Unmap it (TLB invalidated on every CPU) and give the pages back. */
void vm_stack_free(int slot);

/* Build the final kernel tables (W^X sections, linear map of all RAM, the
 * devices mapped so far, an unmapped guard page under the boot stack),
 * switch to them and stop low-address translation. */
int vm_init(void);

#ifdef __cplusplus
}
#endif
#endif
