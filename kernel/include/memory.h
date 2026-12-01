/* Boot-time memory setup (kernel/mm/memory.c). */
#ifndef C2O_MEMORY_H
#define C2O_MEMORY_H
#include "fdt.h"
int memory_init(const struct fdt *f, const void *dtb, uint32_t dtb_size);
int memory_selftest(void);
/* The RAM ranges found at boot (physical). */
struct mem_range;
int memory_ram_ranges(const struct mem_range **out);
/* /reserved-memory regions marked no-map: kept out of the linear map. */
int memory_nomap_ranges(const struct mem_range **out);
/* After vm_init: hand RAM above the boot tables to the allocator. */
void memory_finish(void);
#endif
