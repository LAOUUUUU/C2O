/* The NT personality's memory calls and the map-image call (W2). See
 * nt_vm.h for the contract and the pages it was written from. Pure: the
 * kernel's services come through struct nt_vm_ops. Our own code. */
#include "nt_vm.h"

#define PG   0x1000ull
#define GRAN 0x10000ull           /* Windows' allocation granularity */
#define RWX  (C2O_PROT_READ | C2O_PROT_WRITE | C2O_PROT_EXEC)

static uint64_t page_up(uint64_t v) { return (v + PG - 1) & ~(PG - 1); }
static uint64_t min64(uint64_t a, uint64_t b) { return a < b ? a : b; }

/* ---- the allocation list ---- */

/* The index of the first allocation with base > va. */
static uint32_t upper(const struct nt_vm *vm, uint64_t va) {
    uint32_t lo = 0, hi = vm->n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (vm->a[mid].base <= va) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

const struct nt_alloc *nt_vm_find(const struct nt_vm *vm, uint64_t va) {
    uint32_t i = upper(vm, va);
    if (!i) return 0;
    const struct nt_alloc *a = &vm->a[i - 1];
    return va - a->base < a->size ? a : 0;
}

int nt_vm_add(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t base, uint64_t size, uint32_t type,
              uint32_t protect, uint32_t pinned) {
    if (!size || base + size < base) return -1;
    uint32_t i = upper(vm, base);
    if (i && vm->a[i - 1].base + vm->a[i - 1].size > base) return -1;
    if (i < vm->n && vm->a[i].base < base + size) return -1;
    if (vm->n == vm->cap) {
        if (vm->cap >= NT_ALLOC_MAX) return -1;
        uint32_t cap = vm->cap ? vm->cap * 2 : 16;
        struct nt_alloc *na = o->alloc(sizeof *na * cap);
        if (!na) return -1;
        for (uint32_t k = 0; k < vm->n; k++) na[k] = vm->a[k];
        if (vm->a) o->free(vm->a);
        vm->a = na;
        vm->cap = cap;
    }
    for (uint32_t k = vm->n; k > i; k--) vm->a[k] = vm->a[k - 1];
    struct nt_alloc *a = &vm->a[i];
    a->base = base;
    a->size = size;
    a->type = type;
    a->protect = protect;
    a->pinned = pinned;
    a->pad = 0;
    vm->n++;
    return 0;
}

void nt_vm_remove(struct nt_vm *vm, uint64_t base) {
    uint32_t i = upper(vm, base);
    if (!i || vm->a[i - 1].base != base) return;
    for (uint32_t k = i - 1; k + 1 < vm->n; k++) vm->a[k] = vm->a[k + 1];
    vm->n--;
}

void nt_vm_clear(const struct nt_vm_ops *o, struct nt_vm *vm) {
    if (vm->a) o->free(vm->a);
    vm->a = 0;
    vm->n = vm->cap = 0;
}

/* ---- protections ---- */

uint32_t nt_vm_prot(uint32_t page, unsigned *prot, int *guard) {
    uint32_t mods = page & ~0xffu;
    *prot = 0;
    *guard = 0;
    if (mods & ~(NT_PAGE_GUARD | NT_PAGE_NOCACHE | NT_PAGE_WRITECOMBINE)) return NT_ST_INVALID_PAGE_PROTECTION;
    if ((mods & NT_PAGE_NOCACHE) && (mods & NT_PAGE_WRITECOMBINE)) return NT_ST_INVALID_PAGE_PROTECTION;
    switch (page & 0xff) {
    case NT_PAGE_NOACCESS: break;
    case NT_PAGE_READONLY: *prot = C2O_PROT_READ; break;
    case NT_PAGE_READWRITE: *prot = C2O_PROT_READ | C2O_PROT_WRITE; break;
    /* ARM64 could run execute-only pages; we keep them readable (a query
     * then reports PAGE_EXECUTE_READ). */
    case NT_PAGE_EXECUTE:
    case NT_PAGE_EXECUTE_READ: *prot = C2O_PROT_READ | C2O_PROT_EXEC; break;
    /* Write-copy needs shared views (none yet); write + execute is never
     * allowed on C2O (decision 010). */
    default: return NT_ST_INVALID_PAGE_PROTECTION;
    }
    *guard = (mods & NT_PAGE_GUARD) != 0;
    if (*guard && !*prot) return NT_ST_INVALID_PAGE_PROTECTION;   /* guard needs some access */
    return NT_ST_SUCCESS;
}

uint32_t nt_vm_page(unsigned prot, int guard) {
    uint32_t p;
    if (prot & C2O_PROT_EXEC) p = (prot & C2O_PROT_READ) ? NT_PAGE_EXECUTE_READ : NT_PAGE_EXECUTE;
    else if (prot & C2O_PROT_WRITE) p = NT_PAGE_READWRITE;
    else if (prot & C2O_PROT_READ) p = NT_PAGE_READONLY;
    else p = NT_PAGE_NOACCESS;
    return p | (guard ? NT_PAGE_GUARD : 0);
}

/* ---- NtAllocateVirtualMemory ---- */

/* Commit the reserved pieces of [start, end) inside one reservation; pages
 * already committed keep their contents and protection (committing them
 * again is not an error on Windows). All or nothing. */
static uint32_t commit_range(const struct nt_vm_ops *o, uint64_t start, uint64_t end, unsigned prot, int guard) {
    /* First pass: count the reserved pieces and check there is nothing else. */
    uint32_t n = 0;
    struct c2o_vminfo in;
    for (uint64_t va = start; va < end; va = min64(in.end, end)) {
        if (o->query(va, &in) || in.end <= va) return NT_ST_CONFLICTING_ADDRESSES;
        if (in.kind == C2O_VM_RESERVED) n++;
        else if (in.kind != C2O_VM_ANON && in.kind != C2O_VM_FILE) return NT_ST_CONFLICTING_ADDRESSES;
    }
    if (!n) return NT_ST_SUCCESS;
    uint64_t *piece = o->alloc(sizeof *piece * 2 * n);
    if (!piece) return NT_ST_NO_MEMORY;
    uint32_t k = 0;
    for (uint64_t va = start; va < end && k < n; va = min64(in.end, end)) {
        if (o->query(va, &in)) break;
        if (in.kind != C2O_VM_RESERVED) continue;
        piece[2 * k] = va;
        piece[2 * k + 1] = min64(in.end, end);
        k++;
    }
    uint32_t st = k == n ? NT_ST_SUCCESS : NT_ST_CONFLICTING_ADDRESSES;
    uint32_t done = 0;
    for (; st == NT_ST_SUCCESS && done < n; done++) {
        uint64_t a = piece[2 * done], len = piece[2 * done + 1] - a;
        if (o->map(a, len, prot, C2O_MAP_FIXED | C2O_MAP_ANON | (guard ? C2O_MAP_GUARD : 0), -1, 0) < 0) {
            st = NT_ST_NO_MEMORY;
            break;
        }
    }
    if (st != NT_ST_SUCCESS)    /* give back what this call committed */
        for (uint32_t i = 0; i < done; i++)
            o->map(piece[2 * i], piece[2 * i + 1] - piece[2 * i], 0, C2O_MAP_FIXED | C2O_MAP_RESERVE, -1, 0);
    o->free(piece);
    return st;
}

uint32_t nt_vm_allocate(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t zero_bits,
                        uint64_t *size, uint32_t type, uint32_t protect) {
    if (zero_bits) return NT_ST_INVALID_PARAMETER_N(3);
    if (!(type & (NT_MEM_COMMIT | NT_MEM_RESERVE)) || (type & ~(NT_MEM_COMMIT | NT_MEM_RESERVE | NT_MEM_TOP_DOWN)))
        return NT_ST_INVALID_PARAMETER_N(5);
    unsigned prot;
    int guard;
    if (nt_vm_prot(protect, &prot, &guard)) return NT_ST_INVALID_PAGE_PROTECTION;
    uint64_t b = *base, s = *size;
    if (!s || s > USER_TOP) return NT_ST_INVALID_PARAMETER_N(4);
    if (b >= USER_TOP || b + s > USER_TOP) return NT_ST_INVALID_PARAMETER_N(2);

    if (b && !(type & NT_MEM_RESERVE)) {
        /* Commit inside a reservation of ours. */
        uint64_t start = b & ~(PG - 1), end = page_up(b + s);
        const struct nt_alloc *a = nt_vm_find(vm, start);
        if (!a || a->type != NT_MEM_PRIVATE || end > a->base + a->size) return NT_ST_CONFLICTING_ADDRESSES;
        uint32_t st = commit_range(o, start, end, prot, guard);
        if (st) return st;
        *base = start;
        *size = end - start;
        return NT_ST_SUCCESS;
    }
    /* A new reservation (a commit with no address reserves too). The start
     * goes down to 64 KiB, the end up to a page. */
    uint64_t start = b & ~(GRAN - 1), len = page_up(b + s) - start;
    long at = o->map(start, len, 0, C2O_MAP_RESERVE | (b ? C2O_MAP_NOREPLACE : 0), -1, 0);
    if (at < 0) return b ? NT_ST_CONFLICTING_ADDRESSES : NT_ST_NO_MEMORY;
    if ((uint64_t)at & (GRAN - 1)) {
        o->unmap((uint64_t)at, len);
        return NT_ST_NO_MEMORY;
    }
    if (((type & NT_MEM_COMMIT) &&
         o->map((uint64_t)at, len, prot, C2O_MAP_FIXED | C2O_MAP_ANON | (guard ? C2O_MAP_GUARD : 0), -1, 0) < 0) ||
        nt_vm_add(o, vm, (uint64_t)at, len, NT_MEM_PRIVATE, protect, 0)) {
        o->unmap((uint64_t)at, len);
        return NT_ST_NO_MEMORY;
    }
    *base = (uint64_t)at;
    *size = len;
    return NT_ST_SUCCESS;
}

/* ---- NtFreeVirtualMemory ---- */

uint32_t nt_vm_free(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t *size, uint32_t type) {
    if (type != NT_MEM_RELEASE && type != NT_MEM_DECOMMIT) return NT_ST_INVALID_PARAMETER_N(4);
    uint64_t b = *base, s = *size;
    if (b >= USER_TOP) return NT_ST_INVALID_PARAMETER_N(2);
    const struct nt_alloc *a = nt_vm_find(vm, b);
    if (!a) return NT_ST_MEMORY_NOT_ALLOCATED;
    if (a->type != NT_MEM_PRIVATE) return NT_ST_INVALID_PARAMETER_N(2);   /* images: NtUnmapViewOfSection */
    if (type == NT_MEM_RELEASE) {
        /* The whole reservation, named by its base, with size 0 (VirtualFree's rule). */
        if (b != a->base) return NT_ST_FREE_VM_NOT_AT_BASE;
        if (s) return NT_ST_INVALID_PARAMETER_N(3);
        uint64_t ab = a->base, as = a->size;
        if (o->unmap(ab, as)) return NT_ST_NO_MEMORY;
        nt_vm_remove(vm, ab);
        *base = ab;
        *size = as;
        return NT_ST_SUCCESS;
    }
    /* Decommit: size 0 means up to the end of the reservation. */
    uint64_t start = b & ~(PG - 1), end;
    if (s) {
        if (s > USER_TOP || b + s > USER_TOP) return NT_ST_INVALID_PARAMETER_N(3);
        end = page_up(b + s);
    } else {
        end = a->base + a->size;
    }
    if (end > a->base + a->size) return NT_ST_MEMORY_NOT_ALLOCATED;
    if (o->map(start, end - start, 0, C2O_MAP_FIXED | C2O_MAP_RESERVE, -1, 0) < 0) return NT_ST_NO_MEMORY;
    *base = start;
    *size = end - start;
    return NT_ST_SUCCESS;
}

/* ---- NtProtectVirtualMemory ---- */

uint32_t nt_vm_protect(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t *size, uint32_t newprot,
                       uint32_t *oldprot) {
    uint64_t b = *base, s = *size;
    if (!s || s > USER_TOP) return NT_ST_INVALID_PARAMETER_N(3);
    if (b >= USER_TOP || b + s > USER_TOP) return NT_ST_INVALID_PARAMETER_N(2);
    unsigned prot;
    int guard;
    if (nt_vm_prot(newprot, &prot, &guard)) return NT_ST_INVALID_PAGE_PROTECTION;
    if (guard) return NT_ST_NOT_SUPPORTED;      /* the service table has no "make these guard pages" */
    uint64_t start = b & ~(PG - 1), end = page_up(b + s);
    /* One allocation at a time, as on Windows (memory the kernel mapped
     * outside any allocation, like the stack, may be changed too). */
    const struct nt_alloc *a = nt_vm_find(vm, start);
    uint32_t next = upper(vm, start);
    if (a ? end > a->base + a->size : (next < vm->n && vm->a[next].base < end)) return NT_ST_CONFLICTING_ADDRESSES;
    struct c2o_vminfo in, first = { 0, 0, 0, 0, 0, 0 };
    for (uint64_t va = start; va < end; va = min64(in.end, end)) {
        if (o->query(va, &in) || in.end <= va) return NT_ST_NOT_COMMITTED;
        if (in.kind != C2O_VM_ANON && in.kind != C2O_VM_FILE) return NT_ST_NOT_COMMITTED;
        if (va == start) first = in;
    }
    if (o->protect(start, end - start, prot)) return NT_ST_INVALID_PAGE_PROTECTION;
    *base = start;
    *size = end - start;
    *oldprot = nt_vm_page(first.prot, (int)first.guard);
    return NT_ST_SUCCESS;
}

/* ---- NtQueryVirtualMemory (MemoryBasicInformation) ---- */

uint32_t nt_vm_query(const struct nt_vm_ops *o, const struct nt_vm *vm, uint64_t va, struct nt_mbi *out) {
    uint8_t *z = (uint8_t *)out;
    for (unsigned i = 0; i < sizeof *out; i++) z[i] = 0;
    if (va >= USER_TOP) return NT_ST_INVALID_PARAMETER_N(2);
    struct c2o_vminfo in;
    if (o->query(va, &in) || in.end <= va) return NT_ST_INVALID_PARAMETER_N(2);
    uint64_t page = va & ~(PG - 1), end = in.end;
    const struct nt_alloc *a = nt_vm_find(vm, va);
    if (a) {
        end = min64(end, a->base + a->size);
    } else {
        uint32_t i = upper(vm, va);              /* stop at the next allocation */
        if (i < vm->n) end = min64(end, vm->a[i].base);
    }
    out->base_address = page;
    out->region_size = end - page;
    if (in.kind == C2O_VM_FREE) {
        out->state = NT_MEM_FREE;
        out->protect = NT_PAGE_NOACCESS;
        return NT_ST_SUCCESS;
    }
    int committed = in.kind == C2O_VM_ANON || in.kind == C2O_VM_FILE;
    out->state = committed ? NT_MEM_COMMIT : NT_MEM_RESERVE;
    out->protect = committed ? nt_vm_page(in.prot, (int)in.guard) : 0;
    if (a) {
        out->allocation_base = a->base;
        out->allocation_protect = a->protect;
        out->type = a->type;
    } else {
        /* Memory the kernel mapped (the stack, the PEB block). */
        out->allocation_base = in.start;
        out->allocation_protect = committed ? out->protect : NT_PAGE_NOACCESS;
        out->type = NT_MEM_PRIVATE;
    }
    return NT_ST_SUCCESS;
}

/* ---- the map-image call ---- */

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* Add delta to the 8 bytes at va in the process. */
static int add64(const struct nt_vm_ops *o, uint64_t va, uint64_t delta) {
    uint8_t b[8];
    if (o->copy_from_user(b, va, 8)) return -1;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)b[i] << (8 * i);
    v += delta;
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i));
    return o->copy_to_user(va, b, 8);
}

static uint32_t place(const struct nt_vm_ops *o, const struct pe_image *pe, uint64_t *at) {
    uint64_t size = pe->size_of_image;
    int movable = pe_movable(pe);
    long r = -1;
    if (pe->image_base >= USER_MIN && pe->image_base <= USER_IMAGE_TOP - size)
        r = o->map(pe->image_base, size, 0, C2O_MAP_RESERVE | C2O_MAP_NOREPLACE, -1, 0);
    if (r < 0) {
        if (!movable) return NT_ST_CONFLICTING_ADDRESSES;
        r = o->map(0, size, 0, C2O_MAP_RESERVE, -1, 0);
        if (r < 0) return NT_ST_NO_MEMORY;
        if ((uint64_t)r & (GRAN - 1)) {
            o->unmap((uint64_t)r, size);
            return NT_ST_NO_MEMORY;
        }
    }
    *at = (uint64_t)r;
    return NT_ST_SUCCESS;
}

/* Read the file into the committed image, relocate, protect. */
static uint32_t fill(const struct nt_vm_ops *o, const struct nt_file *f, const struct pe_image *pe,
                     uint32_t lfanew, uint64_t at) {
    uint64_t size = pe->size_of_image;
    if (o->map(at, size, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_FIXED | C2O_MAP_ANON, -1, 0) < 0) return NT_ST_NO_MEMORY;
    if (f->read(f->ctx, 0, at, pe->size_of_headers)) return NT_ST_INVALID_IMAGE_FORMAT;
    for (unsigned i = 0; i < pe->nsections; i++)
        if (pe->sec[i].raw_size && f->read(f->ctx, pe->sec[i].raw_off, at + pe->sec[i].rva, pe->sec[i].raw_size))
            return NT_ST_INVALID_IMAGE_FORMAT;
    const struct pe_dir *d = &pe->dir[PE_DIR_BASERELOC];
    if (at != pe->image_base && d->size) {
        if (d->size > NT_RELOC_TABLE_MAX) return NT_ST_NO_MEMORY;
        uint8_t *t = o->alloc(d->size);
        if (!t) return NT_ST_NO_MEMORY;
        /* One copy of the table: whatever the program does to its pages
         * meanwhile, the kernel only ever walks this one. */
        struct pe_reloc_iter it;
        uint32_t st = NT_ST_SUCCESS, rva;
        if (o->copy_from_user(t, at + d->rva, d->size) || pe_reloc_begin(t, d->size, pe, &it))
            st = NT_ST_INVALID_IMAGE_FORMAT;
        uint64_t delta = at - pe->image_base;
        while (!st && pe_reloc_next(&it, &rva) == PE_OK)
            if (add64(o, at + rva, delta)) st = NT_ST_INVALID_IMAGE_FORMAT;
        o->free(t);
        if (st) return st;
    }
    if (at != pe->image_base) {
        /* The header's ImageBase says where the image really is (as on Windows). */
        uint8_t nb[8];
        for (int i = 0; i < 8; i++) nb[i] = (uint8_t)(at >> (8 * i));
        if (o->copy_to_user(at + lfanew + 4 + 20 + 24, nb, 8)) return NT_ST_INVALID_IMAGE_FORMAT;
    }
    /* Headers and gaps read-only, each section as its flags say. Code
     * becomes executable here, through protect (which cleans the caches). */
    if (o->protect(at, size, C2O_PROT_READ)) return NT_ST_NO_MEMORY;
    for (unsigned i = 0; i < pe->nsections; i++) {
        const struct pe_section *s = &pe->sec[i];
        unsigned prot = s->prot & RWX;      /* PE_PROT_* and C2O_PROT_* share their values */
        if (prot != C2O_PROT_READ && o->protect(at + s->rva, page_up(s->vsize), prot)) return NT_ST_INVALID_IMAGE_FORMAT;
    }
    return NT_ST_SUCCESS;
}

_Static_assert(PE_PROT_R == C2O_PROT_READ && PE_PROT_W == C2O_PROT_WRITE && PE_PROT_X == C2O_PROT_EXEC,
               "section protections pass straight through");

uint32_t nt_map_image(const struct nt_vm_ops *o, struct nt_vm *vm, const struct nt_file *f, uint64_t *base,
                      uint64_t *size) {
    struct pe_image *pe = o->alloc(sizeof *pe);
    uint8_t *head = o->alloc(PE_PAGE);
    uint32_t st = (!pe || !head) ? NT_ST_NO_MEMORY : NT_ST_SUCCESS;
    uint64_t headn = min64(f->size, PE_PAGE), at = 0;
    int reserved = 0;
    /* The first page, through a scratch page of the process (reads go to
     * user memory), into the kernel: parsed once, from this copy only. */
    if (!st) {
        long tmp = o->map(0, PE_PAGE, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
        if (tmp < 0) st = NT_ST_NO_MEMORY;
        else {
            if (f->read(f->ctx, 0, (uint64_t)tmp, headn) || o->copy_from_user(head, (uint64_t)tmp, headn))
                st = NT_ST_INVALID_IMAGE_FORMAT;
            o->unmap((uint64_t)tmp, PE_PAGE);
        }
    }
    if (!st && (pe_parse_head(head, headn, f->size, pe) || !(pe->characteristics & PE_FILE_DLL)))
        st = NT_ST_INVALID_IMAGE_FORMAT;
    if (!st && !(st = place(o, pe, &at))) reserved = 1;
    if (!st) st = fill(o, f, pe, rd32(head + 0x3c), at);
    if (!st && nt_vm_add(o, vm, at, pe->size_of_image, NT_MEM_IMAGE, NT_PAGE_EXECUTE_WRITECOPY, 0))
        st = NT_ST_NO_MEMORY;
    if (st && reserved) o->unmap(at, pe->size_of_image);
    if (!st) {
        *base = at;
        *size = pe->size_of_image;
    }
    if (pe) o->free(pe);
    if (head) o->free(head);
    return st;
}

uint32_t nt_unmap_image(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t base) {
    const struct nt_alloc *a = nt_vm_find(vm, base);
    if (!a || a->base != base || a->type != NT_MEM_IMAGE || a->pinned) return NT_ST_NOT_MAPPED_VIEW;
    uint64_t size = a->size;
    if (o->unmap(base, size)) return NT_ST_NO_MEMORY;
    nt_vm_remove(vm, base);
    return NT_ST_SUCCESS;
}
