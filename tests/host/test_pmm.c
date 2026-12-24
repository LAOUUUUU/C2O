/* Host tests for the physical page allocator (kernel/mm/pmm.c). "Physical
 * memory" is a malloc'd arena; addresses are real pointers, as they are in
 * the kernel while RAM is identity-mapped. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "pmm.h"

#define MiB (1024ull * 1024)
#define PG  PAGE_SIZE

static uint8_t *arena;
static uint64_t A;   /* arena base as an address */

static int overlaps(uint64_t a, uint64_t n, uint64_t b, uint64_t m) { return a < b + m && b < a + n; }

int main(void) {
    arena = aligned_alloc(4 * MiB, 32 * MiB);
    A = (uint64_t)(uintptr_t)arena;

    /* --- one range, two reserved pieces (one not page-aligned) --- */
    struct mem_range ram[] = { { A, 32 * MiB } };
    struct mem_range res[] = { { A + 1 * MiB, 64 * 1024 }, { A + 5 * MiB + 100, 10 } };
    CHECK(pmm_init(ram, 1, res, 2, 0, ~0ull) == 0);
    uint64_t total = pmm_total_pages(), start_free = pmm_free_pages();
    CHECK(total == 32 * MiB / PG);
    /* 16 + 1 reserved pages, plus the metadata (1 byte per page = 2 pages). */
    CHECK(start_free == total - 16 - 1 - pmm_meta_bytes() / PG);
    CHECK(pmm_meta_bytes() == 2 * PG);

    /* --- alignment of every order --- */
    for (unsigned k = 0; k <= PMM_MAX_ORDER; k++) {
        uint64_t p = pmm_alloc(k);
        CHECK(p && p % ((uint64_t)PG << k) == 0);
        CHECK(pmm_free(p, k) == 0);
    }
    CHECK(pmm_alloc(PMM_MAX_ORDER + 1) == 0);
    CHECK(pmm_free_pages() == start_free);

    /* --- reserved pages handed over later (the unpacked initfs) --- */
    CHECK(pmm_give(A + 1 * MiB, 32 * 1024 + 1) == 0);          /* not whole pages */
    CHECK(pmm_give(A + 1 * MiB + 8, PG) == 0);
    CHECK(pmm_give(A + 1 * MiB, 0) == 0);
    CHECK(pmm_give(A + 1 * MiB + 48 * 1024, 32 * 1024) == 0);  /* half of it is free already */
    CHECK(pmm_give(A + 32 * MiB, PG) == 0);                    /* past the end */
    CHECK(pmm_give(A - PG, PG) == 0);
    CHECK(pmm_give(A + 1 * MiB, ~0ull & ~(PG - 1)) == 0);      /* wraps */
    for (uint64_t p = A; p < A + 32 * MiB; p += PG) {          /* the allocator's own table never goes */
        if (overlaps(p, PG, res[0].base, res[0].size) || overlaps(p, PG, res[1].base, res[1].size)) continue;
        CHECK(pmm_give(p, PG) == 0);
    }
    CHECK(pmm_free_pages() == start_free);
    memset(arena + 1 * MiB, 0xa5, 64 * 1024);
    CHECK(pmm_give(A + 1 * MiB, 32 * 1024) == 8);
    CHECK(pmm_give(A + 1 * MiB, 32 * 1024) == 0);              /* once */
    CHECK(pmm_free_pages() == start_free + 8 && pmm_total_pages() == total);
    CHECK(pmm_give(A + 1 * MiB + 32 * 1024, 32 * 1024) == 8);
    uint64_t whole = pmm_alloc(PMM_MAX_ORDER);                 /* joined with its neighbours */
    CHECK(whole && pmm_free(whole, PMM_MAX_ORDER) == 0);
    CHECK(pmm_init(ram, 1, res, 2, 0, ~0ull) == 0 && pmm_free_pages() == start_free);

    /* --- exhaust one page at a time: every page distinct and allowed --- */
    static uint64_t got[32 * 256];
    size_t n = 0;
    for (uint64_t p; (p = pmm_alloc(0)) != 0; n++) {
        got[n] = p;
        CHECK(p >= A && p + PG <= A + 32 * MiB);
        CHECK(!overlaps(p, PG, res[0].base, res[0].size));
        CHECK(!overlaps(p, PG, res[1].base, res[1].size));
        *(uint64_t *)(uintptr_t)p = p;            /* the page is really ours */
    }
    CHECK(n == start_free);
    CHECK(pmm_free_pages() == 0);
    int dup = 0;
    for (size_t i = 0; i < n; i++)
        if (*(uint64_t *)(uintptr_t)got[i] != got[i]) dup++;   /* two owners would clash */
    CHECK(dup == 0);
    for (size_t i = 0; i < n; i++) CHECK(pmm_free(got[i], 0) == 0);
    CHECK(pmm_free_pages() == start_free);

    /* Free pages merge back: the 4 MiB blocks without a reserved page in
     * them (32 MiB = 8 blocks; blocks 0 and 1 hold metadata and reserves). */
    int big = 0;
    uint64_t blocks[8];
    while ((blocks[big] = pmm_alloc(PMM_MAX_ORDER)) != 0) big++;
    CHECK(big == 6);
    for (int i = 0; i < big; i++) pmm_free(blocks[i], PMM_MAX_ORDER);

    /* --- bad frees are refused and change nothing --- */
    uint64_t two = pmm_alloc(1);
    CHECK(pmm_free(two + PG, 0) == -1);          /* middle of a block */
    CHECK(pmm_free(two, 0) == -1);               /* wrong order */
    CHECK(pmm_free(two + 1, 1) == -1);           /* not page aligned */
    CHECK(pmm_free(res[0].base, 0) == -1);       /* reserved */
    CHECK(pmm_free(A + 64 * MiB, 0) == -1);      /* outside RAM */
    CHECK(pmm_free(two, 1) == 0);
    CHECK(pmm_free(two, 1) == -1);               /* double free */
    CHECK(pmm_free_pages() == start_free);

    /* --- random stress: blocks never overlap, contents survive --- */
    struct { uint64_t p; unsigned k; } live[512];
    int nlive = 0;
    srand(7);
    for (int i = 0; i < 20000; i++) {
        if (nlive < 512 && (nlive == 0 || rand() % 3)) {
            unsigned k = (unsigned)(rand() % (PMM_MAX_ORDER + 1));
            uint64_t p = pmm_alloc(k);
            if (!p) continue;
            for (uint64_t q = 0; q < (PG << k); q += PG) *(uint64_t *)(uintptr_t)(p + q) = p ^ q;
            live[nlive].p = p;
            live[nlive++].k = k;
        } else {
            int j = rand() % nlive;
            uint64_t p = live[j].p;
            unsigned k = live[j].k;
            for (uint64_t q = 0; q < (PG << k); q += PG)
                if (*(uint64_t *)(uintptr_t)(p + q) != (p ^ q)) { CHECK(!"block contents changed"); break; }
            CHECK(pmm_free(p, k) == 0);
            live[j] = live[--nlive];
        }
    }
    while (nlive) { nlive--; pmm_free(live[nlive].p, live[nlive].k); }
    CHECK(pmm_free_pages() == start_free);

    /* --- two ranges with a hole, edges not page-aligned --- */
    struct mem_range ram2[] = { { A + 100, 8 * MiB - 100 }, { A + 16 * MiB, 8 * MiB + 50 } };
    CHECK(pmm_init(ram2, 2, NULL, 0, 0, ~0ull) == 0);
    uint64_t free2 = pmm_free_pages();
    CHECK(free2 == (8 * MiB / PG - 1) + 8 * MiB / PG - pmm_meta_bytes() / PG);
    n = 0;
    for (uint64_t p; (p = pmm_alloc(0)) != 0; n++) {
        CHECK(!overlaps(p, PG, A + 8 * MiB, 8 * MiB));   /* never in the hole */
        CHECK(p >= A + PG);                              /* never the cut first page */
        CHECK(p + PG <= A + 24 * MiB);
    }
    CHECK(n == free2);

    /* --- ranges that wrap past 2^64 are cut, never wrapped to page 0 --- */
    struct mem_range wrap[] = { { ~0ull - 0x7ff, 0x2000 } };
    CHECK(pmm_init(wrap, 1, NULL, 0, 0, ~0ull) == -1);
    /* A reserved "rest of memory" (size ~0) reserves the rest, not nothing. */
    struct mem_range rest[] = { { A + 16 * MiB, ~0ull } };
    CHECK(pmm_init(ram, 1, rest, 1, 0, ~0ull) == 0);
    CHECK(pmm_free_pages() == 16 * MiB / PG - pmm_meta_bytes() / PG);
    for (uint64_t p; (p = pmm_alloc(0)) != 0;) CHECK(p < A + 16 * MiB);

    /* --- metadata skips a free run too small for it --- */
    struct mem_range gap[] = { { A + PG, PG } };   /* page 0 free, page 1 not */
    CHECK(pmm_init(ram, 1, gap, 1, 0, ~0ull) == 0);
    CHECK(pmm_free_pages() == 32 * MiB / PG - 1 - pmm_meta_bytes() / PG);

    /* --- RAM above a limit is held back until released --- */
    CHECK(pmm_init(ram, 1, NULL, 0, 0, A + 8 * MiB) == 0);
    uint64_t low = pmm_free_pages();
    CHECK(low == 8 * MiB / PG - pmm_meta_bytes() / PG);
    for (uint64_t p; (p = pmm_alloc(0)) != 0;) CHECK(p < A + 8 * MiB);
    CHECK(pmm_release_held() == 24 * MiB / PG);
    CHECK(pmm_free_pages() == 24 * MiB / PG);
    CHECK(pmm_alloc(PMM_MAX_ORDER) >= A + 8 * MiB);
    CHECK(pmm_release_held() == 0);   /* only once */

    /* --- nothing usable --- */
    struct mem_range tiny[] = { { A + 10, 100 } };
    CHECK(pmm_init(tiny, 1, NULL, 0, 0, ~0ull) == -1);
    CHECK(pmm_init(ram, 1, ram, 1, 0, ~0ull) == -1);   /* all of it reserved */

    free(arena);
    CHECK_DONE("pmm");
}
