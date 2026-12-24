/* A small heap over one block of memory, for programs that draw: blocks in
 * sizes of powers of two, a list of free ones for each size. Freed memory is
 * kept for later blocks of the same size and never goes back. No system
 * calls; one thread. Its functions fit gfx_allocator:
 *     gfx_allocator al = { heap_alloc, heap_free, &heap };
 * Our own code. */
#ifndef C2O_HEAP_H
#define C2O_HEAP_H
#include <stddef.h>
#include <stdint.h>

#define HEAP_CLASSES 48

struct heap {
    uint8_t *base;
    size_t size, used;
    void *free[HEAP_CLASSES];
};

/* mem: 16-byte aligned. An anonymous mapping works well: the kernel fills in
 * its pages as they are first touched. */
void heap_init(struct heap *h, void *mem, size_t size);
/* 16-byte aligned, not cleared; NULL when it doesn't fit. */
void *heap_alloc(size_t n, void *heap);
void heap_free(void *p, void *heap);   /* NULL is fine */
#endif
