/* A process's user address space (K8): its TTBR0 page tables plus a
 * sorted list of regions saying what each part of the low half is for.
 * Every user mapping goes through here, and W+X is refused here (and again
 * by pt_map underneath): the one place user W^X is enforced.
 *
 * Region kinds:
 *   UVM_ANON      pages of its own, mapped with prot (part a: all mapped
 *                 when the region is made)
 *   UVM_RESERVED  nothing mapped yet; may be committed later (part b)
 *   UVM_GUARD     nothing mapped, and nothing may ever be (null guard,
 *                 Mach-O __PAGEZERO, the gap under a stack)
 *
 * Locking: the space belongs to one process; its own thread (and before it
 * runs, its builder; after it ends, its reaper) is the only user. */
#ifndef C2O_UVM_H
#define C2O_UVM_H
#include <stdint.h>
#include "pgtable.h"

#define UVM_ANON     1
#define UVM_RESERVED 2
#define UVM_GUARD    3

#define UVM_MAX_REGIONS 4096

struct uvm_region {
    uint64_t start, end;         /* page-aligned, start < end */
    uint8_t kind;                /* UVM_* */
    uint8_t prot;                /* SEG_R/W/X (binfmt.h) */
    uint8_t maxprot;             /* the most mprotect may grant */
    uint8_t pad[5];
};

struct uvm {
    struct pgtable pt;
    struct uvm_region *r;        /* sorted by start, never overlapping */
    int n, cap;
    uint64_t pages;              /* pages mapped through this space */
};

/* Empty space: new tables (va_offset as for pt_init). 0 or -1. */
int uvm_init(struct uvm *vm, uint64_t va_offset);
/* Give back every page, table and the list. The caller has done the TLB
 * maintenance (nothing may walk the tables any more). */
void uvm_destroy(struct uvm *vm);

/* 1 if [start, end) lies in [lo, hi) and overlaps no region. */
int uvm_is_free(const struct uvm *vm, uint64_t start, uint64_t end, uint64_t lo, uint64_t hi);
/* The highest free, align-aligned start for size bytes with the whole
 * range in [lo, hi): 0 and *va, or -1. */
int uvm_find_free(const struct uvm *vm, uint64_t size, uint64_t align, uint64_t lo, uint64_t hi, uint64_t *va);
/* The region holding va, or 0. */
const struct uvm_region *uvm_find(const struct uvm *vm, uint64_t va);

/* A UVM_ANON region of fresh zeroed pages at [va, va+size), mapped for EL0
 * with prot (SEG_R implied). 0, or -1 (not free, not page-aligned, W+X,
 * prot beyond maxprot, out of the user range, out of memory: then nothing
 * is left behind). maxprot 0 means R|W|X. */
int uvm_map_anon(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot);
/* A UVM_RESERVED or UVM_GUARD region (nothing mapped). 0 or -1. */
int uvm_reserve(struct uvm *vm, uint64_t va, uint64_t size, int kind);

/* Copy into or out of mapped pages whatever their EL0 permissions (the
 * kernel builds spaces through its own view of the pages). 0, or -1 and
 * nothing copied if any byte isn't mapped. */
int uvm_poke(struct uvm *vm, uint64_t va, const void *src, uint64_t len);
int uvm_peek(const struct uvm *vm, uint64_t va, void *dst, uint64_t len);

/* 1 if va lies in a mapped, EL0-executable page. */
int uvm_executable(const struct uvm *vm, uint64_t va);
/* Clean every executable page to the point of unification (through the
 * kernel's view); the caller then invalidates the instruction caches. */
void uvm_clean_exec(const struct uvm *vm);
#endif
