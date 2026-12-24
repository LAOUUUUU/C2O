/* The kernel heap (K6): small objects in size classes of 16-2048 bytes
 * carved from 4 KiB pages, bigger ones as whole page blocks. Memory comes
 * back zeroed and 16-byte aligned. A page whose objects are all freed goes
 * straight back to the page allocator, so "every page comes back" checks
 * hold. Any CPU may call it (a spinlock, interrupts masked); never from
 * code that holds the page allocator's lock. */
#ifndef C2O_KMALLOC_H
#define C2O_KMALLOC_H
#include <stddef.h>
#include <stdint.h>

void *kmalloc(size_t n);     /* 0 if n is 0, too big, or memory is out */
void kfree(void *p);         /* 0 is fine; anything not from kmalloc panics */
size_t kmalloc_max(void);    /* the biggest size kmalloc gives out */
/* K10: the bytes a kmalloc(n) really takes (its size class, or its
 * power-of-two page block with the header), for callers with quotas. */
size_t kmalloc_footprint(size_t n);
/* N1: the same with what the pages can't use: a small object's share of its
 * page. Only one object of the 2048 class fits a page, so it costs all of
 * it. For limits meant to bound pages. Pages that hold few objects because
 * others were freed are still not in it. */
size_t kmalloc_share(size_t n);
#endif
