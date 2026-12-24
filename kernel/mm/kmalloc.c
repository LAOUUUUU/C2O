/* The kernel heap (kmalloc.h). Our own code: a size-class ("slab") heap,
 * the textbook design.
 *
 * Every page the heap owns starts with a header. A small-object page holds
 * objects of one class after the header and keeps its own free list; pages
 * with room are on their class's list. A large block (2^order pages) holds
 * one object after the header. kfree finds the header by rounding the
 * pointer down to its page: for a large block the pointer is always in the
 * first page. */
#include "kmalloc.h"
#include "pmm.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "spinlock.h"
static struct spinlock heap_lock = SPINLOCK_INIT("kmalloc", LOCK_RANK_KMALLOC);
#define LOCK()   uint64_t f_ = spin_lock_irqsave(&heap_lock)
#define UNLOCK() spin_unlock_irqrestore(&heap_lock, f_)
#else
#include <string.h>
void panic(const char *fmt, ...);
#define LOCK()   do {} while (0)
#define UNLOCK() do {} while (0)
#endif

#define PAGE 4096u
#define HDR 32u                         /* header bytes, a multiple of 16 */
#define MAGIC_SMALL 0x6b736d6cu         /* "kslm" */
#define MAGIC_LARGE 0x6b6c7267u         /* "klrg" */
#define POISON 0xdeadf4eedeadf4eeull    /* second word of a free object */
#define NCLASS 8                        /* 16, 32, ... 2048 */

struct page_hdr {
    uint64_t pad;                       /* the page allocator's free-list node lands here */
    uint32_t magic;
    uint16_t cls;                       /* small: class index; large: order */
    uint16_t inuse;
    struct page_hdr *next;              /* class list (small pages with room) */
    void *free;                         /* small: first free object */
};
_Static_assert(sizeof(struct page_hdr) <= HDR, "header too big");

struct free_obj { struct free_obj *next; uint64_t poison; };

static struct page_hdr *partial[NCLASS];

static uint32_t class_size(unsigned c) { return 16u << c; }
static unsigned per_page(unsigned c) { return (PAGE - HDR) / class_size(c); }

size_t kmalloc_max(void) { return ((size_t)PAGE << PMM_MAX_ORDER) - HDR; }

static void unlink_partial(struct page_hdr *h) {
    for (struct page_hdr **pp = &partial[h->cls]; *pp; pp = &(*pp)->next)
        if (*pp == h) { *pp = h->next; return; }
}

static void *alloc_large(size_t n) {
    unsigned order = 0;
    while (((size_t)PAGE << order) < n + HDR) order++;
    uint64_t pa = pmm_alloc(order);
    if (!pa) return 0;
    struct page_hdr *h = pmm_va(pa);
    memset(h, 0, (size_t)PAGE << order);
    h->magic = MAGIC_LARGE;
    h->cls = (uint16_t)order;
    return (uint8_t *)h + HDR;
}

static void *alloc_small(unsigned c) {
    struct page_hdr *h = partial[c];
    if (!h) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) return 0;
        h = pmm_va(pa);
        memset(h, 0, HDR);
        h->magic = MAGIC_SMALL;
        h->cls = (uint16_t)c;
        uint8_t *base = (uint8_t *)h + HDR;
        for (int i = (int)per_page(c) - 1; i >= 0; i--) {
            struct free_obj *o = (struct free_obj *)(base + (size_t)i * class_size(c));
            o->next = h->free;
            o->poison = POISON;
            h->free = o;
        }
        h->next = partial[c];
        partial[c] = h;
    }
    struct free_obj *o = h->free;
    h->free = o->next;
    h->inuse++;
    if (!h->free) partial[c] = h->next;     /* full: off the list (it was the head) */
    memset(o, 0, class_size(c));
    return o;
}

size_t kmalloc_footprint(size_t n) {
    if (!n || n > kmalloc_max()) return 0;
    if (n > class_size(NCLASS - 1)) {
        size_t b = PAGE;
        while (b < n + HDR) b <<= 1;
        return b;
    }
    unsigned c = 0;
    while (class_size(c) < n) c++;
    return class_size(c);
}

size_t kmalloc_share(size_t n) {
    size_t b = kmalloc_footprint(n);
    if (!b || b >= PAGE) return b;
    size_t per = (PAGE - HDR) / b;
    return (PAGE + per - 1) / per;
}

void *kmalloc(size_t n) {
    if (!n || n > kmalloc_max()) return 0;
    void *p;
    if (n > class_size(NCLASS - 1)) {
        p = alloc_large(n);                 /* pmm has its own lock */
        return p;
    }
    unsigned c = 0;
    while (class_size(c) < n) c++;
    LOCK();
    p = alloc_small(c);
    UNLOCK();
    return p;
}

void kfree(void *p) {
    if (!p) return;
    struct page_hdr *h = (struct page_hdr *)((uintptr_t)p & ~(uintptr_t)(PAGE - 1));
    if (h->magic == MAGIC_LARGE) {
        if ((uint8_t *)p != (uint8_t *)h + HDR) panic("kfree: %p is inside a block", p);
        unsigned order = h->cls;
        h->magic = 0;
        if (pmm_free(pmm_pa(h), order)) panic("kfree: block %p isn't allocated", p);
        return;
    }
    if (h->magic != MAGIC_SMALL || h->cls >= NCLASS) panic("kfree: %p isn't from kmalloc", p);
    uint32_t size = class_size(h->cls);
    uintptr_t off = (uintptr_t)p - (uintptr_t)h;
    if (off < HDR || (off - HDR) % size || (off - HDR) / size >= per_page(h->cls))
        panic("kfree: %p isn't the start of an object", p);
    LOCK();
    struct free_obj *o = p;
    if (o->poison == POISON)
        for (struct free_obj *q = h->free; q; q = q->next)
            if (q == o) { UNLOCK(); panic("kfree: %p freed twice", p); }
    if (!h->inuse) { UNLOCK(); panic("kfree: %p freed twice", p); }
    int was_full = !h->free;
    o->next = h->free;
    o->poison = POISON;
    h->free = o;
    h->inuse--;
    if (!h->inuse) {
        if (!was_full) unlink_partial(h);
        h->magic = 0;                       /* a later kfree of a stale pointer panics */
        if (pmm_free(pmm_pa(h), 0)) { UNLOCK(); panic("kfree: heap page %p lost", (void *)h); }
    } else if (was_full) {
        h->next = partial[h->cls];
        partial[h->cls] = h;
    }
    UNLOCK();
}
