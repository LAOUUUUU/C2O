/* A process's user address space (uvm.h). Our own code, written from the
 * Arm ARM D8 (stage 1 descriptors, through pgtable.c; break-before-make
 * when a live page changes) and D7.5 (TLBI VALE1IS by ASID and address;
 * DC CVAU to the point of unification and IC IALLUIS before new code runs).
 * Pure apart from that maintenance, so the region rules are host-tested. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "kmalloc.h"
#include "pmm.h"
#include "shm.h"
#include "uvm.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "sysreg.h"
#else
#include <string.h>
#endif

#define PAGE 0x1000ull
#define RWX (SEG_R | SEG_W | SEG_X)

static const struct uvm_file_ops *fops;
void uvm_set_file_ops(const struct uvm_file_ops *ops) { fops = ops; }

static uint64_t alloc_page(void) { return pmm_alloc(0); }
static void free_page(uint64_t pa) { pmm_free(pa, 0); }
static int committed(const struct uvm_region *r) {
    return r->kind == UVM_ANON || r->kind == UVM_FILE || r->kind == UVM_SHM;
}

/* ---- cache and TLB maintenance (kernel only) ---- */

/* Drop va's translation under the space's ASID on every CPU (once live);
 * tlb_sync completes a batch. */
static void tlb_page(const struct uvm *vm, uint64_t va) {
#ifdef C2O_KERNEL
    if (!vm->asid) return;
    __asm__ volatile("dsb ishst\n tlbi vale1is, %0" : : "r"((uint64_t)vm->asid << 48 | (va >> 12 & 0xfffffffffffull))
                     : "memory");
#else
    (void)vm;
    (void)va;
#endif
}

static void tlb_sync(void) {
#ifdef C2O_KERNEL
    __asm__ volatile("dsb ish\n isb" : : : "memory");
#endif
}

/* A page about to become executable: its bytes to the point of
 * unification, through the kernel's view. */
static void clean_page(const struct uvm *vm, uint64_t pa) {
#ifdef C2O_KERNEL
    uint64_t line = 4ull << ((read_sysreg(ctr_el0) >> 16) & 0xf);   /* DminLine, in words */
    uint64_t k = pa + vm->pt.va_offset;
    for (uint64_t a = k; a < k + PAGE; a += line) __asm__ volatile("dc cvau, %0" : : "r"(a) : "memory");
    __asm__ volatile("dsb ish" : : : "memory");
#else
    (void)vm;
    (void)pa;
#endif
}

/* New descriptors visible to the table walkers. */
static void pte_sync(void) {
#ifdef C2O_KERNEL
    __asm__ volatile("dsb ishst" : : : "memory");
#endif
}

static void icache_all(void) {
#ifdef C2O_KERNEL
    __asm__ volatile("dsb ish\n ic ialluis\n dsb ish\n isb" : : : "memory");
#endif
}

/* ---- the region list ---- */

int uvm_init(struct uvm *vm, uint64_t va_offset) {
    memset(vm, 0, sizeof *vm);
    return pt_init(&vm->pt, alloc_page, va_offset);
}

void uvm_set_asid(struct uvm *vm, uint16_t asid) { vm->asid = asid; }

void uvm_destroy(struct uvm *vm) {
    /* Shared pages are the objects': out of the tables before pt_free
     * frees every leaf, and the references only after that. */
    for (int i = 0; i < vm->n; i++) {
        const struct uvm_region *r = &vm->r[i];
        if (r->kind != UVM_SHM || !vm->pt.root) continue;
        for (uint64_t a = pt_next_page(&vm->pt, r->start, r->end); a < r->end; a = pt_next_page(&vm->pt, a + PAGE, r->end))
            if (!pt_unmap(&vm->pt, a, PAGE)) vm->shm_pages--;
    }
    if (vm->pt.root) pt_free(&vm->pt, free_page, 1);
    for (int i = 0; i < vm->n; i++) {
        if (vm->r[i].kind == UVM_FILE && fops) fops->put(vm->r[i].file);
        if (vm->r[i].kind == UVM_SHM) shm_put(vm->r[i].file);
    }
    kfree(vm->r);
    memset(vm, 0, sizeof *vm);
}

/* The index of the first region ending after va (n if none). */
static int first_after(const struct uvm *vm, uint64_t va) {
    int lo = 0, hi = vm->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (vm->r[mid].end <= va) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int uvm_is_free(const struct uvm *vm, uint64_t start, uint64_t end, uint64_t lo, uint64_t hi) {
    if (start >= end || start < lo || end > hi) return 0;
    int i = first_after(vm, start);
    return i == vm->n || vm->r[i].start >= end;
}

const struct uvm_region *uvm_find(const struct uvm *vm, uint64_t va) {
    int i = first_after(vm, va);
    return i < vm->n && vm->r[i].start <= va ? &vm->r[i] : 0;
}

static struct uvm_region *find_rw(struct uvm *vm, uint64_t va) { return (struct uvm_region *)uvm_find(vm, va); }

/* A start for size bytes, aligned, inside [gap_lo, gap_hi): the highest. */
static int fit(uint64_t gap_lo, uint64_t gap_hi, uint64_t size, uint64_t align, uint64_t *va) {
    if (gap_hi < gap_lo || gap_hi - gap_lo < size) return 0;
    uint64_t at = (gap_hi - size) & ~(align - 1);
    if (at < gap_lo) return 0;
    *va = at;
    return 1;
}

int uvm_find_free(const struct uvm *vm, uint64_t size, uint64_t align, uint64_t lo, uint64_t hi, uint64_t *va) {
    if (!size || !align || (align & (align - 1)) || lo >= hi) return -1;
    uint64_t top = hi;
    for (int i = vm->n - 1; i >= 0; i--) {
        const struct uvm_region *r = &vm->r[i];
        if (r->start >= top) continue;
        if (r->end < top) {
            uint64_t bottom = r->end > lo ? r->end : lo;
            if (fit(bottom, top, size, align, va)) return 0;
        }
        top = r->start;
        if (top <= lo) return -1;
    }
    return fit(lo, top, size, align, va) ? 0 : -1;
}

/* Room for `more` regions beyond n: 0, or -1. */
static int reserve_slots(struct uvm *vm, int more) {
    if (vm->n + more > UVM_MAX_REGIONS) return -1;
    if (vm->n + more <= vm->cap) return 0;
    int cap = vm->cap ? vm->cap : 16;
    while (cap < vm->n + more) cap *= 2;
    if (cap > UVM_MAX_REGIONS) cap = UVM_MAX_REGIONS;
    struct uvm_region *r = kmalloc((size_t)cap * sizeof *r);
    if (!r) return -1;
    if (vm->n) memcpy(r, vm->r, (size_t)vm->n * sizeof *r);
    kfree(vm->r);
    vm->r = r;
    vm->cap = cap;
    return 0;
}

/* Insert a region (its range is free, a slot is reserved). */
static void insert_at(struct uvm *vm, const struct uvm_region *nr) {
    int i = first_after(vm, nr->start);
    for (int k = vm->n; k > i; k--) vm->r[k] = vm->r[k - 1];
    vm->r[i] = *nr;
    vm->n++;
}

static void remove_at(struct uvm *vm, int i) {
    for (int k = i; k + 1 < vm->n; k++) vm->r[k] = vm->r[k + 1];
    vm->n--;
}

/* Make addr a region boundary (a slot is reserved). */
static void split_at(struct uvm *vm, uint64_t addr) {
    int i = first_after(vm, addr);
    if (i == vm->n || vm->r[i].start >= addr) return;   /* no region straddles addr */
    struct uvm_region hi = vm->r[i];
    hi.start = addr;
    if (hi.kind == UVM_FILE) {
        hi.foff += addr - vm->r[i].start;
        if (fops) fops->get(hi.file);
    } else if (hi.kind == UVM_SHM) {
        hi.foff += addr - vm->r[i].start;
        shm_get(hi.file);
    }
    vm->r[i].end = addr;
    for (int k = vm->n; k > i + 1; k--) vm->r[k] = vm->r[k - 1];
    vm->r[i + 1] = hi;
    vm->n++;
}

/* 1 if addr lies strictly inside a region (a split would be needed). */
static int inside(const struct uvm *vm, uint64_t addr) {
    int i = first_after(vm, addr);
    return i < vm->n && vm->r[i].start < addr;
}

/* Join the regions meeting at addr if they can be one (never file
 * regions: their offsets and ends would need joining too; shared pieces
 * only of the same object at following offsets), so pieces left by splits
 * and a growing stack don't pile up. */
static void merge_at(struct uvm *vm, uint64_t addr) {
    int i = first_after(vm, addr);
    if (i == 0 || i == vm->n || vm->r[i].start != addr || vm->r[i - 1].end != addr) return;
    struct uvm_region *a = &vm->r[i - 1], *b = &vm->r[i];
    if (a->kind != b->kind || a->kind == UVM_FILE || a->prot != b->prot || a->maxprot != b->maxprot ||
        a->flags != b->flags)
        return;
    if (a->kind == UVM_SHM && (a->file != b->file || a->foff + (a->end - a->start) != b->foff)) return;
    a->end = b->end;
    if (b->kind == UVM_SHM) shm_put(b->file);   /* a holds the object too */
    remove_at(vm, i);
}

static int range_ok(uint64_t va, uint64_t size, uint64_t lo) {
    return size && !((va | size) & (PAGE - 1)) && va >= lo && va <= USER_TOP && size <= USER_TOP - va;
}

/* Page table flags for a region page. */
static unsigned pt_flags(const struct uvm_region *r) {
    if (!r->prot || (r->flags & UVM_F_GUARDPG)) return PT_UNONE;   /* present, but EL0 can't touch it */
    return PT_R | PT_U | (r->prot & SEG_W ? PT_W : 0) | (r->prot & SEG_X ? PT_X : 0);
}

static int map_region(struct uvm *vm, uint64_t va, uint64_t size, int kind, unsigned prot, unsigned maxprot,
                      void *file, uint64_t foff, uint64_t fsize) {
    if (prot) prot |= SEG_R;
    if (!maxprot) maxprot = kind == UVM_SHM ? SEG_R | SEG_W : RWX;
    if (kind == UVM_SHM) {   /* never executable: no W+X alias between two mappings of a page */
        if (prot & SEG_X) return -1;
        maxprot &= ~(unsigned)SEG_X;
    }
    if (!range_ok(va, size, USER_MIN) || (prot & ~RWX) || (maxprot & ~RWX) || (prot & ~maxprot)) return -1;
    if ((prot & SEG_W) && (prot & SEG_X)) return -1;   /* W^X: the one check for user mappings */
    if (!uvm_is_free(vm, va, va + size, USER_MIN, USER_TOP) || reserve_slots(vm, 1)) return -1;
    struct uvm_region r = { va, va + size, (uint8_t)kind, (uint8_t)prot, (uint8_t)maxprot, 0, 0, 0, 0, 0 };
    if (kind == UVM_FILE) {
        if (!fops || !file) return -1;
        r.file = file;
        r.foff = foff;
        r.fend = va + (fsize < size ? fsize : size);
        fops->get(file);
    } else if (kind == UVM_SHM) {
        r.file = file;
        r.foff = foff;
        r.fend = va + size;
        shm_get(file);
        vm->shm_bytes += size;
    }
    insert_at(vm, &r);
    merge_at(vm, va + size);
    merge_at(vm, va);
    return 0;
}

int uvm_map_anon(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot) {
    return map_region(vm, va, size, UVM_ANON, prot, maxprot, 0, 0, 0);
}

int uvm_map_file(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot, void *file,
                 uint64_t foff, uint64_t fsize) {
    if (foff % PAGE) return -1;
    return map_region(vm, va, size, UVM_FILE, prot, maxprot, file, foff, fsize);
}

int uvm_map_shm(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot, struct shm *o, uint64_t off) {
    if (!o || off % PAGE || size % PAGE) return -1;
    uint64_t bytes = shm_pages(o) * PAGE;
    if (off > bytes || size > bytes - off) return -1;
    return map_region(vm, va, size, UVM_SHM, prot, maxprot, o, off, 0);
}

int uvm_reserve(struct uvm *vm, uint64_t va, uint64_t size, int kind) {
    if ((kind != UVM_RESERVED && kind != UVM_GUARD) || !range_ok(va, size, 0)) return -1;
    if (!uvm_is_free(vm, va, va + size, 0, USER_TOP) || reserve_slots(vm, 1)) return -1;
    struct uvm_region r = { va, va + size, (uint8_t)kind, 0, (uint8_t)(kind == UVM_GUARD ? 0 : RWX), 0, 0, 0, 0, 0 };
    insert_at(vm, &r);
    merge_at(vm, va + size);
    merge_at(vm, va);
    return 0;
}

/* Unmap va's page if it is mapped, and free it unless it is a shared
 * object's (shared: the object frees it once the last reference goes,
 * and r's reference is put only after this). */
static void drop_page(struct uvm *vm, uint64_t va, const struct uvm_region *r) {
    uint64_t pa, fl;
    if (pt_translate(&vm->pt, va, &pa, &fl) == 0 && pt_unmap(&vm->pt, va, PAGE) == 0) {
        tlb_page(vm, va);
        if (r->kind == UVM_SHM) {   /* never freed here: one tlb_sync for the region, before its put */
            vm->shm_pages--;
        } else {
            tlb_sync();   /* no CPU may still reach the page once it is free */
            free_page(pa);
            vm->pages--;
        }
    }
}

int uvm_unmap(struct uvm *vm, uint64_t va, uint64_t size) {
    if (!range_ok(va, size, 0)) return -1;
    uint64_t end = va + size;
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++)
        if (vm->r[i].kind == UVM_GUARD) return -1;
    if (reserve_slots(vm, inside(vm, va) + inside(vm, end))) return -1;
    split_at(vm, va);
    split_at(vm, end);
    int i = first_after(vm, va);
    while (i < vm->n && vm->r[i].start < end) {
        struct uvm_region *r = &vm->r[i];
        if (committed(r))   /* present pages only: a huge sparse range costs little */
            for (uint64_t a = pt_next_page(&vm->pt, r->start, r->end); a < r->end;
                 a = pt_next_page(&vm->pt, a + PAGE, r->end))
                drop_page(vm, a, r);
        if (r->kind == UVM_FILE && fops) fops->put(r->file);
        if (r->kind == UVM_SHM) {
            tlb_sync();   /* every CPU has lost the region's pages... */
            vm->shm_bytes -= r->end - r->start;
            shm_put(r->file);   /* ...before the object may free them */
        }
        remove_at(vm, i);
    }
    tlb_sync();
    return 0;
}

/* Every byte of [va, end) lies in committed regions with no gap. */
static int all_committed(const struct uvm *vm, uint64_t va, uint64_t end) {
    uint64_t at = va;
    for (int i = first_after(vm, va); at < end; i++) {
        if (i == vm->n || vm->r[i].start > at || !committed(&vm->r[i])) return 0;
        at = vm->r[i].end;
    }
    return 1;
}

/* Re-map va's page (if present) with its region's current flags:
 * break-before-make, then the new descriptor. */
static int remap_page(struct uvm *vm, uint64_t va, const struct uvm_region *r) {
    uint64_t pa, fl;
    if (pt_translate(&vm->pt, va, &pa, &fl)) return 0;
    pt_unmap(&vm->pt, va, PAGE);
    tlb_page(vm, va);
    tlb_sync();
    if (pt_map(&vm->pt, va, pa, PAGE, pt_flags(r))) {   /* can't fail: the tables exist */
        if (r->kind == UVM_SHM) {
            vm->shm_pages--;
        } else {
            free_page(pa);
            vm->pages--;
        }
        return -1;
    }
    pte_sync();
    return 0;
}

int uvm_protect(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot) {
    if (!range_ok(va, size, 0) || (prot & ~RWX)) return -1;
    if (prot) prot |= SEG_R;
    if ((prot & SEG_W) && (prot & SEG_X)) return -1;   /* never W+X, whatever maxprot says */
    uint64_t end = va + size;
    if (!all_committed(vm, va, end)) return -1;
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++)
        if (prot & ~vm->r[i].maxprot) return -1;
    if (reserve_slots(vm, inside(vm, va) + inside(vm, end))) return -1;
    split_at(vm, va);
    split_at(vm, end);
    /* New code: clean every present page that becomes executable, then
     * drop every CPU's instruction cache, before any of them is mapped X. */
    int new_code = 0;
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++)
        if ((prot & SEG_X) && !(vm->r[i].prot & SEG_X))
            for (uint64_t a = pt_next_page(&vm->pt, vm->r[i].start, vm->r[i].end); a < vm->r[i].end;
                 a = pt_next_page(&vm->pt, a + PAGE, vm->r[i].end)) {
                uint64_t pa, fl;
                if (!pt_translate(&vm->pt, a, &pa, &fl)) {
                    clean_page(vm, pa);
                    new_code = 1;
                }
            }
    if (new_code) icache_all();
    int bad = 0;
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++) {
        struct uvm_region *r = &vm->r[i];
        if (r->prot == prot) continue;
        r->prot = (uint8_t)prot;
        for (uint64_t a = pt_next_page(&vm->pt, r->start, r->end); a < r->end; a = pt_next_page(&vm->pt, a + PAGE, r->end))
            bad |= remap_page(vm, a, r);
    }
    merge_at(vm, end);
    merge_at(vm, va);
    return bad ? -1 : 0;
}

int uvm_guard(struct uvm *vm, uint64_t va, uint64_t size) {
    if (!range_ok(va, size, 0)) return -1;
    uint64_t end = va + size;
    if (!all_committed(vm, va, end)) return -1;
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++)
        if (vm->r[i].kind == UVM_SHM) return -1;   /* one-shot guards are a process's own business */
    if (reserve_slots(vm, inside(vm, va) + inside(vm, end))) return -1;
    split_at(vm, va);
    split_at(vm, end);
    for (int i = first_after(vm, va); i < vm->n && vm->r[i].start < end; i++) {
        struct uvm_region *r = &vm->r[i];
        r->flags |= UVM_F_GUARDPG;
        for (uint64_t a = pt_next_page(&vm->pt, r->start, r->end); a < r->end; a = pt_next_page(&vm->pt, a + PAGE, r->end))
            remap_page(vm, a, r);   /* present pages: no EL0 access */
    }
    merge_at(vm, end);
    merge_at(vm, va);
    return 0;
}

/* ---- faults ---- */

/* Bring va's page in for its region r (absent so far). */
static int fill_page(struct uvm *vm, uint64_t va, const struct uvm_region *r, unsigned access) {
    if (r->kind == UVM_SHM) {   /* the object's page: there since its create, zeroed then */
        uint64_t pa = shm_page(r->file, (r->foff + (va - r->start)) / PAGE);
        if (!pa || pt_map(&vm->pt, va, pa, PAGE, pt_flags(r))) return -1;
        pte_sync();
        vm->shm_pages++;
        return 0;
    }
    uint64_t pa = alloc_page();
    if (!pa) return -1;
    uint8_t *k = (uint8_t *)(uintptr_t)(pa + vm->pt.va_offset);
    memset(k, 0, PAGE);
    if (r->kind == UVM_FILE && va < r->fend) {
        uint64_t want = r->fend - va < PAGE ? r->fend - va : PAGE, got = 0;
        while (got < want) {
            long n = fops->read(r->file, r->foff + (va - r->start) + got, k + got, want - got);
            if (n < 0) {   /* an I/O error is a fault, never silently zeroed code */
                free_page(pa);
                return -1;
            }
            if (!n) break;   /* the file got shorter: the rest stays zero */
            got += (uint64_t)n;
        }
    }
    /* New code: clean it and drop the I-caches before it can run. A space
     * still being built does this once for all its code at the end. */
    if ((r->prot & SEG_X) && (vm->asid || !(access & UVM_KERNEL))) {
        clean_page(vm, pa);
        icache_all();
    }
    if (pt_map(&vm->pt, va, pa, PAGE, pt_flags(r))) {
        free_page(pa);
        return -1;
    }
    pte_sync();
    vm->pages++;
    return 0;
}

/* A one-shot guard page at va was touched: it becomes an ordinary page
 * of its region (split out), and if it was the lowest page of its guard
 * right on top of a reserved range, that range's top page becomes the new
 * guard (a stack growing down). */
static int guard_hit(struct uvm *vm, uint64_t va) {
    if (reserve_slots(vm, inside(vm, va) + inside(vm, va + PAGE) + 1)) return -1;
    struct uvm_region *r = find_rw(vm, va);
    int lowest = r->start == va;
    split_at(vm, va);
    split_at(vm, va + PAGE);
    r = find_rw(vm, va);
    r->flags &= (uint8_t)~UVM_F_GUARDPG;
    vm->guard_hits++;
    remap_page(vm, va, r);
    uint8_t prot = r->prot, maxprot = r->maxprot;   /* r moves when the list shifts below */
    if (lowest && va >= PAGE) {
        struct uvm_region *below = find_rw(vm, va - PAGE);
        if (below && below->kind == UVM_RESERVED && !(prot & ~below->maxprot)) {
            split_at(vm, va - PAGE);
            below = find_rw(vm, va - PAGE);
            below->kind = UVM_ANON;
            below->prot = prot;
            below->maxprot = maxprot;
            below->flags = UVM_F_GUARDPG;
        }
    }
    merge_at(vm, va + PAGE);   /* the touched page joins its neighbours */
    merge_at(vm, va);
    return 0;
}

int uvm_fault(struct uvm *vm, uint64_t va, unsigned access) {
    if (va >= USER_TOP) return -1;
    va &= ~(PAGE - 1);
    struct uvm_region *r = find_rw(vm, va);
    if (!r || !committed(r)) return -1;
    if (!(access & UVM_KERNEL)) {   /* checked first: a bad access doesn't use up a guard */
        if (!r->prot) return -1;
        if (((access & UVM_WRITE) && !(r->prot & SEG_W)) || ((access & UVM_EXEC) && !(r->prot & SEG_X))) return -1;
        if (r->flags & UVM_F_GUARDPG) {
            if (guard_hit(vm, va)) return -1;
            r = find_rw(vm, va);
        }
    }
    uint64_t pa, fl;
    if (!pt_translate(&vm->pt, va, &pa, &fl)) return 0;   /* already there (another walk got it first) */
    return fill_page(vm, va, r, access);
}

/* ---- the kernel's own copies ---- */

static int copy(struct uvm *vm, uint64_t va, uint8_t *k, uint64_t len, int in) {
    if (!len) return 0;
    if (va >= USER_TOP || len > USER_TOP - va) return -1;
    uint64_t first = va & ~(PAGE - 1), end = va + len;
    if (!all_committed(vm, first, end)) return -1;
    for (uint64_t p = first; p < end; p += PAGE)
        if (uvm_fault(vm, p, UVM_KERNEL)) return -1;   /* out of memory: nothing copied yet */
    while (len) {
        uint64_t pa, fl, n = PAGE - (va & (PAGE - 1));
        if (n > len) n = len;
        pt_translate(&vm->pt, va, &pa, &fl);
        uint8_t *u = (uint8_t *)(uintptr_t)(pa + vm->pt.va_offset);
        if (in) memcpy(u, k, n);
        else memcpy(k, u, n);
        va += n;
        k += n;
        len -= n;
    }
    return 0;
}

int uvm_poke(struct uvm *vm, uint64_t va, const void *src, uint64_t len) {
    return copy(vm, va, (uint8_t *)(uintptr_t)src, len, 1);
}

int uvm_peek(struct uvm *vm, uint64_t va, void *dst, uint64_t len) { return copy(vm, va, dst, len, 0); }

int uvm_executable(const struct uvm *vm, uint64_t va) {
    const struct uvm_region *r = va < USER_TOP ? uvm_find(vm, va) : 0;
    return r && committed(r) && (r->prot & SEG_X) && !(r->flags & UVM_F_GUARDPG);
}

void uvm_clean_exec(const struct uvm *vm) {
    for (int i = 0; i < vm->n; i++) {
        const struct uvm_region *r = &vm->r[i];
        if (!committed(r) || !(r->prot & SEG_X)) continue;
        for (uint64_t va = pt_next_page(&vm->pt, r->start, r->end); va < r->end;
             va = pt_next_page(&vm->pt, va + PAGE, r->end)) {
            uint64_t pa, fl;
            if (!pt_translate(&vm->pt, va, &pa, &fl)) clean_page(vm, pa);
        }
    }
}
