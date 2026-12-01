/* Boot-time memory setup (kernel/mm/memory.c). */
#ifndef C2O_MEMORY_H
#define C2O_MEMORY_H
#include "fdt.h"
int memory_init(const struct fdt *f, const void *dtb, uint32_t dtb_size);
int memory_selftest(void);
#endif
