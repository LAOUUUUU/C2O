/* A process's user address space (K8): its TTBR0 page tables plus a
 * sorted list of regions saying what each part of the low half is for.
 * Every user mapping goes through here, and W+X is refused here (and again
 * by pt_map underneath): the one place user W^X is enforced.
 *
 * Region kinds:
 *   UVM_ANON      memory of its own; a page appears, zeroed, on first touch
 *                 (demand-zero) or when the kernel writes it
 *   UVM_FILE      a private copy of a file's bytes; a page is read from the
 *                 file on first touch (bytes past the file part read as 0);
 *                 writes never reach the file
 *   UVM_RESERVED  nothing mapped; a later map may take the range
 *   UVM_GUARD     nothing mapped, and nothing may ever be (null guard,
 *                 Mach-O __PAGEZERO, the gap under a stack)
 *   UVM_SHM       K11a: pages of a shared-memory object (shm.h), from the
 *                 object offset foff; the pages are the object's, so
 *                 unmapping one never frees it. Never executable (maxprot
 *                 has no X), never guard pages, never merged.
 * A committed region (ANON or FILE) may carry UVM_F_GUARDPG: the first touch
 * of each of its pages clears that page's guard and counts a guard hit
 * (Windows PAGE_GUARD); if a one-page guard sits right on top of a reserved
 * range, the guard moves down a page (Windows stack growth).
 *
 * Once a space is live (uvm_set_asid), every page it unmaps or re-protects
 * is invalidated in every CPU's TLB (TLBI VALE1IS with its ASID), and a
 * page that becomes executable is cleaned to the point of unification and
 * the instruction caches invalidated first.
 *
 * Locking: the space belongs to one process; its threads use it under
 * p->vm_lock (K9), its builder before it runs and its reaper after it
 * ends. Shared objects' page arrays never change, so faults on UVM_SHM
 * regions take no other lock. */
#ifndef C2O_UVM_H
#define C2O_UVM_H
#include <stdint.h>
#include "c2o_abi.h"
#include "pgtable.h"

#define UVM_ANON     1
#define UVM_RESERVED 2
#define UVM_GUARD    3
#define UVM_FILE     4
#define UVM_SHM      5           /* K11a */

#define UVM_F_GUARDPG 1          /* region flag: one-shot guard pages */

#define UVM_MAX_REGIONS 4096

/* uvm_fault access kinds */
#define UVM_READ   1
#define UVM_WRITE  2
#define UVM_EXEC   4
#define UVM_KERNEL 8             /* the kernel fills the page: no protection check */

struct uvm_region {
    uint64_t start, end;         /* page-aligned, start < end */
    uint8_t kind;                /* UVM_* */
    uint8_t prot;                /* SEG_R/W/X (binfmt.h); 0 = no access */
    uint8_t maxprot;             /* the most protect may grant */
    uint8_t flags;               /* UVM_F_* */
    uint32_t pad;
    void *file;                  /* UVM_FILE: a reference (uvm_file_ops); UVM_SHM: a struct shm reference */
    uint64_t foff;               /* the file (or object) offset of start */
    uint64_t fend;               /* file bytes stop at this address; zeros after it */
};

struct uvm {
    struct pgtable pt;           /* first: uaccess hands the tables back as the space */
    struct uvm_region *r;        /* sorted by start, never overlapping */
    int n, cap;
    uint16_t asid;               /* 0 until live: then unmaps invalidate the TLBs */
    uint64_t pages;              /* its own pages mapped through this space */
    uint64_t shm_pages;          /* K11a: shared-object pages present in its tables */
    uint64_t shm_bytes;          /* K11a: bytes of UVM_SHM regions */
    uint64_t guard_hits;         /* one-shot guard pages touched */
    uint64_t top;                /* K10: kernel-picked places start below this (random per
                                    space; 0 = USER_IMAGE_TOP) */
};
/* K10: where a kernel-picked range is searched from (below top), and how
 * far down a random top may lie: 2^16 steps of 64 KiB (4 GiB). */
#define UVM_TOP_STEPS 0x10000ull
#define UVM_TOP_STEP  0x10000ull
static inline uint64_t uvm_top(const struct uvm *vm) { return vm->top ? vm->top : USER_IMAGE_TOP; }

/* Files for UVM_FILE regions (kernel: the VFS; host tests: a fake). read
 * returns bytes read (0 at the end) or a negative error. */
struct uvm_file_ops {
    long (*read)(void *file, uint64_t off, void *buf, uint64_t n);
    void (*get)(void *file);
    void (*put)(void *file);
};
void uvm_set_file_ops(const struct uvm_file_ops *ops);

/* Empty space: new tables (va_offset as for pt_init). 0 or -1. */
int uvm_init(struct uvm *vm, uint64_t va_offset);
/* The space is live under asid: from now on unmaps and protection changes
 * invalidate the TLBs. */
void uvm_set_asid(struct uvm *vm, uint16_t asid);
/* Give back every page, table, file reference and the list. The caller has
 * done the TLB maintenance (nothing may walk the tables any more). */
void uvm_destroy(struct uvm *vm);

/* 1 if [start, end) lies in [lo, hi) and overlaps no region. */
int uvm_is_free(const struct uvm *vm, uint64_t start, uint64_t end, uint64_t lo, uint64_t hi);
/* The highest free, align-aligned start for size bytes with the whole
 * range in [lo, hi): 0 and *va, or -1. */
int uvm_find_free(const struct uvm *vm, uint64_t size, uint64_t align, uint64_t lo, uint64_t hi, uint64_t *va);
/* The region holding va, or 0. */
const struct uvm_region *uvm_find(const struct uvm *vm, uint64_t va);

/* A UVM_ANON region at [va, va+size) with prot (0 = no access; SEG_R
 * implied otherwise), pages on first touch. 0, or -1 (not free, not
 * page-aligned, W+X, prot beyond maxprot, out of the user range, the list
 * full: then nothing is left behind). maxprot 0 means R|W|X. */
int uvm_map_anon(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot);
/* A UVM_FILE region: the file's bytes from foff, fsize of them (the rest
 * of the region reads as zeros). Takes its own file reference. */
int uvm_map_file(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot, void *file,
                 uint64_t foff, uint64_t fsize);
/* K11a: a UVM_SHM region showing the object's pages from off (page-aligned,
 * [off, off+size) inside the object). prot R or R|W, never X; maxprot 0
 * means R|W, and X is never in it. Takes its own object reference. 0 or -1
 * (as uvm_map_anon, or a bad offset/size). */
struct shm;
int uvm_map_shm(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot, struct shm *o, uint64_t off);
/* A UVM_RESERVED or UVM_GUARD region (nothing mapped). 0 or -1. */
int uvm_reserve(struct uvm *vm, uint64_t va, uint64_t size, int kind);

/* Remove everything in [va, va+size): pages, regions (split at the edges),
 * file references. -1 (nothing changed) if the range is bad or touches a
 * UVM_GUARD region. Parts with no region are fine. */
int uvm_unmap(struct uvm *vm, uint64_t va, uint64_t size);
/* Change the protection of [va, va+size): every byte must lie in ANON,
 * FILE or SHM regions whose maxprot allows prot; never W+X. -1 and nothing changed
 * otherwise. Becoming executable cleans the pages and invalidates the
 * instruction caches first. */
int uvm_protect(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot);
/* Turn one-shot guard pages on in [va, va+size) (ANON and FILE regions only). */
int uvm_guard(struct uvm *vm, uint64_t va, uint64_t size);

/* A translation fault at va for access (UVM_*): map the page if its region
 * allows it (demand-zero, file read, guard hit). 0 if the access may now be
 * retried, -1 if it is a real fault (or out of memory). */
int uvm_fault(struct uvm *vm, uint64_t va, unsigned access);

/* Copy into or out of the space whatever the pages' EL0 permissions (the
 * kernel builds spaces through its own view of the pages; pages of ANON
 * and FILE regions appear as needed). 0, or -1 and nothing copied if any
 * byte lies outside such regions. */
int uvm_poke(struct uvm *vm, uint64_t va, const void *src, uint64_t len);
int uvm_peek(struct uvm *vm, uint64_t va, void *dst, uint64_t len);

/* 1 if va lies in an ANON or FILE region EL0 may execute. */
int uvm_executable(const struct uvm *vm, uint64_t va);
/* Clean every mapped executable page to the point of unification (through
 * the kernel's view); the caller then invalidates the instruction caches. */
void uvm_clean_exec(const struct uvm *vm);
#endif
