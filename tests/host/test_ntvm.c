/* Host test for packs/windows/nt/nt_vm.c (W2): the NT memory calls and the
 * map-image call, run against a page model of the kernel's VM services
 * (the same rules as kernel/core/vmcall.c: W^X, FIXED/NOREPLACE/RESERVE,
 * 64 KiB-aligned picks from the top, uaccess honouring EL0 permissions).
 * Checks: Windows' reserve/commit/decommit/release/protect/query rules on
 * hand-written cases and on random operations against an independent page
 * model; real test DLLs mapped at their base and moved, compared byte for
 * byte with pe_map + pe_relocate; damaged DLLs (fuzz) either refused with
 * nothing left mapped or mapped exactly as the oracle says. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nt_vm.h"
#include "pe.h"

/* ---- the fake kernel: pages in [0, TOP) ---- */
#define PG 0x1000ull
#define TOP 0x200000000ull                /* 8 GiB: DLL bases (0x180000000) fit */
#define NPAGES (TOP / PG)
enum { K_FREE = 0, K_RES = 1, K_ANON = 2 };
struct pte { uint8_t kind, prot, guard; };
static struct pte *pt;                    /* NPAGES entries */
static uint8_t **data;                    /* page contents, on first write */
static uint64_t used;                     /* pages that aren't free */

static void page_drop(uint64_t p) { free(data[p]); data[p] = NULL; }
static uint8_t *page_data(uint64_t p) {
    if (!data[p]) data[p] = calloc(1, PG);
    return data[p];
}
static int range_free(uint64_t at, uint64_t size) {
    for (uint64_t p = at / PG; p < (at + size) / PG; p++)
        if (pt[p].kind != K_FREE) return 0;
    return 1;
}
static void set_range(uint64_t at, uint64_t size, uint8_t kind, uint8_t prot, uint8_t guard) {
    for (uint64_t p = at / PG; p < (at + size) / PG; p++) {
        page_drop(p);
        used += (kind != K_FREE) - (pt[p].kind != K_FREE);
        pt[p].kind = kind;
        pt[p].prot = prot;
        pt[p].guard = guard;
    }
}
static int maps, unmaps, fail_map_after = -1;   /* fail_map_after: the map call that fails (once) */

static long f_map(uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off) {
    (void)fd; (void)off;
    if (fail_map_after == 0) { fail_map_after = -1; return C2O_ENOMEM; }
    if (fail_map_after > 0) fail_map_after--;
    if ((prot & ~7u) || ((prot & 2) && (prot & 4))) return C2O_EINVAL;
    if ((flags & C2O_MAP_FIXED) && (flags & C2O_MAP_NOREPLACE)) return C2O_EINVAL;
    if (!(flags & (C2O_MAP_ANON | C2O_MAP_RESERVE))) return C2O_EINVAL;   /* no files here */
    uint64_t size = (len + PG - 1) & ~(PG - 1);
    if (!size || size > TOP) return C2O_EINVAL;
    uint64_t at = addr;
    if (flags & (C2O_MAP_FIXED | C2O_MAP_NOREPLACE)) {
        if (at % PG || at < USER_MIN || at > TOP - size) return C2O_EINVAL;
        if (!range_free(at, size) && (flags & C2O_MAP_NOREPLACE)) return C2O_EEXIST;
    } else if (!at || at % PG || at > TOP - size || at < USER_MIN || !range_free(at, size)) {
        /* the highest free 64 KiB-aligned range */
        uint64_t a = (TOP - size) & ~0xffffull;
        for (;; a -= 0x10000) {
            if (a < USER_MIN) return C2O_ENOMEM;
            if (range_free(a, size)) break;
        }
        at = a;
    }
    maps++;
    set_range(at, size, (flags & C2O_MAP_RESERVE) ? K_RES : K_ANON, (flags & C2O_MAP_RESERVE) ? 0 : (uint8_t)prot,
              (flags & C2O_MAP_GUARD) ? 1 : 0);
    return (long)at;
}
static int f_unmap(uint64_t addr, uint64_t len) {
    uint64_t size = (len + PG - 1) & ~(PG - 1);
    if (!size || addr % PG || addr > TOP - size) return C2O_EINVAL;
    unmaps++;
    set_range(addr, size, K_FREE, 0, 0);
    return 0;
}
static int f_protect(uint64_t addr, uint64_t len, unsigned prot) {
    uint64_t size = (len + PG - 1) & ~(PG - 1);
    if (!size || addr % PG || addr > TOP - size || (prot & ~7u) || ((prot & 2) && (prot & 4))) return C2O_EINVAL;
    for (uint64_t p = addr / PG; p < (addr + size) / PG; p++)
        if (pt[p].kind != K_ANON) return C2O_EINVAL;
    for (uint64_t p = addr / PG; p < (addr + size) / PG; p++) pt[p].prot = (uint8_t)prot;
    return 0;
}
static int same(uint64_t a, uint64_t b) {
    return pt[a].kind == pt[b].kind && pt[a].prot == pt[b].prot && pt[a].guard == pt[b].guard;
}
static int f_query(uint64_t va, struct c2o_vminfo *in) {
    memset(in, 0, sizeof *in);
    if (va >= TOP) return C2O_EINVAL;
    uint64_t p = va / PG, lo = p, hi = p + 1;
    while (lo > 0 && same(lo - 1, p)) lo--;
    while (hi < NPAGES && same(hi, p)) hi++;
    in->start = lo * PG;
    in->end = hi * PG;
    in->kind = pt[p].kind == K_FREE ? C2O_VM_FREE : pt[p].kind == K_RES ? C2O_VM_RESERVED : C2O_VM_ANON;
    in->prot = pt[p].prot;
    in->maxprot = 7;
    in->guard = pt[p].guard;
    return 0;
}
/* uaccess: EL0 permissions apply (copies are unprivileged loads/stores). */
static int user_ok(uint64_t va, uint64_t len, unsigned need) {
    if (va >= TOP || len > TOP - va) return 0;
    for (uint64_t p = va / PG; len && p <= (va + len - 1) / PG; p++)
        if (pt[p].kind != K_ANON || (pt[p].prot & need) != need) return 0;
    return 1;
}
static int f_from(void *dst, uint64_t src, uint64_t len) {
    if (!user_ok(src, len, C2O_PROT_READ)) return -1;
    for (uint64_t i = 0; i < len; i++) {
        uint64_t va = src + i;
        ((uint8_t *)dst)[i] = data[va / PG] ? data[va / PG][va % PG] : 0;
    }
    return 0;
}
static int f_to(uint64_t dst, const void *src, uint64_t len) {
    if (!user_ok(dst, len, C2O_PROT_WRITE)) return -1;
    for (uint64_t i = 0; i < len; i++) page_data((dst + i) / PG)[(dst + i) % PG] = ((const uint8_t *)src)[i];
    return 0;
}
static int live_allocs;
/* Like kmalloc: nothing for a zero-byte request. */
static void *f_alloc(size_t n) {
    if (!n) return NULL;
    live_allocs++;
    return malloc(n);
}
static void f_free(void *p) { if (p) live_allocs--; free(p); }
static const struct nt_vm_ops ops = { f_map, f_unmap, f_protect, f_query, f_from, f_to, f_alloc, f_free };

static void reset(void) {
    for (uint64_t p = 0; p < NPAGES; p++)
        if (data[p]) page_drop(p);
    memset(pt, 0, sizeof *pt * NPAGES);
    used = 0;
}
/* Pages that aren't free, counted (cheap enough at 2M pages). */
static uint64_t used_pages(void) { return used; }

/* ---- hand-written cases ---- */
static struct nt_vm vm;
#define ALLOC(b, s, t, p) (base = (b), size = (s), nt_vm_allocate(&ops, &vm, &base, 0, &size, (t), (p)))
static uint64_t base, size;

static void test_protections(void) {
    unsigned prot;
    int guard;
    CHECK(nt_vm_prot(NT_PAGE_NOACCESS, &prot, &guard) == 0 && prot == 0 && !guard);
    CHECK(nt_vm_prot(NT_PAGE_READONLY, &prot, &guard) == 0 && prot == C2O_PROT_READ);
    CHECK(nt_vm_prot(NT_PAGE_READWRITE, &prot, &guard) == 0 && prot == (C2O_PROT_READ | C2O_PROT_WRITE));
    CHECK(nt_vm_prot(NT_PAGE_EXECUTE, &prot, &guard) == 0 && prot == (C2O_PROT_READ | C2O_PROT_EXEC));
    CHECK(nt_vm_prot(NT_PAGE_EXECUTE_READ | NT_PAGE_GUARD, &prot, &guard) == 0 && guard);
    CHECK(nt_vm_prot(NT_PAGE_READWRITE | NT_PAGE_NOCACHE, &prot, &guard) == 0);
    static const uint32_t bad[] = { 0, NT_PAGE_EXECUTE_READWRITE, NT_PAGE_EXECUTE_WRITECOPY, NT_PAGE_WRITECOPY,
                                    NT_PAGE_READONLY | NT_PAGE_READWRITE, NT_PAGE_NOACCESS | NT_PAGE_GUARD,
                                    NT_PAGE_READWRITE | 0x800, NT_PAGE_READWRITE | NT_PAGE_NOCACHE | NT_PAGE_WRITECOMBINE,
                                    0x3, 0x80000000u };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(nt_vm_prot(bad[i], &prot, &guard) == NT_ST_INVALID_PAGE_PROTECTION);
    /* [MS-ERREF]: STATUS_INVALID_PARAMETER_2 = 0xC00000F0, _6 = 0xC00000F4. */
    CHECK(NT_ST_INVALID_PARAMETER_N(1) == 0xC00000EFu && NT_ST_INVALID_PARAMETER_N(2) == 0xC00000F0u &&
          NT_ST_INVALID_PARAMETER_N(6) == 0xC00000F4u);
    CHECK(nt_vm_page(0, 0) == NT_PAGE_NOACCESS);
    CHECK(nt_vm_page(C2O_PROT_READ, 0) == NT_PAGE_READONLY);
    CHECK(nt_vm_page(C2O_PROT_READ | C2O_PROT_WRITE, 1) == (NT_PAGE_READWRITE | NT_PAGE_GUARD));
    CHECK(nt_vm_page(C2O_PROT_READ | C2O_PROT_EXEC, 0) == NT_PAGE_EXECUTE_READ);
    CHECK(nt_vm_page(C2O_PROT_EXEC, 0) == NT_PAGE_EXECUTE);
}

static void test_calls(void) {
    reset();
    struct nt_mbi m;
    /* Reserve anywhere: 64 KiB aligned, page-rounded size, all reserved. */
    CHECK(ALLOC(0, 0x12345, NT_MEM_RESERVE, NT_PAGE_READWRITE) == 0);
    CHECK(base && !(base & 0xffff) && size == 0x13000);
    uint64_t r = base;
    CHECK(nt_vm_query(&ops, &vm, r + 0x5000, &m) == 0);
    CHECK(m.base_address == r + 0x5000 && m.allocation_base == r && m.state == NT_MEM_RESERVE &&
          m.region_size == 0x13000 - 0x5000 && m.type == NT_MEM_PRIVATE && m.allocation_protect == NT_PAGE_READWRITE &&
          m.protect == 0);
    /* Commit a middle piece: base goes down to a page, end up to one. */
    CHECK(ALLOC(r + 0x2010, 0x1000, NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    CHECK(base == r + 0x2000 && size == 0x2000);
    CHECK(nt_vm_query(&ops, &vm, r + 0x2000, &m) == 0 && m.state == NT_MEM_COMMIT && m.protect == NT_PAGE_READWRITE &&
          m.region_size == 0x2000 && m.allocation_base == r);
    CHECK(nt_vm_query(&ops, &vm, r, &m) == 0 && m.state == NT_MEM_RESERVE && m.region_size == 0x2000);
    /* Committing again over committed + reserved pages keeps the old contents. */
    CHECK(f_to(r + 0x2008, "keep", 4) == 0);
    CHECK(ALLOC(r, 0x13000, NT_MEM_COMMIT, NT_PAGE_READONLY) == 0 && base == r && size == 0x13000);
    char k[4];
    CHECK(f_from(k, r + 0x2008, 4) == 0 && !memcmp(k, "keep", 4));
    CHECK(nt_vm_query(&ops, &vm, r + 0x2000, &m) == 0 && m.protect == NT_PAGE_READWRITE);   /* kept */
    CHECK(nt_vm_query(&ops, &vm, r, &m) == 0 && m.protect == NT_PAGE_READONLY && m.region_size == 0x2000);
    /* Commit outside any reservation, or past its end. */
    CHECK(ALLOC(r + 0x20000, 0x1000, NT_MEM_COMMIT, NT_PAGE_READWRITE) == NT_ST_CONFLICTING_ADDRESSES);
    CHECK(ALLOC(r + 0x12000, 0x2000, NT_MEM_COMMIT, NT_PAGE_READWRITE) == NT_ST_CONFLICTING_ADDRESSES);
    /* Reserve on top of it: conflict; at a free address: taken there, rounded down to 64 KiB. */
    CHECK(ALLOC(r + 0x1000, 0x1000, NT_MEM_RESERVE, NT_PAGE_READWRITE) == NT_ST_CONFLICTING_ADDRESSES);
    CHECK(ALLOC(0x10001234, 0x1000, NT_MEM_RESERVE | NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    CHECK(base == 0x10000000 && size == 0x3000);
    CHECK(f_to(0x10001ff0, "x", 1) == 0);
    /* Protect: old protection back, range page-rounded, only committed pages. */
    uint32_t old = 0;
    base = 0x10000010; size = 0x10;
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READONLY, &old) == 0);
    CHECK(base == 0x10000000 && size == 0x1000 && old == NT_PAGE_READWRITE);
    CHECK(f_to(0x10000000, "x", 1) == -1 && f_to(0x10001000, "x", 1) == 0);
    base = r; size = 0x13000;
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_EXECUTE_READ, &old) == 0 && old == NT_PAGE_READONLY);
    base = 0x10000000; size = 0x1000;
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_EXECUTE_READWRITE, &old) == NT_ST_INVALID_PAGE_PROTECTION);
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READWRITE | NT_PAGE_GUARD, &old) == NT_ST_NOT_SUPPORTED);
    base = 0x10000000; size = 0x4000;          /* runs past the reservation into free pages */
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READWRITE, &old) == NT_ST_CONFLICTING_ADDRESSES);
    base = 0x10000000; size = 0x1000;          /* reserved, not committed */
    CHECK(nt_vm_free(&ops, &vm, &(uint64_t){ 0x10001000 }, &(uint64_t){ 0x1000 }, NT_MEM_DECOMMIT) == 0);
    base = 0x10001000; size = 0x1000;
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READWRITE, &old) == NT_ST_NOT_COMMITTED);
    CHECK(nt_vm_allocate(&ops, &vm, &(uint64_t){ 0x10001000 }, 0, &(uint64_t){ 0x1000 }, NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    base = 0x10000000; size = 0;
    CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READWRITE, &old) == NT_ST_INVALID_PARAMETER_N(3));
    {   /* two committed reservations side by side: one protect may not span both */
        uint64_t p1 = 0x20000000, s1 = 0x10000, p2 = 0x20010000, s2 = 0x10000;
        CHECK(nt_vm_allocate(&ops, &vm, &p1, 0, &s1, NT_MEM_RESERVE | NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
        CHECK(nt_vm_allocate(&ops, &vm, &p2, 0, &s2, NT_MEM_RESERVE | NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
        base = 0x2000f000; size = 0x2000;
        CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READONLY, &old) == NT_ST_CONFLICTING_ADDRESSES);
        base = 0x1ffff000; size = 0x2000;           /* from outside into one */
        f_map(0x1ffff000, 0x1000, C2O_PROT_READ, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0);
        CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READONLY, &old) == NT_ST_CONFLICTING_ADDRESSES);
        base = 0x1ffff000; size = 0x1000;           /* kernel memory outside any allocation: allowed */
        CHECK(nt_vm_protect(&ops, &vm, &base, &size, NT_PAGE_READWRITE, &old) == 0 && old == NT_PAGE_READONLY);
        f_unmap(0x1ffff000, 0x1000);
        base = p1; size = 0;
        CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == 0);
        base = p2; size = 0;
        CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == 0);
    }
    /* Decommit a page, then the rest (size 0 = to the end). */
    base = 0x10001000; size = 0x10;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_DECOMMIT) == 0 && base == 0x10001000 && size == 0x1000);
    CHECK(nt_vm_query(&ops, &vm, 0x10001000, &m) == 0 && m.state == NT_MEM_RESERVE);
    CHECK(f_from(k, 0x10001ff0, 1) == -1);
    base = 0x10000000; size = 0;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_DECOMMIT) == 0 && size == 0x3000);
    /* Release: only at the base, only with size 0. */
    base = 0x10001000; size = 0;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == NT_ST_FREE_VM_NOT_AT_BASE);
    base = 0x10000000; size = 0x2000;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == NT_ST_INVALID_PARAMETER_N(3));
    base = 0x10000000; size = 0;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == 0 && size == 0x3000);
    CHECK(nt_vm_query(&ops, &vm, 0x10000000, &m) == 0 && m.state == NT_MEM_FREE && m.allocation_base == 0);
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == NT_ST_MEMORY_NOT_ALLOCATED);
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE | NT_MEM_DECOMMIT) == NT_ST_INVALID_PARAMETER_N(4));
    /* Commit with no address reserves too. */
    CHECK(ALLOC(0, 0x3000, NT_MEM_COMMIT, NT_PAGE_READWRITE | NT_PAGE_GUARD) == 0 && size == 0x3000);
    CHECK(nt_vm_query(&ops, &vm, base, &m) == 0 && m.state == NT_MEM_COMMIT &&
          m.protect == (NT_PAGE_READWRITE | NT_PAGE_GUARD));
    uint64_t g = base;
    base = g; size = 0;
    CHECK(nt_vm_free(&ops, &vm, &base, &size, NT_MEM_RELEASE) == 0);
    /* Bad arguments. */
    CHECK(ALLOC(0, 0x1000, 0, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(5));
    CHECK(ALLOC(0, 0x1000, NT_MEM_COMMIT | NT_MEM_RELEASE, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(5));
    CHECK(ALLOC(0, 0, NT_MEM_COMMIT, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(4));
    CHECK(ALLOC(0, 0x1000, NT_MEM_COMMIT, NT_PAGE_EXECUTE_READWRITE) == NT_ST_INVALID_PAGE_PROTECTION);
    CHECK(ALLOC(USER_TOP - 0x1000, 0x2000, NT_MEM_RESERVE, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(2));
    CHECK(ALLOC(0, USER_TOP + 1, NT_MEM_RESERVE, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(4));
    base = 0; size = 0x1000;
    CHECK(nt_vm_allocate(&ops, &vm, &base, 4, &size, NT_MEM_COMMIT, NT_PAGE_READWRITE) == NT_ST_INVALID_PARAMETER_N(3));
    CHECK(nt_vm_query(&ops, &vm, USER_TOP, &m) == NT_ST_INVALID_PARAMETER_N(2));
    /* Out of memory part way through a commit: nothing of it stays. */
    CHECK(ALLOC(0, 0x10000, NT_MEM_RESERVE, NT_PAGE_READWRITE) == 0);
    uint64_t h = base;
    CHECK(ALLOC(h + 0x1000, 0x1000, NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    CHECK(ALLOC(h + 0x3000, 0x1000, NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    fail_map_after = 1;                        /* the second reserved piece fails */
    CHECK(ALLOC(h, 0x6000, NT_MEM_COMMIT, NT_PAGE_READONLY) == NT_ST_NO_MEMORY);
    fail_map_after = -1;
    CHECK(pt[h / PG].kind == K_RES && pt[h / PG + 1].kind == K_ANON && pt[h / PG + 2].kind == K_RES &&
          pt[h / PG + 3].kind == K_ANON && pt[h / PG + 4].kind == K_RES);
    fail_map_after = 1;                        /* reserve works, commit fails: no reservation left */
    uint64_t before = used_pages();
    uint32_t n0 = vm.n;
    CHECK(ALLOC(0, 0x4000, NT_MEM_RESERVE | NT_MEM_COMMIT, NT_PAGE_READWRITE) == NT_ST_NO_MEMORY);
    fail_map_after = -1;
    CHECK(used_pages() == before && vm.n == n0);
    /* A kernel-mapped region next to an allocation, same attributes: the
     * query's run stops at the allocation. */
    CHECK(f_map(0x30000000, 0x10000, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0) == 0x30000000);
    base = 0x30010000; size = 0x10000;
    CHECK(nt_vm_allocate(&ops, &vm, &base, 0, &size, NT_MEM_RESERVE | NT_MEM_COMMIT, NT_PAGE_READWRITE) == 0);
    struct nt_mbi q;
    CHECK(nt_vm_query(&ops, &vm, 0x30008000, &q) == 0 && q.region_size == 0x8000 && q.allocation_base == 0x30000000);
    /* The list refuses overlaps and empty ranges. */
    CHECK(nt_vm_add(&ops, &vm, 0x30018000, 0x1000, NT_MEM_PRIVATE, 4, 0) == -1);
    CHECK(nt_vm_add(&ops, &vm, 0x3000f000, 0x2000, NT_MEM_PRIVATE, 4, 0) == -1);
    CHECK(nt_vm_add(&ops, &vm, 0x30020000, 0, NT_MEM_PRIVATE, 4, 0) == -1);
    CHECK(nt_vm_add(&ops, &vm, 0x30020000, 0x1000, NT_MEM_PRIVATE, 4, 0) == 0);
    nt_vm_clear(&ops, &vm);
    CHECK(live_allocs == 0);
}

/* ---- random operations against an independent page model ---- */
static uint64_t rng = 0x243f6a8885a308d3ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

#define MLO 0x40000000ull                  /* the model's window: 16 MiB at 1 GiB */
#define MPAGES 4096
struct mpage { uint8_t state; uint32_t prot; uint64_t abase; uint32_t aprot; };
static struct mpage mp[MPAGES];
static struct mpage *M(uint64_t va) { return &mp[(va - MLO) / PG]; }
static int in_win(uint64_t lo, uint64_t hi) { return lo >= MLO && hi <= MLO + MPAGES * PG && lo < hi; }

static void test_random(int rounds) {
    reset();
    memset(mp, 0, sizeof mp);
    for (int i = 0; i < MPAGES; i++) mp[i].state = 0;
    /* Fill everything outside the window so kernel picks land inside it. */
    set_range(USER_MIN, MLO - USER_MIN, K_RES, 0, 0);
    set_range(MLO + MPAGES * PG, TOP - (MLO + MPAGES * PG), K_RES, 0, 0);
    static const uint32_t prots[] = { NT_PAGE_NOACCESS, NT_PAGE_READONLY, NT_PAGE_READWRITE, NT_PAGE_EXECUTE_READ };
    int ok = 0;
    for (int it = 0; it < rounds; it++) {
        uint64_t b = MLO + (rnd() % (MPAGES + 16)) * PG - 8 * PG + (rnd() % 4 == 0 ? rnd() % PG : 0);
        uint64_t s = rnd() % 3 == 0 ? (rnd() % 64 + 1) * PG : rnd() % (8 * PG) + 1;
        uint32_t pr = prots[rnd() % 4];
        unsigned op = rnd() % 6;
        uint64_t ob = b, os = s;
        uint32_t st, old;
        if (op == 0 || op == 1) {             /* reserve (+commit) at b, or anywhere */
            uint32_t type = NT_MEM_RESERVE | (op == 1 ? NT_MEM_COMMIT : 0);
            int anywhere = rnd() % 3 == 0;
            if (anywhere) ob = 0;
            st = nt_vm_allocate(&ops, &vm, &ob, 0, &os, type, pr);
            uint64_t lo = anywhere ? 0 : (b & ~0xffffull), hi = (b + s + PG - 1) & ~(PG - 1);
            if (st == 0) {
                CHECK(in_win(ob, ob + os) && !(ob & 0xffff));
                if (lo) CHECK(ob == lo && ob + os == hi);
                for (uint64_t va = ob; va < ob + os; va += PG) {
                    CHECK(M(va)->state == 0);
                    *M(va) = (struct mpage){ (uint8_t)(op == 1 ? 2 : 1), op == 1 ? pr : 0, ob, pr };
                }
                ok++;
            } else if (lo && in_win(lo, hi)) {
                int any = 0;
                for (uint64_t va = lo; va < hi; va += PG) any |= M(va)->state != 0;
                CHECK(any && st == NT_ST_CONFLICTING_ADDRESSES);
            }
        } else if (op == 2) {                 /* commit at b */
            st = nt_vm_allocate(&ops, &vm, &ob, 0, &os, NT_MEM_COMMIT, pr);
            uint64_t lo = b & ~(PG - 1), hi = (b + s + PG - 1) & ~(PG - 1);
            int good = in_win(lo, hi) && M(lo)->state;
            for (uint64_t va = lo; good && va < hi; va += PG) good = M(va)->state && M(va)->abase == M(lo)->abase;
            CHECK(good == (st == 0));
            if (st == 0)
                for (uint64_t va = lo; va < hi; va += PG)
                    if (M(va)->state == 1) { M(va)->state = 2; M(va)->prot = pr; }
        } else if (op == 3) {                 /* decommit (size 0: to the end) */
            int whole = rnd() % 4 == 0;
            if (whole) os = 0;
            st = nt_vm_free(&ops, &vm, &ob, &os, NT_MEM_DECOMMIT);
            if (in_win(b, b + 1) && M(b)->state) {
                uint64_t ab = M(b)->abase, aend = ab;
                while (aend < MLO + MPAGES * PG && M(aend)->state && M(aend)->abase == ab) aend += PG;
                uint64_t lo = b & ~(PG - 1), hi = whole ? aend : ((b + s + PG - 1) & ~(PG - 1));
                CHECK((st == 0) == (hi <= aend));
                if (st == 0) {
                    if (!(ob == lo && ob + os == hi))
                        printf("decommit b=%llx s=%llx whole=%d -> %llx+%llx lo=%llx hi=%llx ab=%llx aend=%llx\n",
                               (unsigned long long)b, (unsigned long long)s, whole, (unsigned long long)ob,
                               (unsigned long long)os, (unsigned long long)lo, (unsigned long long)hi,
                               (unsigned long long)ab, (unsigned long long)aend);
                    CHECK(ob == lo && ob + os == hi);
                    for (uint64_t va = lo; va < hi; va += PG) { M(va)->state = 1; M(va)->prot = 0; }
                } else {
                    CHECK(st == NT_ST_MEMORY_NOT_ALLOCATED);
                }
            } else {
                CHECK(st == NT_ST_MEMORY_NOT_ALLOCATED);
            }
        } else if (op == 4) {                 /* release */
            st = nt_vm_free(&ops, &vm, &ob, &(uint64_t){ 0 }, NT_MEM_RELEASE);
            if (in_win(b, b + 1) && M(b)->state && M(b)->abase == b) {
                CHECK(st == 0);
                for (uint64_t va = b; va < MLO + MPAGES * PG && M(va)->state && M(va)->abase == b; va += PG)
                    *M(va) = (struct mpage){ 0, 0, 0, 0 };
            } else {
                CHECK(st == (in_win(b, b + 1) && M(b)->state ? NT_ST_FREE_VM_NOT_AT_BASE : NT_ST_MEMORY_NOT_ALLOCATED));
            }
        } else {                              /* protect */
            st = nt_vm_protect(&ops, &vm, &ob, &os, pr, &old);
            uint64_t lo = b & ~(PG - 1), hi = (b + s + PG - 1) & ~(PG - 1);
            int good = in_win(lo, hi);
            for (uint64_t va = lo; good && va < hi; va += PG) good = M(va)->state == 2 && M(va)->abase == M(lo)->abase;
            CHECK(good == (st == 0));
            if (st == 0) {
                CHECK(old == M(lo)->prot);
                for (uint64_t va = lo; va < hi; va += PG) M(va)->prot = pr;
            }
        }
        /* Compare a few pages' MEMORY_BASIC_INFORMATION with the model. */
        for (int k = 0; k < 4; k++) {
            uint64_t va = MLO + (rnd() % MPAGES) * PG;
            struct nt_mbi m;
            CHECK(nt_vm_query(&ops, &vm, va, &m) == 0);
            static const uint32_t st_of[] = { NT_MEM_FREE, NT_MEM_RESERVE, NT_MEM_COMMIT };
            CHECK(m.state == st_of[M(va)->state]);
            if (M(va)->state) CHECK(m.allocation_base == M(va)->abase && m.allocation_protect == M(va)->aprot);
            if (M(va)->state == 2) CHECK(m.protect == M(va)->prot);
            /* the run it reports has one state */
            uint64_t end = va + m.region_size;
            CHECK(end > va);
            if (end > MLO + MPAGES * PG) end = MLO + MPAGES * PG;
            for (uint64_t p = va; p < end; p += PG)
                CHECK(M(p)->state == M(va)->state && M(p)->abase == M(va)->abase &&
                      (M(va)->state != 2 || M(p)->prot == M(va)->prot));
        }
    }
    printf("ntvm random: %d operations, %d allocations made, %u live\n", rounds, ok, vm.n);
    nt_vm_clear(&ops, &vm);
    CHECK(live_allocs == 0);
}

/* ---- the map-image call ---- */
static uint8_t *read_file(const char *path, size_t *len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *b = malloc(n ? (size_t)n : 1);
    if (fread(b, 1, (size_t)n, fp) != (size_t)n) { free(b); b = NULL; }
    fclose(fp);
    *len = (size_t)n;
    return b;
}
struct mfile { const uint8_t *b; size_t len; };
static int m_read(void *ctx, uint64_t off, uint64_t dst, uint64_t len) {
    struct mfile *m = ctx;
    if (off > m->len || len > m->len - off) return -1;
    return f_to(dst, m->b + off, len);
}
static uint32_t map_file(const uint8_t *b, size_t len, uint64_t *at, uint64_t *sz) {
    struct mfile m = { b, len };
    struct nt_file f = { len, &m, m_read };
    return nt_map_image(&ops, &vm, &f, at, sz);
}

/* The mapped image must equal pe_map + pe_relocate for its place, the
 * header's ImageBase must say where it is, and every page must have its
 * section's protection (headers and gaps read-only). */
static int image_matches(const uint8_t *file, size_t len, uint64_t at) {
    struct pe_image im;
    if (pe_parse(file, len, &im)) return 0;
    uint8_t *v = malloc(im.size_of_image), *got = malloc(im.size_of_image);
    int rm = pe_map(file, len, &im, v, im.size_of_image), rr = rm || at == im.image_base ? 0 : pe_relocate(v, im.size_of_image, &im, at);
    /* At its own base nothing is relocated, so the table isn't looked at
     * (W1's exec path does the same). */
    int ok = rm == PE_OK && rr == PE_OK;
    if (!ok) printf("oracle: map %d reloc %d (at %llx base %llx)\n", rm, rr, (unsigned long long)at,
                    (unsigned long long)im.image_base);
    if (ok && at != im.image_base) {
        uint32_t lf = (uint32_t)v[0x3c] | (uint32_t)v[0x3d] << 8 | (uint32_t)v[0x3e] << 16 | (uint32_t)v[0x3f] << 24;
        for (int i = 0; i < 8; i++) v[lf + 48 + i] = (uint8_t)(at >> (8 * i));
    }
    for (uint64_t i = 0; ok && i < im.size_of_image; i++) {
        uint64_t va = at + i;
        got[i] = data[va / PG] ? data[va / PG][va % PG] : 0;
    }
    if (ok && memcmp(v, got, im.size_of_image)) {
        uint64_t i = 0;
        while (v[i] == got[i]) i++;
        printf("image differs at +%llx (at %llx, base %llx): %02x vs %02x\n", (unsigned long long)i, (unsigned long long)at,
               (unsigned long long)im.image_base, v[i], got[i]);
        ok = 0;
    }
    for (uint64_t p = 0; ok && p < im.size_of_image; p += PG) {
        unsigned want = C2O_PROT_READ;
        for (unsigned s = 0; s < im.nsections; s++)
            if (p >= im.sec[s].rva && p < im.sec[s].rva + ((im.sec[s].vsize + PG - 1) & ~(PG - 1))) want = im.sec[s].prot;
        ok = pt[(at + p) / PG].kind == K_ANON && pt[(at + p) / PG].prot == want;
        if (!ok) printf("page +%llx kind %d prot %d want %u\n", (unsigned long long)p, pt[(at + p) / PG].kind,
                        pt[(at + p) / PG].prot, want);
    }
    free(v);
    free(got);
    return ok;
}

static void test_map_real(const char *name) {
#ifdef WIN_DIR
    char path[512];
    snprintf(path, sizeof path, "%s/%s", WIN_DIR, name);
    size_t len;
    uint8_t *f = read_file(path, &len);
    CHECK(f != NULL);
    if (!f) return;
    reset();
    struct pe_image im;
    CHECK(pe_parse(f, len, &im) == PE_OK);
    uint64_t a1, s1, a2, s2;
    CHECK(map_file(f, len, &a1, &s1) == 0);
    CHECK(a1 == im.image_base && s1 == im.size_of_image && image_matches(f, len, a1));
    /* Its place is taken now: the second copy moves (64 KiB aligned). */
    if (!pe_movable(&im)) {                     /* it stays at its base or isn't mapped */
        CHECK(map_file(f, len, &a2, &s2) == NT_ST_CONFLICTING_ADDRESSES);
        CHECK(nt_unmap_image(&ops, &vm, a1) == 0 && used_pages() == 0);
        nt_vm_clear(&ops, &vm);
        free(f);
        CHECK(live_allocs == 0);
        return;
    }
    CHECK(map_file(f, len, &a2, &s2) == 0);
    CHECK(a2 != a1 && !(a2 & 0xffff) && image_matches(f, len, a2));
    struct nt_mbi m;
    CHECK(nt_vm_query(&ops, &vm, a2 + PG, &m) == 0 && m.type == NT_MEM_IMAGE && m.allocation_base == a2 &&
          m.state == NT_MEM_COMMIT);
    /* Not freeable as private memory; unmapped by base only. */
    uint64_t b = a2, z = 0;
    CHECK(nt_vm_free(&ops, &vm, &b, &z, NT_MEM_RELEASE) == NT_ST_INVALID_PARAMETER_N(2));
    CHECK(nt_unmap_image(&ops, &vm, a2 + PG) == NT_ST_NOT_MAPPED_VIEW);
    CHECK(nt_unmap_image(&ops, &vm, a2) == 0 && range_free(a2, s2));
    CHECK(nt_unmap_image(&ops, &vm, a2) == NT_ST_NOT_MAPPED_VIEW);
    CHECK(nt_unmap_image(&ops, &vm, a1) == 0);
    CHECK(used_pages() == 0 && vm.n == 0);
    /* Pinned images (the program, ntdll) can't be unmapped. */
    CHECK(nt_vm_add(&ops, &vm, 0x140000000ull, 0x10000, NT_MEM_IMAGE, NT_PAGE_EXECUTE_WRITECOPY, 1) == 0);
    CHECK(nt_unmap_image(&ops, &vm, 0x140000000ull) == NT_ST_NOT_MAPPED_VIEW);
    nt_vm_clear(&ops, &vm);
    /* Every place an out-of-memory can hit leaves nothing behind. */
    for (int k = 0; k < 12; k++) {
        fail_map_after = k;
        uint32_t st = map_file(f, len, &a1, &s1);
        fail_map_after = -1;
        if (st == 0) { CHECK(image_matches(f, len, a1)); nt_unmap_image(&ops, &vm, a1); }
        CHECK(used_pages() == 0 && vm.n == 0);
    }
    /* With relocations stripped and the base taken: refused. */
    f_map(im.image_base, 0x1000, 0, C2O_MAP_RESERVE | C2O_MAP_NOREPLACE, -1, 0);
    uint8_t *g = malloc(len);
    memcpy(g, f, len);
    uint32_t lf = (uint32_t)g[0x3c] | (uint32_t)g[0x3d] << 8;
    g[lf + 4 + 18] |= 1;                       /* IMAGE_FILE_RELOCS_STRIPPED */
    CHECK(map_file(g, len, &a1, &s1) == NT_ST_CONFLICTING_ADDRESSES);
    CHECK(used_pages() == 1);
    free(g);
    nt_vm_clear(&ops, &vm);
    nt_vm_clear(&ops, &vm);
    free(f);
    CHECK(live_allocs == 0);
#else
    (void)name;
#endif
}

static void test_map_refusals(void) {
#ifdef WIN_DIR
    reset();
    size_t len;
    uint8_t *f = read_file(WIN_DIR "/hello.exe", &len);   /* a program, not a DLL */
    CHECK(f != NULL);
    uint64_t a, s;
    if (f) CHECK(map_file(f, len, &a, &s) == NT_ST_INVALID_IMAGE_FORMAT);
    if (f) CHECK(map_file(f, 100, &a, &s) == NT_ST_INVALID_IMAGE_FORMAT);   /* cut short */
    CHECK(map_file((const uint8_t *)"MZ", 2, &a, &s) == NT_ST_INVALID_IMAGE_FORMAT);
    CHECK(map_file((const uint8_t *)"", 0, &a, &s) == NT_ST_INVALID_IMAGE_FORMAT);
    CHECK(used_pages() == 0 && vm.n == 0 && live_allocs == 0);
    free(f);
#endif
}

/* Damaged DLLs: refused with nothing left behind, or mapped exactly. */
static void fuzz_map(const char *name, int rounds) {
#ifdef WIN_DIR
    char path[512];
    snprintf(path, sizeof path, "%s/%s", WIN_DIR, name);
    size_t len;
    uint8_t *src = read_file(path, &len);
    CHECK(src != NULL);
    if (!src) return;
    reset();
    int mapped = 0;
    for (int i = 0; i < rounds; i++) {
        size_t n = rnd() % 8 == 0 ? rnd() % (len + 1) : len;
        uint8_t *f = malloc(n ? n : 1);
        memcpy(f, src, n);
        int edits = 1 + (int)(rnd() % 6);
        for (int k = 0; k < edits && n; k++) {
            size_t at = rnd() % 2 ? rnd() % (n < 0x400 ? n : 0x400) : rnd() % n;
            if (rnd() % 3 == 0 && at + 4 <= n) {
                static const uint32_t v[] = { 0, 1, 0xffffffffu, 0x1000, 0x2000, 0x10000, 0x7fffffff };
                uint32_t x = v[rnd() % 7];
                memcpy(f + at, &x, 4);
            } else {
                f[at] ^= (uint8_t)(1u << (rnd() % 8));
            }
        }
        /* Sometimes the preferred place is taken, so the image must move. */
        int block = rnd() % 2;
        if (block) f_map(0x180000000ull, 0x10000, 0, C2O_MAP_RESERVE | C2O_MAP_NOREPLACE, -1, 0);
        uint64_t before = used_pages(), a, s;
        uint32_t st = map_file(f, n, &a, &s);
        if (st == 0) {
            mapped++;
            CHECK(image_matches(f, n, a));
            CHECK(nt_unmap_image(&ops, &vm, a) == 0);
        }
        nt_vm_clear(&ops, &vm);
        CHECK(used_pages() == before && live_allocs == 0);
        if (block) f_unmap(0x180000000ull, 0x10000);
        free(f);
    }
    printf("ntvm map fuzz %s: %d damaged copies, %d mapped\n", name, rounds, mapped);
    free(src);
#else
    (void)name; (void)rounds;
#endif
}

int main(void) {
    pt = calloc(NPAGES, sizeof *pt);
    data = calloc(NPAGES, sizeof *data);
    test_protections();
    test_calls();
    test_random(30000);
    test_map_refusals();
    test_map_real("testdll.dll");
    test_map_real("delaydll.dll");
    test_map_real("hybrid-x.dll");
    {   /* w2fwd.dll has no relocations at all but says DYNAMIC_BASE: it must be movable */
        size_t n;
        uint8_t *f = read_file(WIN_DIR "/w2/w2fwd.dll", &n);
        struct pe_image im;
        CHECK(f && pe_parse(f, n, &im) == PE_OK && !im.dir[PE_DIR_BASERELOC].size && pe_movable(&im));
        free(f);
    }
    test_map_real("w2/w2fwd.dll");                /* no relocations at all, DYNAMIC_BASE: moves as it is */
    test_map_real("w2/w2tls.dll");
    test_map_real("w2/w2base.dll");
    fuzz_map("testdll.dll", 6000);
    reset();
    free(pt);
    free(data);
    CHECK_DONE("ntvm");
}
