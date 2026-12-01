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
    CHECK(vm.n == 2 && vm.pages == 0);                                        /* K8b: pages come on first touch */
    CHECK(uvm_map_anon(&vm, 0x404000, 0x2000, SEG_R, 0) == -1);               /* overlaps */
    CHECK(uvm_map_anon(&vm, 0x3ff000, 0x2000, SEG_R, 0) == -1);
    const struct uvm_region *r = uvm_find(&vm, 0x401fff);
    CHECK(r && r->start == 0x400000 && r->end == 0x402000 && r->prot == (SEG_R | SEG_X) &&
          r->maxprot == (SEG_R | SEG_X) && r->kind == UVM_ANON);
    r = uvm_find(&vm, 0x402000);
    CHECK(r && r->maxprot == (SEG_R | SEG_W | SEG_X));
    CHECK(uvm_find(&vm, 0x405000) == 0 && uvm_find(&vm, 0x3fffff) == 0);

    /* Pages appear on first touch, with the region's permissions. */
    uint64_t pa, fl;
    CHECK(pt_translate(&vm.pt, 0x401000, &pa, &fl) == -1);
    CHECK(uvm_fault(&vm, 0x401234, UVM_EXEC) == 0 && vm.pages == 1);
    CHECK(pt_translate(&vm.pt, 0x401000, &pa, &fl) == 0 && fl == (PT_R | PT_X | PT_U));
    CHECK(uvm_fault(&vm, 0x401000, UVM_READ) == 0 && vm.pages == 1);        /* already there */
    CHECK(uvm_fault(&vm, 0x400000, UVM_WRITE) == -1 && vm.pages == 1);     /* code isn't writable */
    CHECK(uvm_fault(&vm, 0x404000, UVM_EXEC) == -1);                        /* data isn't executable */
    CHECK(uvm_fault(&vm, 0x404000, UVM_WRITE) == 0 && vm.pages == 2);
    CHECK(pt_translate(&vm.pt, 0x404000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    CHECK(uvm_fault(&vm, 0x405000, UVM_READ) == -1 && uvm_fault(&vm, ~0ull, UVM_READ) == -1);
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

/* More than memory: the region costs nothing until touched; a copy that
 * runs out copies nothing; unmapping gives every page back. */
static void test_oom(void) {
    uint64_t free0 = pmm_free_pages();
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    uint64_t big = (free0 + 16) * PAGE;
    CHECK(uvm_map_anon(&vm, 0x10000000, big, SEG_W, 0) == 0 && vm.pages == 0);
    CHECK(pmm_free_pages() >= free0 - 4);                                     /* tables and the list only */
    static uint8_t src[64 * 4096];
    memset(src, 0x5a, sizeof src);
    uint64_t at = 0x10000000;
    int r = 0;
    while (!r && at < 0x10000000 + big) { r = uvm_poke(&vm, at, src, sizeof src); at += sizeof src; }
    CHECK(r == -1);                                                           /* memory ran out */
    CHECK(uvm_unmap(&vm, 0x10000000, big) == 0 && vm.pages == 0 && vm.n == 0);
    CHECK(uvm_map_anon(&vm, 0x10000000, 0x4000, SEG_W, 0) == 0);              /* still usable */
    uvm_destroy(&vm);
    CHECK(pmm_free_pages() == free0);
}

/* K8b: unmap and protect split regions; never W+X; guard regions stay. */
static void test_unmap_protect(void) {
    uint64_t free0 = pmm_free_pages();
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    uvm_set_asid(&vm, 7);   /* live: TLB maintenance runs (a no-op on the host) */
    CHECK(uvm_map_anon(&vm, 0x1000000, 0x10000, SEG_W, 0) == 0);
    static uint8_t buf[0x10000];
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(i * 7);
    CHECK(uvm_poke(&vm, 0x1000000, buf, sizeof buf) == 0 && vm.pages == 16);
    /* A hole in the middle: three pieces become two, the pages there go. */
    CHECK(uvm_unmap(&vm, 0x1004000, 0x2000) == 0 && vm.n == 2 && vm.pages == 14);
    CHECK(uvm_find(&vm, 0x1004000) == 0 && uvm_find(&vm, 0x1005fff) == 0);
    CHECK(uvm_find(&vm, 0x1003fff)->end == 0x1004000 && uvm_find(&vm, 0x1006000)->start == 0x1006000);
    uint8_t got[16];
    CHECK(uvm_peek(&vm, 0x1006000, got, 16) == 0 && !memcmp(got, buf + 0x6000, 16));   /* data kept */
    CHECK(uvm_unmap(&vm, 0x1004000, 0x2000) == 0);                           /* nothing there: fine */
    CHECK(uvm_unmap(&vm, 0x1004800, 0x1000) == -1 && uvm_unmap(&vm, 0, 0) == -1);
    /* Protect: W+X never, maxprot kept, gaps refused, nothing half done. */
    CHECK(uvm_protect(&vm, 0x1000000, 0x2000, SEG_W | SEG_X) == -1);
    CHECK(uvm_protect(&vm, 0x1000000, 0x8000, SEG_R) == -1 && vm.n == 2);   /* crosses the hole */
    CHECK(uvm_protect(&vm, 0x1001000, 0x1000, SEG_X) == 0 && vm.n == 4);
    uint64_t pa, fl;
    CHECK(pt_translate(&vm.pt, 0x1001000, &pa, &fl) == 0 && fl == (PT_R | PT_X | PT_U));
    CHECK(pt_translate(&vm.pt, 0x1000000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    CHECK(pt_translate(&vm.pt, 0x1002000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    CHECK(uvm_peek(&vm, 0x1001000, got, 16) == 0 && !memcmp(got, buf + 0x1000, 16));    /* same page */
    CHECK(uvm_executable(&vm, 0x1001000) && !uvm_executable(&vm, 0x1002000));
    CHECK(uvm_protect(&vm, 0x1001000, 0x1000, SEG_W) == 0);                  /* back to RW */
    CHECK(pt_translate(&vm.pt, 0x1001000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    CHECK(uvm_protect(&vm, 0x1001000, 0x1000, 0) == 0);                      /* no access */
    CHECK(pt_translate(&vm.pt, 0x1001000, &pa, &fl) == 0 && fl == (PT_R | PT_UNONE));
    CHECK(uvm_fault(&vm, 0x1001000, UVM_READ) == -1);
    CHECK(uvm_peek(&vm, 0x1001000, got, 16) == 0 && !memcmp(got, buf + 0x1000, 16));    /* the kernel still can */
    /* maxprot: a code region can't become writable. */
    CHECK(uvm_map_anon(&vm, 0x2000000, 0x2000, SEG_X, SEG_R | SEG_X) == 0);
    CHECK(uvm_protect(&vm, 0x2000000, 0x2000, SEG_W) == -1);
    CHECK(uvm_protect(&vm, 0x2000000, 0x2000, SEG_R) == 0);
    /* Guard regions can't be unmapped or protected; reservations can go. */
    CHECK(uvm_reserve(&vm, 0x3000000, 0x10000, UVM_GUARD) == 0);
    CHECK(uvm_unmap(&vm, 0x2ff0000, 0x20000) == -1 && uvm_find(&vm, 0x2001000));
    CHECK(uvm_protect(&vm, 0x3000000, 0x1000, SEG_R) == -1);
    CHECK(uvm_reserve(&vm, 0x4000000, 0x10000, UVM_RESERVED) == 0);
    CHECK(uvm_protect(&vm, 0x4000000, 0x1000, SEG_R) == -1);                 /* not committed */
    CHECK(uvm_fault(&vm, 0x4000000, UVM_READ) == -1 && uvm_fault(&vm, 0x3000000, UVM_READ) == -1);
    CHECK(uvm_unmap(&vm, 0x4004000, 0x4000) == 0 && uvm_find(&vm, 0x4003fff) && !uvm_find(&vm, 0x4004000));
    uvm_destroy(&vm);
    CHECK(pmm_free_pages() == free0);
}

/* K8b: one-shot guard pages, and a guard on top of a reservation moving
 * down as it is touched (a stack growing). */
static void test_guard(void) {
    uint64_t free0 = pmm_free_pages();
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    CHECK(uvm_reserve(&vm, 0x5000000, 0x4000, UVM_RESERVED) == 0);
    CHECK(uvm_map_anon(&vm, 0x5004000, 0x2000, SEG_W, SEG_R | SEG_W) == 0);
    CHECK(uvm_guard(&vm, 0x5004000, 0x1000) == 0);
    CHECK(uvm_guard(&vm, 0x5000000, 0x1000) == -1);                          /* reserved: not committed */
    CHECK(!uvm_executable(&vm, 0x5004000));
    uint8_t got[8] = { 1 };
    CHECK(uvm_peek(&vm, 0x5004000, got, 8) == 0 && vm.guard_hits == 0);    /* the kernel doesn't trip it */
    uint64_t pa, fl;
    CHECK(pt_translate(&vm.pt, 0x5004000, &pa, &fl) == 0 && fl == (PT_R | PT_UNONE));
    CHECK(uvm_fault(&vm, 0x5004008, UVM_WRITE) == 0 && vm.guard_hits == 1);
    CHECK(pt_translate(&vm.pt, 0x5004000, &pa, &fl) == 0 && fl == (PT_R | PT_W | PT_U));
    const struct uvm_region *r = uvm_find(&vm, 0x5003000);
    CHECK(r && r->kind == UVM_ANON && r->start == 0x5003000 && r->end == 0x5004000 && (r->flags & UVM_F_GUARDPG));
    CHECK(uvm_find(&vm, 0x5002fff)->kind == UVM_RESERVED && uvm_find(&vm, 0x5002fff)->end == 0x5003000);
    for (uint64_t a = 0x5003000; a >= 0x5000000; a -= 0x1000) CHECK(uvm_fault(&vm, a, UVM_READ) == 0);
    CHECK(vm.guard_hits == 5);
    CHECK(uvm_fault(&vm, 0x4fff000, UVM_READ) == -1);                        /* the reservation is used up */
    r = uvm_find(&vm, 0x5000000);
    CHECK(r && r->kind == UVM_ANON && !(r->flags & UVM_F_GUARDPG));
    /* A stack growing 2,500 pages by guard hits (more than the region cap
     * would allow without merging): the regions stay few. */
    CHECK(uvm_reserve(&vm, 0x10000000, 2500 * 4096ull, UVM_RESERVED) == 0);
    CHECK(uvm_map_anon(&vm, 0x10000000 + 2500 * 4096ull, 0x1000, SEG_W, SEG_R | SEG_W) == 0);
    CHECK(uvm_guard(&vm, 0x10000000 + 2500 * 4096ull, 0x1000) == 0);
    int nbefore = vm.n, ok = 1;
    uint64_t hits0 = vm.guard_hits;
    for (uint64_t a = 0x10000000 + 2500 * 4096ull; a >= 0x10000000 + 4096; a -= 4096) ok &= uvm_fault(&vm, a, UVM_WRITE) == 0;
    CHECK(ok && vm.n <= nbefore + 1 && vm.guard_hits == hits0 + 2500);
    CHECK(uvm_unmap(&vm, 0x10000000, 2501 * 4096ull) == 0);
    hits0 = vm.guard_hits;
    /* A guard in the middle of a region: only that page changes. */
    CHECK(uvm_map_anon(&vm, 0x6000000, 0x3000, SEG_W, 0) == 0 && uvm_guard(&vm, 0x6001000, 0x1000) == 0);
    CHECK(uvm_fault(&vm, 0x6001000, UVM_READ) == 0 && vm.guard_hits == hits0 + 1);
    CHECK(!(uvm_find(&vm, 0x6001000)->flags & UVM_F_GUARDPG) && !uvm_find(&vm, 0x6000fff)->flags);
    uvm_destroy(&vm);
    CHECK(pmm_free_pages() == free0);
}

/* K8b: private file mappings through fake file operations. */
static uint8_t file_data[0x2800];
static int refs;
static uint64_t fail_off = ~0ull;
static long fake_read(void *f, uint64_t off, void *buf, uint64_t n) {
    CHECK(f == file_data);
    if (off == fail_off) return -5;   /* an I/O error */
    if (off >= sizeof file_data) return 0;
    if (n > sizeof file_data - off) n = sizeof file_data - off;
    if (n > 1000) n = 1000;   /* short reads, as a file system may give */
    memcpy(buf, file_data + off, n);
    return (long)n;
}
static void fake_get(void *f) { (void)f; refs++; }
static void fake_put(void *f) { (void)f; refs--; }
static const struct uvm_file_ops fake = { fake_read, fake_get, fake_put };

static void test_file(void) {
    uint64_t free0 = pmm_free_pages();
    for (size_t i = 0; i < sizeof file_data; i++) file_data[i] = (uint8_t)(i * 13 + 1);
    struct uvm vm;
    CHECK(uvm_init(&vm, 0) == 0);
    CHECK(uvm_map_file(&vm, 0x7000000, 0x4000, SEG_R, 0, file_data, 0x1000, 0x1800) == 0 && refs == 1);
    CHECK(uvm_map_file(&vm, 0x8000000, 0x1000, SEG_R, 0, file_data, 0x800, 0x100) == -1);   /* offset not a page */
    static uint8_t got[0x4000];
    CHECK(uvm_peek(&vm, 0x7000000, got, sizeof got) == 0 && vm.pages == 4);
    CHECK(!memcmp(got, file_data + 0x1000, 0x1800));                        /* the file's bytes */
    int zero = 1;
    for (size_t i = 0x1800; i < sizeof got; i++) zero &= !got[i];
    CHECK(zero);                                                              /* zeros after them */
    uint8_t x = 0xee;
    CHECK(uvm_poke(&vm, 0x7000000, &x, 1) == 0 && file_data[0x1000] != 0xee);   /* private */
    /* Split in two: both pieces hold a reference and keep their offsets. */
    CHECK(uvm_unmap(&vm, 0x7001000, 0x1000) == 0 && refs == 2 && vm.n == 2);
    CHECK(uvm_find(&vm, 0x7002000)->foff == 0x3000);
    CHECK(uvm_unmap(&vm, 0x7002000, 0x1000) == 0);                           /* drops the page */
    CHECK(uvm_peek(&vm, 0x7002000, got, 0x1000) == -1);
    CHECK(uvm_map_file(&vm, 0x7002000, 0x1000, SEG_R, 0, file_data, 0x2000, 0x1000) == 0);
    CHECK(uvm_fault(&vm, 0x7002000, UVM_READ) == 0);
    CHECK(uvm_peek(&vm, 0x7002000, got, 0x1000) == 0 && !memcmp(got, file_data + 0x2000, 0x800));
    CHECK(got[0x800] == 0);                                                   /* the file ends there */
    /* Only fsize bytes of the file: pages past them are zeros even where
     * the file has more. */
    CHECK(uvm_map_file(&vm, 0x9000000, 0x3000, SEG_R, 0, file_data, 0, 0x800) == 0);
    CHECK(uvm_peek(&vm, 0x9000000, got, 0x3000) == 0 && !memcmp(got, file_data, 0x800));
    zero = 1;
    for (size_t i = 0x800; i < 0x3000; i++) zero &= !got[i];
    CHECK(zero);
    /* A read error is a fault, not a page of zeros. */
    CHECK(uvm_map_file(&vm, 0xa000000, 0x1000, SEG_R, 0, file_data, 0x1000, 0x1000) == 0);
    fail_off = 0x1000;
    CHECK(uvm_fault(&vm, 0xa000000, UVM_READ) == -1 && uvm_peek(&vm, 0xa000000, got, 8) == -1);
    fail_off = ~0ull;
    CHECK(uvm_fault(&vm, 0xa000000, UVM_READ) == 0);
    uvm_destroy(&vm);
    CHECK(refs == 0 && pmm_free_pages() == free0);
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

/* K8b: random map/reserve/unmap/protect/touch against a page model. */
#define MP 96
struct mp { uint8_t kind, prot, max, present; };
static void test_ops_model(void) {
    uint64_t free0 = pmm_free_pages();
    for (int round = 0; round < 300; round++) {
        struct uvm vm;
        CHECK(uvm_init(&vm, 0) == 0);
        uvm_set_asid(&vm, 3);
        struct mp m[MP];
        memset(m, 0, sizeof m);
        for (int k = 0; k < 60; k++) {
            int a = (int)(rnd() % MP), n = 1 + (int)(rnd() % 12);
            if (a + n > MP) n = MP - a;
            uint64_t va = BASE + (uint64_t)a * PAGE, sz = (uint64_t)n * PAGE;
            int op = (int)(rnd() % 5), free_ = 1, guard = 0, comm = 1;
            for (int i = a; i < a + n; i++) {
                free_ &= !m[i].kind;
                guard |= m[i].kind == UVM_GUARD;
                comm &= m[i].kind == UVM_ANON;
            }
            unsigned prot = (unsigned)(rnd() % 4) == 0 ? 0 : (rnd() % 2 ? SEG_R | SEG_W : SEG_R | SEG_X);
            if (op == 0) {
                unsigned max = rnd() % 3 ? 0 : (prot | SEG_R);
                int r = uvm_map_anon(&vm, va, sz, prot, max);
                CHECK((r == 0) == free_);
                if (!r)
                    for (int i = a; i < a + n; i++)
                        m[i] = (struct mp){ UVM_ANON, (uint8_t)(prot ? prot : 0), (uint8_t)(max ? max : 7), 0 };
            } else if (op == 1) {
                int kind = rnd() % 2 ? UVM_GUARD : UVM_RESERVED;
                int r = uvm_reserve(&vm, va, sz, kind);
                CHECK((r == 0) == free_);
                if (!r)
                    for (int i = a; i < a + n; i++) m[i] = (struct mp){ (uint8_t)kind, 0, 0, 0 };
            } else if (op == 2) {
                int r = uvm_unmap(&vm, va, sz);
                CHECK((r == 0) == !guard);
                if (!r)
                    for (int i = a; i < a + n; i++) m[i] = (struct mp){ 0, 0, 0, 0 };
            } else if (op == 3) {
                int ok = comm;
                unsigned want = prot ? prot | SEG_R : 0;
                for (int i = a; i < a + n && ok; i++) ok = !(want & ~m[i].max);
                int r = uvm_protect(&vm, va, sz, prot);
                CHECK((r == 0) == ok);
                if (!r)
                    for (int i = a; i < a + n; i++) m[i].prot = (uint8_t)want;
            } else {
                int r = uvm_fault(&vm, va, UVM_READ);
                CHECK((r == 0) == (m[a].kind == UVM_ANON && m[a].prot != 0));
                if (!r) m[a].present = 1;
            }
            for (int i = 0; i + 1 < vm.n; i++) CHECK(vm.r[i].end <= vm.r[i + 1].start && vm.r[i].start < vm.r[i].end);
        }
        uint64_t present = 0;
        for (int i = 0; i < MP; i++) {
            uint64_t va = BASE + (uint64_t)i * PAGE, pa, fl;
            const struct uvm_region *r = uvm_find(&vm, va);
            CHECK((r ? r->kind : 0) == m[i].kind);
            if (r && m[i].kind == UVM_ANON) CHECK(r->prot == m[i].prot);
            int mapped = pt_translate(&vm.pt, va, &pa, &fl) == 0;
            CHECK(mapped == m[i].present || (mapped && m[i].kind == UVM_ANON));
            present += (uint64_t)mapped;
            if (mapped) CHECK(m[i].kind == UVM_ANON && (m[i].prot ? (fl & PT_U) && ((fl & PT_X) != 0) == ((m[i].prot & SEG_X) != 0)
                                                                    : (fl & PT_UNONE) != 0));
        }
        CHECK(present == vm.pages);
        uvm_destroy(&vm);
    }
    CHECK(pmm_free_pages() == free0);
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
    CHECK(vm.n == UVM_MAX_REGIONS);
    /* Full, a whole region can still go (no split needed); a split can't. */
    CHECK(uvm_map_anon(&vm, 0x300000000ull, 0x1000, SEG_W, 0) == -1);
    struct uvm vm2;
    CHECK(uvm_init(&vm2, 0) == 0);
    for (int i = 0; i < UVM_MAX_REGIONS; i++)
        uvm_map_anon(&vm2, 0x100000000ull + (uint64_t)i * 0x3000, 0x2000, (unsigned)(i % 2 ? SEG_R : SEG_W), 0);
    CHECK(vm2.n == UVM_MAX_REGIONS);
    CHECK(uvm_unmap(&vm2, 0x100000000ull + 0x3000, 0x1000) == -1);    /* would split */
    CHECK(uvm_unmap(&vm2, 0x100000000ull + 0x3000, 0x2000) == 0 && vm2.n == UVM_MAX_REGIONS - 1);
    uvm_destroy(&vm2);
    for (int i = 0; i + 1 < vm.n; i++) ok &= vm.r[i].start < vm.r[i + 1].start;
    CHECK(ok);
    uvm_destroy(&vm);
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 16 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 16 * MiB } };
    CHECK(pmm_init(ram, 1, NULL, 0, 0, ~0ull) == 0);
    test_basics();
    uvm_set_file_ops(&fake);
    test_oom();
    test_unmap_protect();
    test_guard();
    test_file();
    test_model();
    test_ops_model();
    test_many();
    CHECK_DONE("uvm");
}
