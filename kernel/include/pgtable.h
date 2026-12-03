/* AArch64 stage 1 translation tables: 4 KiB granule, 48-bit addresses,
 * four levels. Builds and reads tables; switching them is vm.c's job. */
#ifndef C2O_PGTABLE_H
#define C2O_PGTABLE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Mapping flags */
#define PT_R      (1u << 0)   /* always set for a mapping */
#define PT_W      (1u << 1)
#define PT_X      (1u << 2)   /* kernel-executable; never with PT_W */
#define PT_DEVICE (1u << 3)   /* Device-nGnRE, never executable */
#define PT_BLOCKS (1u << 4)   /* map: may use 2 MiB blocks; translate: was a block */
#define PT_U      (1u << 5)   /* a user (EL0) page: not global (ASID-tagged), never
                               * kernel-executable; PT_X then means EL0-executable */
#define PT_UNONE  (1u << 6)   /* K8: a user-space page EL0 may not touch at all
                               * (PROT_NONE): ASID-tagged, read-only to the
                               * kernel, never executable; translate reports it
                               * as PT_R | PT_UNONE (no PT_U) */

struct pgtable {
    uint64_t root;                  /* physical address of the level 0 table */
    uint64_t (*alloc)(void);        /* one zeroable 4 KiB page, physical; 0 = none */
    uint64_t va_offset;             /* tables are touched at pa + va_offset */
};

int pt_init(struct pgtable *pt, uint64_t (*alloc)(void), uint64_t va_offset);
/* Map [va, va+size) to [pa, pa+size). All page-aligned, size > 0. An
 * identical existing mapping is fine; anything else already there fails.
 * Returns 0 or -1 (bad arguments, W+X, conflict, out of table memory). */
int pt_map(struct pgtable *pt, uint64_t va, uint64_t pa, uint64_t size, unsigned flags);
/* Remove the 4 KiB page mappings in [va, va+size). Every page in the range
 * must be mapped as a page (not inside a block), or nothing is changed and
 * -1 returned. Tables are kept. The caller does the TLB maintenance. */
int pt_unmap(struct pgtable *pt, uint64_t va, uint64_t size);
/* K8: make the level 1-3 tables for [va, va+size) now (page-aligned), so
 * later maps there allocate nothing. 0 or -1 (out of memory, a block in
 * the way). */
int pt_prealloc(struct pgtable *pt, uint64_t va, uint64_t size);
/* K8: the first address in [va, end) mapped as a 4 KiB page, or end;
 * absent tables are skipped whole, so a huge sparse range costs little. */
uint64_t pt_next_page(const struct pgtable *pt, uint64_t va, uint64_t end);
/* Free every table, and with free_leaves also every page mapped as a 4 KiB
 * page (a user address space owns its pages), through free_page(pa). The
 * pgtable is unusable afterwards. The caller does the TLB maintenance. */
void pt_free(struct pgtable *pt, void (*free_page)(uint64_t pa), int free_leaves);
/* 0 and the physical address and flags if va is mapped, else -1. */
int pt_translate(const struct pgtable *pt, uint64_t va, uint64_t *pa, uint64_t *flags);
/* The raw leaf descriptor for va and its level (for tests and debugging). */
int pt_descriptor(const struct pgtable *pt, uint64_t va, uint64_t *desc, int *level);

#ifdef __cplusplus
}
#endif
#endif
