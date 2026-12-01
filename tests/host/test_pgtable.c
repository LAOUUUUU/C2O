/* Host tests for the page-table builder (kernel/mm/pgtable.c). Tables come
 * from the page allocator over a malloc'd arena; table "physical" addresses
 * are real pointers (va_offset 0). The VAs being mapped are kernel ones
 * (0xffff...) and are only ever looked up, never touched. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "pgtable.h"
#include "pmm.h"

#define MiB (1024ull * 1024)
#define KVA 0xffff000040200000ull

static uint64_t alloc_table(void) { return pmm_alloc(0); }
static int freed_pages;
static void free_page(uint64_t pa) { freed_pages++; if (pmm_free(pa, 0)) { CHECK(!"bad free"); } }

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 16 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 16 * MiB } };
    CHECK(pmm_init(ram, 1, NULL, 0, 0, ~0ull) == 0);
    uint64_t start_free = pmm_free_pages();

    struct pgtable pt;
    CHECK(pt_init(&pt, alloc_table, 0) == 0);
    CHECK(pt.root != 0 && pt.root % 4096 == 0);
    uint64_t pa, f;

    /* 4 KiB pages with each permission set. */
    CHECK(pt_map(&pt, KVA, 0x40200000, 0x3000, PT_R | PT_X) == 0);              /* text */
    CHECK(pt_map(&pt, KVA + 0x3000, 0x40203000, 0x1000, PT_R) == 0);            /* rodata */
    CHECK(pt_map(&pt, KVA + 0x4000, 0x40204000, 0x2000, PT_R | PT_W) == 0);     /* data */
    CHECK(pt_translate(&pt, KVA + 0x1234, &pa, &f) == 0 && pa == 0x40201234);
    CHECK(f == (PT_R | PT_X));
    CHECK(pt_translate(&pt, KVA + 0x3008, &pa, &f) == 0 && pa == 0x40203008 && f == PT_R);
    CHECK(pt_translate(&pt, KVA + 0x5ff8, &pa, &f) == 0 && pa == 0x40205ff8 && f == (PT_R | PT_W));
    CHECK(pt_translate(&pt, KVA + 0x6000, &pa, &f) == -1);                       /* not mapped */
    CHECK(pt_translate(&pt, KVA - 0x1000, &pa, &f) == -1);

    /* W^X: writable and executable together is refused. */
    CHECK(pt_map(&pt, KVA + 0x10000, 0x40210000, 0x1000, PT_R | PT_W | PT_X) == -1);

    /* Device memory is never executable. */
    CHECK(pt_map(&pt, 0xffff800009000000ull, 0x09000000, 0x1000, PT_R | PT_W | PT_DEVICE) == 0);
    CHECK(pt_translate(&pt, 0xffff800009000018ull, &pa, &f) == 0 && pa == 0x09000018);
    CHECK(f == (PT_R | PT_W | PT_DEVICE));

    /* Same mapping twice is fine; a different one on top is refused. */
    CHECK(pt_map(&pt, KVA, 0x40200000, 0x1000, PT_R | PT_X) == 0);
    CHECK(pt_map(&pt, KVA, 0x40200000, 0x1000, PT_R | PT_W) == -1);
    CHECK(pt_map(&pt, KVA, 0x50200000, 0x1000, PT_R | PT_X) == -1);

    /* Unaligned or empty requests are refused. */
    CHECK(pt_map(&pt, KVA + 0x100, 0x40200100, 0x1000, PT_R) == -1);
    CHECK(pt_map(&pt, KVA + 0x20000, 0x40220001, 0x1000, PT_R) == -1);
    CHECK(pt_map(&pt, KVA + 0x20000, 0x40220000, 0, PT_R) == -1);

    /* 2 MiB blocks where allowed and aligned; pages at unaligned edges. */
    uint64_t lin = 0xffff000060000000ull;
    uint64_t before = pmm_free_pages();
    CHECK(pt_map(&pt, lin + 0x1000, 0x60001000, 64 * MiB, PT_R | PT_W | PT_BLOCKS) == 0);
    CHECK(pt_translate(&pt, lin + 0x1000, &pa, &f) == 0 && pa == 0x60001000);
    CHECK(!(f & PT_BLOCKS));                                     /* edge: pages */
    CHECK(pt_translate(&pt, lin + 2 * MiB + 0x1234, &pa, &f) == 0 && pa == 0x60201234);
    CHECK(f == (PT_R | PT_W | PT_BLOCKS));                       /* middle: a block */
    CHECK(pt_translate(&pt, lin + 64 * MiB + 0x800, &pa, &f) == 0 && pa == 0x64000800);
    CHECK(pt_translate(&pt, lin + 64 * MiB + 0x1000, &pa, &f) == -1);   /* just past the end */
    CHECK(before - pmm_free_pages() <= 4);   /* L1, L2 and two L3 tables at most */

    /* A page inside an existing block can't be mapped differently. */
    CHECK(pt_map(&pt, lin + 4 * MiB, 0x70000000, 0x1000, PT_R) == -1);

    /* Blocks where VA and PA differ modulo 1 GiB translate correctly. */
    CHECK(pt_map(&pt, 0xffff800000200000ull, 0x09200000, 2 * MiB, PT_R | PT_W | PT_DEVICE | PT_BLOCKS) == 0);
    CHECK(pt_translate(&pt, 0xffff800000234560ull, &pa, &f) == 0 && pa == 0x09234560);

    /* Raw descriptors against values worked out by hand from the Arm ARM. */
    uint64_t d;
    int lvl;
    CHECK(pt_descriptor(&pt, KVA, &d, &lvl) == 0 && lvl == 3);
    CHECK(d == (0x40200000ull | 0x0040000000000787ull));          /* RX: UXN, AP RO */
    CHECK(pt_descriptor(&pt, KVA + 0x4000, &d, &lvl) == 0);
    CHECK(d == (0x40204000ull | 0x0060000000000707ull));          /* RW: PXN UXN */
    CHECK(pt_descriptor(&pt, 0xffff800009000000ull, &d, &lvl) == 0);
    CHECK(d == (0x09000000ull | 0x0060000000000403ull));          /* device */
    CHECK(pt_descriptor(&pt, lin + 2 * MiB, &d, &lvl) == 0 && lvl == 2);
    CHECK(d == (0x60200000ull | 0x0060000000000705ull));          /* RW block */

    /* Non-canonical VAs and PAs beyond 48 bits are refused. */
    CHECK(pt_map(&pt, 0x0001000000000000ull, 0x1000, 0x1000, PT_R) == -1);
    CHECK(pt_map(&pt, 0xfffe000000000000ull, 0x1000, 0x1000, PT_R) == -1);
    CHECK(pt_map(&pt, 0xffff000000001000ull, 0x0001000000000000ull, 0x1000, PT_R) == -1);

    /* Unmapping pages (thread stacks): the pages go, neighbours stay; a
     * range with an unmapped page or a block in it is refused untouched. */
    uint64_t stk = 0xffff700000008000ull;
    CHECK(pt_map(&pt, stk, 0x41000000, 0x4000, PT_R | PT_W) == 0);
    CHECK(pt_map(&pt, stk + 0x8000, 0x41008000, 0x1000, PT_R | PT_W) == 0);
    CHECK(pt_unmap(&pt, stk + 0x1000, 0x2000) == 0);
    CHECK(pt_translate(&pt, stk + 0x1000, &pa, &f) == -1);
    CHECK(pt_translate(&pt, stk + 0x2ff8, &pa, &f) == -1);
    CHECK(pt_translate(&pt, stk, &pa, &f) == 0 && pa == 0x41000000);
    CHECK(pt_translate(&pt, stk + 0x3000, &pa, &f) == 0 && pa == 0x41003000);
    CHECK(pt_unmap(&pt, stk + 0x2000, 0x2000) == -1);            /* 0x2000 already gone */
    CHECK(pt_translate(&pt, stk + 0x3000, &pa, &f) == 0);        /* untouched */
    CHECK(pt_unmap(&pt, stk + 0x100, 0x1000) == -1);             /* unaligned */
    CHECK(pt_unmap(&pt, stk, 0) == -1);
    CHECK(pt_unmap(&pt, lin + 2 * MiB, 0x1000) == -1);           /* inside a block */
    CHECK(pt_translate(&pt, lin + 2 * MiB, &pa, &f) == 0);
    CHECK(pt_unmap(&pt, stk + 0x6000, 0x1000) == -1);            /* never mapped */
    CHECK(pt_unmap(&pt, stk, 0x1000) == 0 && pt_unmap(&pt, stk + 0x3000, 0x1000) == 0);
    CHECK(pt_map(&pt, stk, 0x42000000, 0x4000, PT_R | PT_W) == 0);   /* reusable */
    CHECK(pt_translate(&pt, stk + 0x2008, &pa, &f) == 0 && pa == 0x42002008);
    CHECK(pt_translate(&pt, stk + 0x8000, &pa, &f) == 0 && pa == 0x41008000);

    /* User pages (K5): EL0 access (AP[1]), not global (nG), never
     * kernel-executable (PXN); PT_X means EL0-executable (UXN clear). */
    uint64_t uva = 0x400000;
    CHECK(pt_map(&pt, uva, 0x43000000, 0x1000, PT_R | PT_X | PT_U) == 0);
    CHECK(pt_map(&pt, uva + 0x1000, 0x43001000, 0x1000, PT_R | PT_U) == 0);
    CHECK(pt_map(&pt, uva + 0x2000, 0x43002000, 0x1000, PT_R | PT_W | PT_U) == 0);
    CHECK(pt_descriptor(&pt, uva, &d, &lvl) == 0 && lvl == 3);
    CHECK(d == (0x43000000ull | 0x0020000000000fc7ull));          /* user RX */
    CHECK(pt_descriptor(&pt, uva + 0x1000, &d, &lvl) == 0);
    CHECK(d == (0x43001000ull | 0x0060000000000fc7ull));          /* user R */
    CHECK(pt_descriptor(&pt, uva + 0x2000, &d, &lvl) == 0);
    CHECK(d == (0x43002000ull | 0x0060000000000f47ull));          /* user RW */
    CHECK(pt_translate(&pt, uva + 0x10, &pa, &f) == 0 && pa == 0x43000010 && f == (PT_R | PT_X | PT_U));
    CHECK(pt_translate(&pt, uva + 0x1010, &pa, &f) == 0 && f == (PT_R | PT_U));
    CHECK(pt_translate(&pt, uva + 0x2010, &pa, &f) == 0 && f == (PT_R | PT_W | PT_U));
    CHECK(pt_translate(&pt, 0x0001000000400000ull, &pa, &f) == -1);   /* non-canonical alias */
    CHECK(pt_map(&pt, uva + 0x3000, 0x43003000, 0x1000, PT_R | PT_W | PT_X | PT_U) == -1);   /* W^X */
    CHECK(pt_map(&pt, uva + 0x3000, 0x09000000, 0x1000, PT_R | PT_W | PT_DEVICE | PT_U) == -1);
    CHECK(pt_map(&pt, uva, 0x43000000, 0x1000, PT_R | PT_X) == -1);   /* kernel view of a user page */

    /* pt_free: an address space with its own pages gives every page back,
     * tables and leaves; without free_leaves only the tables go. */
    {
        uint64_t before_as = pmm_free_pages();
        struct pgtable as;
        CHECK(pt_init(&as, alloc_table, 0) == 0);
        uint64_t vas[] = { 0x400000, 0x401000, 0x7ffffff00000ull - 0x1000, 0x10000, 0x40000000 };
        for (unsigned i = 0; i < sizeof vas / sizeof vas[0]; i++) {
            uint64_t page = pmm_alloc(0);
            CHECK(page && pt_map(&as, vas[i], page, 0x1000, PT_R | PT_W | PT_U) == 0);
        }
        CHECK(pmm_free_pages() < before_as - 5);
        pt_free(&as, free_page, 1);
        CHECK(pmm_free_pages() == before_as);
        CHECK(freed_pages > 5);

        uint64_t keep = pmm_alloc(0);
        uint64_t before_t = pmm_free_pages();
        CHECK(pt_init(&as, alloc_table, 0) == 0);
        CHECK(pt_map(&as, 0x400000, keep, 0x1000, PT_R | PT_U) == 0);
        pt_free(&as, free_page, 0);
        CHECK(pmm_free_pages() == before_t);                     /* tables only */
        CHECK(pmm_free(keep, 0) == 0);                           /* the leaf was kept */

        /* K8 part b: a user-space page EL0 can't touch (PROT_NONE). */
        uint64_t pg = pmm_alloc(0), desc;
        int lvl;
        CHECK(pt_init(&as, alloc_table, 0) == 0);
        CHECK(pt_map(&as, 0x500000, pg, 0x1000, PT_UNONE) == 0);
        CHECK(pt_translate(&as, 0x500000, &pa, &f) == 0 && pa == pg && f == (PT_R | PT_UNONE));
        CHECK(pt_descriptor(&as, 0x500000, &desc, &lvl) == 0);
        CHECK((desc & (1ull << 11)) && !(desc & (1ull << 6)) && (desc & (1ull << 7)));   /* nG, no EL0 access, RO */
        CHECK((desc & (1ull << 53)) && (desc & (1ull << 54)));                           /* never executable */
        CHECK(pt_map(&as, 0x501000, pg, 0x1000, PT_UNONE | PT_U) == -1);
        CHECK(pt_map(&as, 0x501000, pg, 0x1000, PT_UNONE | PT_W) == -1);
        CHECK(pt_map(&as, 0x501000, pg, 0x1000, PT_UNONE | PT_X) == -1);
        /* Tables made ahead: later maps there take no memory. */
        CHECK(pt_prealloc(&as, 0x40000000, 0x600000) == 0);
        uint64_t free_pre = pmm_free_pages();
        uint64_t pg2 = pmm_alloc(0), pg3 = pmm_alloc(0);
        CHECK(pt_map(&as, 0x40000000, pg2, 0x1000, PT_R | PT_U) == 0 && pt_map(&as, 0x405ff000, pg3, 0x1000, PT_R | PT_U) == 0);
        CHECK(pmm_free_pages() == free_pre - 2);                  /* only the two pages themselves */
        CHECK(pt_prealloc(&as, 0x1001, 0x1000) == -1 && pt_prealloc(&as, 0x1000, 0) == -1);
        /* The next present page: absent tables skipped, ends honoured. */
        CHECK(pt_next_page(&as, 0, 1ull << 47) == 0x500000);                /* the UNONE page counts */
        CHECK(pt_next_page(&as, 0x40001000, 1ull << 47) == 0x405ff000);
        CHECK(pt_next_page(&as, 0x405ff000, 0x405ff000) == 0x405ff000);   /* empty range: end */
        CHECK(pt_next_page(&as, 0x405ff001, 1ull << 47) == 0x405ff000);   /* from va's page */
        CHECK(pt_next_page(&as, 0x40600000, 1ull << 47) == 1ull << 47);
        CHECK(pt_next_page(&as, 0x500000, 0x501000) == 0x500000);
        CHECK(pt_next_page(&as, 0x501000, 0x40000000) == 0x40000000);
        pt_free(&as, free_page, 1);
    }

    /* Out of table memory: fails cleanly, and translation still works. */
    while (pmm_alloc(0)) {}
    CHECK(pt_map(&pt, 0xffff100000000000ull, 0x80000000, 0x1000, PT_R) == -1);
    CHECK(pt_translate(&pt, KVA + 0x1234, &pa, &f) == 0 && pa == 0x40201234);

    (void)start_free;
    free(arena);
    CHECK_DONE("pgtable");
}
