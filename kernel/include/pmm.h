/* Physical page allocator: a buddy allocator over 4 KiB pages. Blocks are
 * 2^order pages (order 0-10, 4 KiB to 4 MiB), aligned to their size.
 * Metadata is one byte per page, carved from free RAM at init. RAM must be
 * directly addressable (identity-mapped, or the kernel's linear map once the
 * MMU is on) because free lists live inside the free pages.
 * Page 0 is never used (0 means "none").
 * In the kernel, alloc/free/release take a spinlock (interrupts masked),
 * so any CPU may call them, also from interrupt handlers. pmm_init runs
 * once, on the boot CPU, before anything else uses it.
 * Limit: metadata spans lowest to highest RAM address in one piece, so RAM
 * banks far apart waste metadata (init fails if it can't fit). */
#ifndef C2O_PMM_H
#define C2O_PMM_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PAGE_SIZE 4096ull
#define PMM_MAX_ORDER 10

struct mem_range { uint64_t base, size; };

/* RAM minus reserved ranges. Partial pages at range edges are dropped.
 * Addresses in and out are physical; the allocator touches a page at
 * physical address p through the pointer p + va_offset (the kernel's linear
 * map; 0 where memory is identity-mapped).
 * 0 on success, -1 if nothing is usable or there's no room for metadata. */
/* Pages at or above usable_below are held back (not yet reachable, e.g. not
 * in the boot page tables) until pmm_release_held(); pass ~0 for none.
 * The metadata always goes below it. */
int pmm_init(const struct mem_range *ram, int nram, const struct mem_range *res, int nres,
             uint64_t va_offset, uint64_t usable_below);
uint64_t pmm_release_held(void);               /* pages added */

uint64_t pmm_alloc(unsigned order);            /* address, or 0 if none */
int pmm_free(uint64_t addr, unsigned order);   /* 0, or -1 if not an allocated block */
/* Whole pages of RAM that were reserved at init and that the caller owns and
 * no longer needs (the unpacked initfs): they join the free pages. All or
 * nothing; returns the pages added, 0 for a bad range or one with pages the
 * allocator already has or uses for itself. */
uint64_t pmm_give(uint64_t base, uint64_t size);
uint64_t pmm_free_pages(void);
uint64_t pmm_total_pages(void);                /* RAM pages, reserved ones included */
uint64_t pmm_meta_bytes(void);
/* Where the allocator (and so everyone else) touches physical page pa,
 * and back: the linear map in the kernel, the arena on the host. */
void *pmm_va(uint64_t pa);
uint64_t pmm_pa(const void *va);

#ifdef __cplusplus
}
#endif
#endif
