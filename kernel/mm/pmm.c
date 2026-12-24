/* Buddy page allocator. Our own code; the buddy system itself is the
 * textbook one (Knuth, TAOCP vol. 1, 2.5). See pmm.h. */
#include "pmm.h"

#ifdef C2O_KERNEL
/* In the kernel every entry point after init takes the allocator lock
 * (interrupts masked); the host tests run single-threaded without it. */
#include "spinlock.h"
static struct spinlock pmm_lock = SPINLOCK_INIT("pmm", LOCK_RANK_PMM);
#define LOCKED(expr) do { uint64_t f_ = spin_lock_irqsave(&pmm_lock); expr; \
                          spin_unlock_irqrestore(&pmm_lock, f_); } while (0)
#else
#define LOCKED(expr) do { expr; } while (0)
#endif

#define META_TAIL     0x00   /* inside a block, not its head */
#define META_ALLOC    0x40   /* | order: head of an allocated block */
#define META_FREE     0x80   /* | order: head of a free block */
#define META_UNUSABLE 0xff   /* not RAM, reserved, or metadata */
#define META_HELD     0xfe   /* usable, but held back until pmm_release_held */
#define BLOCK_PAGES_MAX (1ull << PMM_MAX_ORDER)

struct node { struct node *next, *prev; };   /* lives in the free page */

static uint8_t *meta;
static uint64_t lo, npages, meta_bytes, free_pages, usable_pages, ram_pages, va_off, held;
static struct node *lists[PMM_MAX_ORDER + 1];

static inline struct node *node_at(uint64_t page) {
    return (struct node *)(uintptr_t)(lo + page * PAGE_SIZE + va_off);
}

static void list_push(unsigned k, uint64_t page) {
    struct node *n = node_at(page);
    n->prev = 0;
    n->next = lists[k];
    if (lists[k]) lists[k]->prev = n;
    lists[k] = n;
    meta[page] = (uint8_t)(META_FREE | k);
}

static void list_remove(unsigned k, uint64_t page) {
    struct node *n = node_at(page);
    if (n->prev) n->prev->next = n->next;
    else lists[k] = n->next;
    if (n->next) n->next->prev = n->prev;
}

/* Return a block to the free lists, merging with free buddies. */
static void free_block(uint64_t page, unsigned k) {
    free_pages += 1ull << k;
    while (k < PMM_MAX_ORDER) {
        uint64_t buddy = page ^ (1ull << k);
        if (buddy >= npages || meta[buddy] != (META_FREE | k)) break;
        list_remove(k, buddy);
        meta[buddy] = META_TAIL;
        meta[page] = META_TAIL;
        if (buddy < page) page = buddy;
        k++;
    }
    list_push(k, page);
}

/* Range ends saturate at the top of the address space instead of wrapping. */
static uint64_t end_of(uint64_t base, uint64_t size) {
    return size > ~0ull - base ? ~0ull : base + size;
}
static uint64_t page_up(uint64_t a) {
    return a > ~0ull - (PAGE_SIZE - 1) ? ~0ull & ~(PAGE_SIZE - 1) : (a + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}
static uint64_t page_down(uint64_t a) { return a & ~(PAGE_SIZE - 1); }

static int is_ram(uint64_t addr, const struct mem_range *ram, int nram) {
    for (int i = 0; i < nram; i++)
        if (addr >= page_up(ram[i].base) && addr + PAGE_SIZE <= page_down(end_of(ram[i].base, ram[i].size)))
            return 1;
    return 0;
}

static int is_free_ram(uint64_t addr, const struct mem_range *ram, int nram,
                       const struct mem_range *res, int nres) {
    /* Page 0 is never handed out: address 0 means "none" in this API and
     * ends the free lists. */
    if (addr == 0 || !is_ram(addr, ram, nram)) return 0;
    for (int i = 0; i < nres; i++)
        if (addr < end_of(res[i].base, res[i].size) && res[i].base < addr + PAGE_SIZE) return 0;
    return 1;
}

int pmm_init(const struct mem_range *ram, int nram, const struct mem_range *res, int nres,
             uint64_t va_offset, uint64_t usable_below) {
    va_off = va_offset;
    held = 0;
    for (unsigned k = 0; k <= PMM_MAX_ORDER; k++) lists[k] = 0;
    free_pages = usable_pages = ram_pages = 0;
    meta = 0;

    uint64_t first = ~0ull, last = 0;
    for (int i = 0; i < nram; i++) {
        uint64_t b = page_up(ram[i].base), e = page_down(end_of(ram[i].base, ram[i].size));
        if (b >= e) continue;
        if (b < first) first = b;
        if (e > last) last = e;
    }
    if (first >= last) return -1;
    /* Page numbers count from a 4 MiB boundary, so buddies line up. */
    lo = first & ~(BLOCK_PAGES_MAX * PAGE_SIZE - 1);
    npages = (last - lo) / PAGE_SIZE;
    meta_bytes = page_up(npages);

    /* Metadata goes in the first run of free pages big enough for it. */
    uint64_t run = 0, at = 0;
    for (uint64_t a = lo; a < last && run * PAGE_SIZE < meta_bytes; a += PAGE_SIZE) {
        if (is_free_ram(a, ram, nram, res, nres) && a < usable_below && usable_below - a >= PAGE_SIZE) {
            if (!run) at = a;
            run++;
        } else {
            run = 0;
        }
    }
    if (run * PAGE_SIZE < meta_bytes) return -1;
    meta = (uint8_t *)(uintptr_t)(at + va_off);

    for (uint64_t p = 0; p < npages; p++) meta[p] = META_UNUSABLE;
    for (uint64_t p = 0; p < npages; p++) {
        uint64_t a = lo + p * PAGE_SIZE;
        if (is_ram(a, ram, nram)) ram_pages++;
        if (a >= at && a < at + meta_bytes) continue;   /* the metadata itself */
        if (!is_free_ram(a, ram, nram, res, nres)) continue;
        if (a >= usable_below || usable_below - a < PAGE_SIZE) {
            meta[p] = META_HELD;
            held++;
            continue;
        }
        meta[p] = META_ALLOC;   /* as if allocated, then freed */
        usable_pages++;
        free_block(p, 0);
    }
    if (!usable_pages && !held) {
        meta = 0;
        return -1;
    }
    return 0;
}

static uint64_t pmm_unlocked_alloc(unsigned order) {
    if (order > PMM_MAX_ORDER || !meta) return 0;
    unsigned k = order;
    while (k <= PMM_MAX_ORDER && !lists[k]) k++;
    if (k > PMM_MAX_ORDER) return 0;
    uint64_t page = ((uint64_t)(uintptr_t)lists[k] - va_off - lo) / PAGE_SIZE;
    /* A free list damaged by a stray write must not hand out a bad block. */
    if (page >= npages || meta[page] != (META_FREE | k)) return 0;
    list_remove(k, page);
    meta[page] = META_TAIL;
    while (k > order) {           /* split, keeping the lower half */
        k--;
        list_push(k, page + (1ull << k));
    }
    meta[page] = (uint8_t)(META_ALLOC | order);
    free_pages -= 1ull << order;
    return lo + page * PAGE_SIZE;
}

static int pmm_unlocked_free(uint64_t addr, unsigned order) {
    if (!meta || order > PMM_MAX_ORDER || addr < lo || (addr & (PAGE_SIZE - 1))) return -1;
    uint64_t page = (addr - lo) / PAGE_SIZE;
    if (page >= npages || meta[page] != (META_ALLOC | order)) return -1;
    if (page & ((1ull << order) - 1)) return -1;
    meta[page] = META_TAIL;
    free_block(page, order);
    return 0;
}

static uint64_t pmm_unlocked_release_held(void) {
    uint64_t added = 0;
    for (uint64_t p = 0; held && p < npages; p++) {
        if (meta[p] != META_HELD) continue;
        meta[p] = META_ALLOC;
        usable_pages++;
        free_block(p, 0);
        held--;
        added++;
    }
    return added;
}

static uint64_t pmm_unlocked_give(uint64_t base, uint64_t size) {
    if (!meta || !size || (base | size) % PAGE_SIZE || base < lo) return 0;
    uint64_t page = (base - lo) / PAGE_SIZE, n = size / PAGE_SIZE;
    if (page >= npages || n > npages - page) return 0;
    uint64_t table = ((uint64_t)(uintptr_t)meta - va_off - lo) / PAGE_SIZE;
    if (page < table + meta_bytes / PAGE_SIZE && table < page + n) return 0;
    for (uint64_t p = page; p < page + n; p++)
        if (meta[p] != META_UNUSABLE) return 0;
    for (uint64_t p = page; p < page + n; p++) {
        meta[p] = META_ALLOC;
        usable_pages++;
        free_block(p, 0);
    }
    return n;
}

uint64_t pmm_free_pages(void) { return __atomic_load_n(&free_pages, __ATOMIC_RELAXED); }
uint64_t pmm_total_pages(void) { return ram_pages; }
uint64_t pmm_meta_bytes(void) { return meta_bytes; }
void *pmm_va(uint64_t pa) { return (void *)(uintptr_t)(pa + va_off); }
uint64_t pmm_pa(const void *va) { return (uint64_t)(uintptr_t)va - va_off; }

uint64_t pmm_alloc(unsigned order) {
    uint64_t r;
    LOCKED(r = pmm_unlocked_alloc(order));
    return r;
}

int pmm_free(uint64_t addr, unsigned order) {
    int r;
    LOCKED(r = pmm_unlocked_free(addr, order));
    return r;
}

uint64_t pmm_give(uint64_t base, uint64_t size) {
    uint64_t r;
    LOCKED(r = pmm_unlocked_give(base, size));
    return r;
}

uint64_t pmm_release_held(void) {
    uint64_t r;
    LOCKED(r = pmm_unlocked_release_held());
    return r;
}
