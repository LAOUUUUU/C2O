/* heap.h: size classes over one block of memory. Our own code. */
#include "heap.h"

/* In front of every block: its class, then (while it is free) the next free
 * one. 16 bytes, so what follows stays aligned. */
struct head { uint64_t class; void *next; };

void heap_init(struct heap *h, void *mem, size_t size) {
    *h = (struct heap){ .base = mem, .size = size };
}

void *heap_alloc(size_t n, void *heap) {
    struct heap *h = heap;
    if (n > h->size) return 0;                  /* also keeps the sums below from wrapping */
    unsigned c = 5;                             /* 32 bytes and up, the head included */
    while (((size_t)1 << c) < n + sizeof(struct head)) c++;
    if (c >= HEAP_CLASSES) return 0;
    struct head *b = h->free[c];
    if (b) {
        h->free[c] = b->next;
    } else {
        size_t sz = (size_t)1 << c;
        if (sz > h->size - h->used) return 0;
        b = (struct head *)(void *)(h->base + h->used);
        h->used += sz;
    }
    b->class = c;
    return b + 1;
}

void heap_free(void *p, void *heap) {
    struct heap *h = heap;
    if (!p) return;
    struct head *b = (struct head *)p - 1;
    b->next = h->free[b->class];
    h->free[b->class] = b;
}
