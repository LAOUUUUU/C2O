/* A process's user address space (uvm.h). Our own code, written from the
 * Arm ARM D8 (stage 1 descriptors, through pgtable.c) and D7.5 (cache
 * maintenance: DC CVAU to the point of unification for new code). Pure
 * apart from that cache maintenance, so the region rules are host-tested. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "kmalloc.h"
#include "pmm.h"
#include "uvm.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "sysreg.h"
#else
#include <string.h>
#endif

#define PAGE 0x1000ull
#define RWX (SEG_R | SEG_W | SEG_X)

static uint64_t alloc_page(void) { return pmm_alloc(0); }
static void free_page(uint64_t pa) { pmm_free(pa, 0); }

int uvm_init(struct uvm *vm, uint64_t va_offset) {
    memset(vm, 0, sizeof *vm);
    return pt_init(&vm->pt, alloc_page, va_offset);
}

void uvm_destroy(struct uvm *vm) {
    if (vm->pt.root) pt_free(&vm->pt, free_page, 1);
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

/* Insert a region (its range is free): 0, or -1 if the list can't grow. */
static int insert(struct uvm *vm, uint64_t start, uint64_t end, int kind, unsigned prot, unsigned maxprot) {
    if (vm->n == UVM_MAX_REGIONS) return -1;
    if (vm->n == vm->cap) {
        int cap = vm->cap ? vm->cap * 2 : 16;
        if (cap > UVM_MAX_REGIONS) cap = UVM_MAX_REGIONS;
        struct uvm_region *r = kmalloc((size_t)cap * sizeof *r);
        if (!r) return -1;
        if (vm->n) memcpy(r, vm->r, (size_t)vm->n * sizeof *r);
        kfree(vm->r);
        vm->r = r;
        vm->cap = cap;
    }
    int i = first_after(vm, start);
    for (int k = vm->n; k > i; k--) vm->r[k] = vm->r[k - 1];
    vm->r[i] = (struct uvm_region){ start, end, (uint8_t)kind, (uint8_t)prot, (uint8_t)maxprot, { 0 } };
    vm->n++;
    return 0;
}

static void remove_at(struct uvm *vm, int i) {
    for (int k = i; k + 1 < vm->n; k++) vm->r[k] = vm->r[k + 1];
    vm->n--;
}

static int range_ok(uint64_t va, uint64_t size, uint64_t lo) {
    return size && !((va | size) & (PAGE - 1)) && va >= lo && va <= USER_TOP && size <= USER_TOP - va;
}

/* Unmap and free the pages mapped in [va, end) (a space nothing runs in). */
static void drop_pages(struct uvm *vm, uint64_t va, uint64_t end) {
    for (; va < end; va += PAGE) {
        uint64_t pa, fl;
        if (pt_translate(&vm->pt, va, &pa, &fl) == 0 && pt_unmap(&vm->pt, va, PAGE) == 0) {
            free_page(pa);
            vm->pages--;
        }
    }
}

int uvm_map_anon(struct uvm *vm, uint64_t va, uint64_t size, unsigned prot, unsigned maxprot) {
    prot |= SEG_R;
    if (!maxprot) maxprot = RWX;
    if (!range_ok(va, size, USER_MIN) || (prot & ~RWX) || (maxprot & ~RWX) || (prot & ~maxprot)) return -1;
    if ((prot & SEG_W) && (prot & SEG_X)) return -1;   /* W^X: the one check for user mappings */
    if (!uvm_is_free(vm, va, va + size, USER_MIN, USER_TOP)) return -1;
    if (insert(vm, va, va + size, UVM_ANON, prot, maxprot)) return -1;
    unsigned flags = PT_R | PT_U | (prot & SEG_W ? PT_W : 0) | (prot & SEG_X ? PT_X : 0);
    for (uint64_t a = va; a < va + size; a += PAGE) {
        uint64_t pa = alloc_page();
        if (pa) memset((void *)(uintptr_t)(pa + vm->pt.va_offset), 0, PAGE);
        if (!pa || pt_map(&vm->pt, a, pa, PAGE, flags)) {
            if (pa) free_page(pa);
            drop_pages(vm, va, a);
            remove_at(vm, first_after(vm, va));
            return -1;
        }
        vm->pages++;
    }
    return 0;
}

int uvm_reserve(struct uvm *vm, uint64_t va, uint64_t size, int kind) {
    if ((kind != UVM_RESERVED && kind != UVM_GUARD) || !range_ok(va, size, 0)) return -1;
    if (!uvm_is_free(vm, va, va + size, 0, USER_TOP)) return -1;
    return insert(vm, va, va + size, kind, 0, kind == UVM_GUARD ? 0 : RWX);
}

/* Every page of [va, va+len) mapped. */
static int all_mapped(const struct uvm *vm, uint64_t va, uint64_t len) {
    if (va >= USER_TOP || len > USER_TOP - va) return 0;
    for (uint64_t p = va & ~(PAGE - 1); p < va + len; p += PAGE) {
        uint64_t pa, fl;
        if (pt_translate(&vm->pt, p, &pa, &fl) || !(fl & PT_U)) return 0;
    }
    return 1;
}

static int copy(const struct uvm *vm, uint64_t va, uint8_t *k, uint64_t len, int in) {
    if (!len) return 0;
    if (!all_mapped(vm, va, len)) return -1;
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

int uvm_peek(const struct uvm *vm, uint64_t va, void *dst, uint64_t len) {
    return copy(vm, va, dst, len, 0);
}

int uvm_executable(const struct uvm *vm, uint64_t va) {
    uint64_t pa, fl;
    return va < USER_TOP && pt_translate(&vm->pt, va, &pa, &fl) == 0 && (fl & PT_U) && (fl & PT_X);
}

void uvm_clean_exec(const struct uvm *vm) {
#ifdef C2O_KERNEL
    uint64_t ctr = read_sysreg(ctr_el0);
    uint64_t line = 4ull << ((ctr >> 16) & 0xf);   /* DminLine, in words */
    for (int i = 0; i < vm->n; i++) {
        const struct uvm_region *r = &vm->r[i];
        if (r->kind != UVM_ANON || !(r->prot & SEG_X)) continue;
        for (uint64_t va = r->start; va < r->end; va += PAGE) {
            uint64_t pa, fl;
            if (pt_translate(&vm->pt, va, &pa, &fl)) continue;
            uint64_t k = pa + vm->pt.va_offset;
            for (uint64_t a = k; a < k + PAGE; a += line) __asm__ volatile("dc cvau, %0" : : "r"(a) : "memory");
        }
    }
    __asm__ volatile("dsb ish" : : : "memory");
#else
    (void)vm;
#endif
}
