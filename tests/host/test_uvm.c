/* Host tests for the user address space (kernel/mm/uvm.c): the region list
 * against a brute-force model, W^X, placement, the kernel's copies into a
 * space being built, and that every page comes back. Page "physical"
 * addresses are real pointers (va_offset 0). Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "kmalloc.h"
#include "pmm.h"
#include "uvm.h"

#define MiB (1024ull * 1024)
#define PAGE 0x1000ull

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void test_basics(void) {
    uint64_t free0 = pmm_free_pages();
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    uint64_t va;
    CHECK(uvm_find_free(&vm, 0x10000, 0x10000, USER_MIN, USER_IMAGE_TOP, &va) == 0 && va == USER_IMAGE_TOP - 0x10000);
    CHECK(uvm_find_free(&vm, 0, 0x10000, USER_MIN, USER_IMAGE_TOP, &va) == -1);
    CHECK(uvm_find_free(&vm, 0x1000, 0x3000, USER_MIN, USER_IMAGE_TOP, &va) == -1);   /* align not a power of two */
    CHECK(uvm_find_free(&vm, USER_IMAGE_TOP, 0x1000, USER_MIN, USER_IMAGE_TOP, &va) == -1);   /* too big */

    /* W^X, ranges, maxprot. */
    CHECK(uvm_map_anon(&vm, 0x400000, 0x2000, SEG_W | SEG_X, 0) == -1);
    CHECK(uvm_map_anon(&vm, 0x400000, 0x2000, SEG_R | SEG_W | SEG_X, 0) == -1);
    CHECK(uvm_map_anon(&vm, 0x400000, 0x2000, SEG_W, SEG_R) == -1);           /* beyond maxprot */
    CHECK(uvm_map_anon(&vm, 0x400000, 0x2000, 8, 0) == -1);                   /* unknown bit */
    CHECK(uvm_map_anon(&vm, 0x400800, 0x2000, SEG_R, 0) == -1);               /* unaligned */
    CHECK(uvm_map_anon(&vm, 0x400000, 0x1800, SEG_R, 0) == -1);
    CHECK(uvm_map_anon(&vm, 0x400000, 0, SEG_R, 0) == -1);
    CHECK(uvm_map_anon(&vm, 0x1000, 0x1000, SEG_R, 0) == -1);                 /* under USER_MIN */
    CHECK(uvm_map_anon(&vm, USER_TOP - 0x1000, 0x2000, SEG_R, 0) == -1);      /* past USER_TOP */
    CHECK(uvm_map_anon(&vm, ~0ull - 0xfff, 0x2000, SEG_R, 0) == -1);          /* wraps */
    CHECK(vm.n == 0 && vm.pages == 0 && pmm_free_pages() == free0 - 1);       /* only the root table */

    CHECK(uvm_map_anon(&vm, 0x400000, 0x2000, SEG_X, SEG_R | SEG_X) == 0);    /* R implied */
    CHECK(uvm_map_anon(&vm, 0x402000, 0x3000, SEG_W, 0) == 0);
    CHECK(vm.n == 2 && vm.pages == 5);
    CHECK(uvm_map_anon(&vm, 0x404000, 0x2000, SEG_R, 0) == -1);               /* overlaps */
    CHECK(uvm_map_anon(&vm, 0x3ff000, 0x2000, SEG_R, 0) == -1);
    const struct uvm_region *r = uvm_find(&vm, 0x401fff);
    CHECK(r && r->start == 0x400000 && r->end == 0x402000 && r->prot == (SEG_R | SEG_X) &&
          r->maxprot == (SEG_R | SEG_X) && r->kind == UVM_ANON);
    r = uvm_find(&vm, 0x402000);
    CHECK(r && r->maxprot == (SEG_R | SEG_W | SEG_X));
    CHECK(uvm_find(&vm, 0x405000) == 0 && uvm_find(&vm, 0x3fffff) == 0);

    /* The page tables say the same. */
    uint64_t pa, fl;
    CHECK(pt_translate(&vm.pt, 0x401000, &pa, &fl) == 0 && fl == (PT_R | PT_X | PT_U));
    CHECK(pt_translate(&vm.pt, 0x404000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    CHECK(uvm_executable(&vm, 0x400000) && uvm_executable(&vm, 0x401ffc) && !uvm_executable(&vm, 0x402000));
    CHECK(!uvm_executable(&vm, 0x405000) && !uvm_executable(&vm, ~0ull));

    /* Fresh pages are zero; the kernel writes code pages too; a range with
     * a hole copies nothing. */
    uint8_t buf[0x3000];
    CHECK(uvm_peek(&vm, 0x400000, buf, sizeof buf) == 0);
    int zero = 1;
    for (size_t i = 0; i < sizeof buf; i++) zero &= !buf[i];
    CHECK(zero);
    char msg[] = "across code and data";
    CHECK(uvm_poke(&vm, 0x401ff8, msg, sizeof msg) == 0);
    char back[sizeof msg] = { 0 };
    CHECK(uvm_peek(&vm, 0x401ff8, back, sizeof back) == 0 && !memcmp(back, msg, sizeof msg));
    CHECK(uvm_poke(&vm, 0x404ff0, msg, sizeof msg) == -1);                    /* runs into the hole */
    CHECK(uvm_peek(&vm, 0x404ff0, back, 0x10) == 0);
    memset(back, 0, sizeof back);
    CHECK(uvm_peek(&vm, 0x404ff8, back, sizeof back) == -1 && back[0] == 0);
    CHECK(uvm_poke(&vm, 0x3ffff8, msg, 16) == -1);
    CHECK(uvm_poke(&vm, 0x400000, msg, 0) == 0);
    CHECK(uvm_peek(&vm, USER_TOP - 8, back, 16) == -1);

    /* Reservations: a guard from 0, nothing maps into it; free checks. */
    CHECK(uvm_reserve(&vm, 0, 0x100000, UVM_GUARD) == 0);
    CHECK(uvm_reserve(&vm, 0x0f0000, 0x20000, UVM_GUARD) == -1);              /* overlaps it */
    CHECK(uvm_reserve(&vm, 0x500000, 0x10000, 7) == -1);                      /* unknown kind */
    CHECK(uvm_reserve(&vm, 0x500000, 0x10000, UVM_RESERVED) == 0);
    CHECK(uvm_map_anon(&vm, 0x500000, 0x1000, SEG_R, 0) == -1);
    CHECK(uvm_map_anon(&vm, 0x50000, 0x1000, SEG_R, 0) == -1);
    r = uvm_find(&vm, 0);
    CHECK(r && r->kind == UVM_GUARD && r->prot == 0 && r->maxprot == 0);
    r = uvm_find(&vm, 0x50ffff);
    CHECK(r && r->kind == UVM_RESERVED && r->prot == 0);
    CHECK(uvm_is_free(&vm, 0x510000, 0x520000, USER_MIN, USER_TOP));
    CHECK(!uvm_is_free(&vm, 0x4ff000, 0x501000, USER_MIN, USER_TOP));
    CHECK(!uvm_is_free(&vm, 0x510000, 0x510000, USER_MIN, USER_TOP));          /* empty */
    CHECK(!uvm_is_free(&vm, 0x510000, 0x520000, 0x511000, USER_TOP));          /* below lo */
    CHECK(uvm_find_free(&vm, 0x10000, 0x10000, USER_MIN, 0x510000, &va) == 0 && va == 0x4f0000);
    CHECK(uvm_find_free(&vm, 0x10000, 0x10000, USER_MIN, 0x400000, &va) == 0 && va == 0x3f0000);
    CHECK(uvm_find_free(&vm, 0x10000, 0x10000, 0x400000, 0x410000, &va) == -1);   /* 0xb000 gap */
    CHECK(uvm_find_free(&vm, 0xb000, 0x1000, 0x400000, 0x410000, &va) == 0 && va == 0x405000);
    CHECK(uvm_find_free(&vm, 0x2000, 0x1000, 0x400000, 0x405000, &va) == -1);     /* all taken */

    uvm_destroy(&vm);
    CHECK(pmm_free_pages() == free0);
    CHECK(vm.n == 0 && vm.r == 0 && vm.pt.root == 0);
}

/* Out of memory half way: nothing is left behind. */
static void test_oom(void) {
    uint64_t free0 = pmm_free_pages();
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    uint64_t big = (free0 + 16) * PAGE;
    CHECK(uvm_map_anon(&vm, 0x10000000, big, SEG_W, 0) == -1);
    CHECK(vm.n == 0 && vm.pages == 0);
    CHECK(uvm_map_anon(&vm, 0x10000000, 0x4000, SEG_W, 0) == 0);              /* still usable */
    uvm_destroy(&vm);
    CHECK(pmm_free_pages() == free0);
}

/* Random reservations against a model: find_free must give the highest
 * aligned start that fits, is_free must agree with brute force. */
#define SLOTS 256                          /* model: 256 pages of 64 KiB from BASE */
#define BASE 0x10000000ull
#define UNIT 0x10000ull
static void test_model(void) {
    for (int round = 0; round < 200; round++) {
        struct uvm vm;
        CHECK(uvm_init(&vm, 0) == 0);
        uint8_t used[SLOTS] = { 0 };
        for (int k = 0; k < 40; k++) {
            int a = (int)(rnd() % SLOTS), n = 1 + (int)(rnd() % 8);
            if (a + n > SLOTS) n = SLOTS - a;
            int free_ = 1;
            for (int i = a; i < a + n; i++) free_ &= !used[i];
            uint64_t s = BASE + (uint64_t)a * UNIT, e = s + (uint64_t)n * UNIT;
            CHECK(uvm_is_free(&vm, s, e, 0, USER_TOP) == free_);
            int r = uvm_reserve(&vm, s, e - s, rnd() % 2 ? UVM_GUARD : UVM_RESERVED);
            CHECK((r == 0) == free_);
            if (!r)
                for (int i = a; i < a + n; i++) used[i] = 1;
        }
        for (int i = 0; i + 1 < vm.n; i++) CHECK(vm.r[i].end <= vm.r[i + 1].start);
        for (int q = 0; q < 50; q++) {
            int n = 1 + (int)(rnd() % 6), al = 1 << (rnd() % 3);   /* align 1, 2 or 4 units */
            int want = -1;
            for (int s = SLOTS - n; s >= 0 && want < 0; s--) {
                if (s % al) continue;
                int ok = 1;
                for (int i = s; i < s + n; i++) ok &= !used[i];
                if (ok) want = s;
            }
            uint64_t va;
            int r = uvm_find_free(&vm, (uint64_t)n * UNIT, (uint64_t)al * UNIT, BASE, BASE + SLOTS * UNIT, &va);
            CHECK((r == 0) == (want >= 0));
            if (!r && want >= 0) CHECK(va == BASE + (uint64_t)want * UNIT);
        }
        for (int s = 0; s < SLOTS; s++) {
            const struct uvm_region *r = uvm_find(&vm, BASE + (uint64_t)s * UNIT + 0x123);
            CHECK((r != 0) == used[s]);
        }
        uvm_destroy(&vm);
    }
}

/* The list grows past its first allocation and keeps order. */
static void test_many(void) {
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    int ok = 1;
    for (int i = 0; i < UVM_MAX_REGIONS; i++)   /* back to front: every insert shifts the list */
        ok &= uvm_reserve(&vm, 0x100000000ull + (uint64_t)(UVM_MAX_REGIONS - 1 - i) * 0x2000, 0x1000, UVM_GUARD) == 0;
    CHECK(ok && vm.n == UVM_MAX_REGIONS);
    CHECK(uvm_reserve(&vm, 0x200000000ull, 0x1000, UVM_GUARD) == -1);   /* the cap */
    for (int i = 0; i + 1 < vm.n; i++) ok &= vm.r[i].start < vm.r[i + 1].start;
    CHECK(ok);
    uvm_destroy(&vm);
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 16 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 16 * MiB } };
    CHECK(pmm_init(ram, 1, NULL, 0, 0, ~0ull) == 0);
    test_basics();
    test_oom();
    test_model();
    test_many();
    CHECK_DONE("uvm");
}
