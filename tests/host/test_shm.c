/* Host tests for shared-memory objects (kernel/mm/shm.c): create and put
 * against a model, ids never reused, limits per owner and for the
 * machine, zeroed pages, driver-owned pages and their release, and every
 * page back at the end. Page "physical" addresses are real pointers
 * (va_offset 0). Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "kmalloc.h"
#include "pmm.h"
#include "shm.h"
#include <stdarg.h>

/* Kernel code linked into this test reports misuse through panic(); any
 * panic here is a bug. Linux's linker needs the definition even when no
 * test reaches the call. */
void panic(const char *fmt, ...);
void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("panic: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    abort();
}

#define MiB (1024ull * 1024)
#define PAGE 0x1000ull

static uint64_t rng = 0x243f6a8885a308d3ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void test_basics(void) {
    uint64_t free0 = pmm_free_pages(), objs, pages;
    struct shm *o = 0, *o2 = 0;
    CHECK(shm_create(0, 7, &o) == C2O_EINVAL && !o);
    CHECK(shm_create(C2O_SHM_SIZE_MAX + 1, 7, &o) == C2O_EINVAL && !o);
    CHECK(shm_create(~0ull, 7, &o) == C2O_EINVAL && !o);           /* never wraps when rounded */
    CHECK(shm_create(1, 7, &o) == 0 && o);
    CHECK(shm_pages(o) == 1 && shm_owner(o) == 7);
    CHECK(shm_page(o, 0) && shm_page(o, 1) == 0 && shm_page(o, ~0ull) == 0);
    CHECK(shm_create(3 * PAGE + 1, 7, &o2) == 0 && shm_pages(o2) == 4);
    CHECK(shm_id(o2) > shm_id(o));
    /* Every page zeroed and distinct. */
    int zero = 1, distinct = 1;
    for (uint64_t i = 0; i < 4; i++) {
        const uint8_t *k = (const uint8_t *)(uintptr_t)shm_page(o2, i);
        for (uint64_t b = 0; b < PAGE; b++) zero &= !k[b];
        for (uint64_t j = 0; j < i; j++) distinct &= shm_page(o2, i) != shm_page(o2, j);
    }
    CHECK(zero && distinct);
    uint64_t n, bytes;
    shm_usage(7, &n, &bytes);
    CHECK(n == 2 && bytes == 5 * PAGE);
    shm_usage(8, &n, &bytes);
    CHECK(n == 0 && bytes == 0);
    shm_totals(&objs, &pages);
    CHECK(objs == 2 && pages == 5);
    /* References: the object lives until the last one. */
    uint8_t *k = (uint8_t *)(uintptr_t)shm_page(o2, 3);
    k[100] = 0x5a;
    shm_get(o2);
    shm_put(o2);
    CHECK(shm_pages(o2) == 4 && k[100] == 0x5a);
    shm_put(o2);
    shm_put(o);
    shm_totals(&objs, &pages);
    CHECK(objs == 0 && pages == 0);
    shm_usage(7, &n, &bytes);
    CHECK(n == 0 && bytes == 0);
    CHECK(pmm_free_pages() == free0);
    /* A page used again is zero again. */
    CHECK(shm_create(4 * PAGE, 7, &o) == 0);
    zero = 1;
    for (uint64_t i = 0; i < 4; i++) {
        const uint8_t *q = (const uint8_t *)(uintptr_t)shm_page(o, i);
        for (uint64_t b = 0; b < PAGE; b++) zero &= !q[b];
    }
    CHECK(zero);
    uint64_t id = shm_id(o);
    shm_put(o);
    CHECK(shm_create(PAGE, 7, &o) == 0 && shm_id(o) > id);   /* ids never come back */
    shm_put(o);
    CHECK(pmm_free_pages() == free0);
}

static void test_limits(void) {
    uint64_t free0 = pmm_free_pages();
    static struct shm *objs[C2O_SHM_PROC_OBJECTS + 1];
    for (int i = 0; i < C2O_SHM_PROC_OBJECTS; i++) CHECK(shm_create(PAGE, 3, &objs[i]) == 0);
    struct shm *x = 0;
    CHECK(shm_create(PAGE, 3, &x) == C2O_EAGAIN && !x);         /* the owner's object limit */
    CHECK(shm_create(PAGE, 4, &x) == 0);                        /* someone else may */
    shm_put(x);
    CHECK(shm_create(PAGE, 0, &x) == 0);                        /* the kernel isn't limited per owner */
    shm_put(x);
    for (int i = 0; i < C2O_SHM_PROC_OBJECTS; i++) shm_put(objs[i]);
    CHECK(pmm_free_pages() == free0);
}

/* The byte limit: the arena only has 16 MiB, so the per-owner byte limit
 * is lowered for this test (host builds only). */
static void test_bytes(void) {
    uint64_t free0 = pmm_free_pages();
    CHECK(shm_test_limit_bytes(0) == C2O_SHM_PROC_BYTES);
    shm_test_limit_bytes(16 * PAGE);
    struct shm *a = 0, *b = 0, *c = 0;
    CHECK(shm_create(10 * PAGE, 9, &a) == 0);
    CHECK(shm_create(7 * PAGE, 9, &b) == C2O_EAGAIN && !b);    /* 17 pages > 16 */
    CHECK(shm_create(6 * PAGE, 9, &b) == 0);                   /* exactly 16 */
    CHECK(shm_create(1, 9, &c) == C2O_EAGAIN && !c);
    CHECK(shm_create(PAGE, 10, &c) == 0);                      /* per owner */
    shm_put(a);
    CHECK(shm_create(10 * PAGE, 9, &a) == 0);                  /* given back */
    shm_put(a);
    shm_put(b);
    shm_put(c);
    shm_test_limit_bytes(C2O_SHM_PROC_BYTES);
    CHECK(pmm_free_pages() == free0);
}

static void test_nomem(void) {
    uint64_t free0 = pmm_free_pages(), objs, pages;
    struct shm *x = 0;
    CHECK(shm_create(64 * MiB, 0, &x) == C2O_ENOMEM && !x);     /* more than the arena: nothing left */
    CHECK(pmm_free_pages() == free0);
    shm_totals(&objs, &pages);
    CHECK(objs == 0 && pages == 0);
    /* Exhaust the arena with one owner, then free in a random order. */
    struct shm *held[64];
    int nh = 0;
    while (nh < 64 && shm_create(512 * 1024, 0, &held[nh]) == 0) nh++;   /* the kernel: no caps but RAM */
    CHECK(nh > 4 && nh < 64);
    CHECK(shm_create(512 * 1024, 0, &x) == C2O_ENOMEM);
    while (nh) {
        int i = (int)(rnd() % (uint64_t)nh);
        shm_put(held[i]);
        held[i] = held[--nh];
    }
    CHECK(pmm_free_pages() == free0);
}

static int released;
static void *released_arg;
static void on_release(void *arg) {
    released++;
    released_arg = arg;
}

static void test_phys(void) {
    uint64_t free0 = pmm_free_pages(), objs, pages;
    uint64_t pa = pmm_alloc(2);   /* 4 pages, contiguous: a driver's */
    CHECK(pa != 0);
    struct shm *o = 0;
    CHECK(shm_create_phys(pa + 1, 4, on_release, &released, &o) == C2O_EINVAL && !o);   /* unaligned */
    CHECK(shm_create_phys(pa, 0, on_release, &released, &o) == C2O_EINVAL && !o);
    CHECK(shm_create_phys(0, 4, on_release, &released, &o) == C2O_EINVAL && !o);
    CHECK(shm_create_phys(pa, C2O_SHM_SIZE_MAX / PAGE + 1, on_release, 0, &o) == C2O_EINVAL && !o);
    uint8_t *k = (uint8_t *)(uintptr_t)pa;
    k[0] = 0x11;   /* the driver's bytes are kept (not zeroed) */
    CHECK(shm_create_phys(pa, 4, on_release, &released, &o) == 0);
    CHECK(shm_pages(o) == 4 && shm_owner(o) == 0 && k[0] == 0x11);
    for (uint64_t i = 0; i < 4; i++) CHECK(shm_page(o, i) == pa + i * PAGE);
    CHECK(shm_page(o, 4) == 0);
    shm_totals(&objs, &pages);
    CHECK(objs == 1 && pages == 4);
    shm_get(o);
    shm_put(o);
    CHECK(released == 0);
    shm_put(o);
    CHECK(released == 1 && released_arg == &released);
    shm_totals(&objs, &pages);
    CHECK(objs == 0 && pages == 0);
    CHECK(pmm_free(pa, 2) == 0);   /* still the driver's: shm never freed it */
    CHECK(pmm_free_pages() == free0);
}

/* Random create/get/put against a model: usage and totals always match. */
static void test_model(void) {
    uint64_t free0 = pmm_free_pages();
    enum { N = 200 };
    static struct { struct shm *o; int refs, owner; uint64_t pages, id; } m[N];
    int live = 0;
    uint64_t last_id = 0;
    for (int step = 0; step < 20000; step++) {
        int i = (int)(rnd() % N);
        unsigned op = (unsigned)(rnd() % 4);
        if (!m[i].o) {
            if (op == 0) continue;
            uint64_t size = 1 + rnd() % (24 * PAGE);
            int owner = 1 + (int)(rnd() % 5);
            int r = shm_create(size, owner, &m[i].o);
            if (r) {
                CHECK(r == C2O_ENOMEM || r == C2O_EAGAIN);
                m[i].o = 0;
                continue;
            }
            CHECK(shm_id(m[i].o) > last_id);
            last_id = shm_id(m[i].o);
            m[i].refs = 1;
            m[i].owner = owner;
            m[i].pages = (size + PAGE - 1) / PAGE;
            m[i].id = last_id;
            live++;
        } else if (op == 1 && m[i].refs < 5) {
            shm_get(m[i].o);
            m[i].refs++;
        } else {
            CHECK(shm_id(m[i].o) == m[i].id && shm_pages(m[i].o) == m[i].pages);
            shm_put(m[i].o);
            if (!--m[i].refs) {
                m[i].o = 0;
                live--;
            }
        }
        if (step % 97 == 0) {
            uint64_t want_objs[6] = { 0 }, want_bytes[6] = { 0 }, all_pages = 0;
            for (int k = 0; k < N; k++)
                if (m[k].o) {
                    want_objs[m[k].owner]++;
                    want_bytes[m[k].owner] += m[k].pages * PAGE;
                    all_pages += m[k].pages;
                }
            for (int w = 1; w < 6; w++) {
                uint64_t n, b;
                shm_usage(w, &n, &b);
                CHECK(n == want_objs[w] && b == want_bytes[w]);
            }
            uint64_t to, tp;
            shm_totals(&to, &tp);
            CHECK(to == (uint64_t)live && tp == all_pages);
        }
    }
    for (int i = 0; i < N; i++)
        while (m[i].o && m[i].refs--) shm_put(m[i].o);
    uint64_t to, tp;
    shm_totals(&to, &tp);
    CHECK(to == 0 && tp == 0);
    CHECK(pmm_free_pages() == free0);
}

/* The machine's table: processes' objects stop SHM_KERNEL_SLOTS short of
 * full, the kernel's at SHM_MAX_OBJECTS. */
static void test_table_full(void) {
    uint64_t free0 = pmm_free_pages();
    static struct shm *o[SHM_MAX_OBJECTS + 1];
    int n = 0;
    for (int owner = 1; n < SHM_MAX_OBJECTS - SHM_KERNEL_SLOTS; owner++)
        for (int k = 0; k < C2O_SHM_PROC_OBJECTS && n < SHM_MAX_OBJECTS - SHM_KERNEL_SLOTS; k++)
            CHECK(shm_create(PAGE, owner, &o[n++]) == 0);
    struct shm *x = 0;
    CHECK(shm_create(PAGE, 999, &x) == C2O_EAGAIN && !x);       /* the rest is the kernel's */
    uint64_t pa = pmm_alloc(0);
    while (n < SHM_MAX_OBJECTS) CHECK(shm_create_phys(pa, 1, 0, 0, &o[n++]) == 0);
    CHECK(shm_create_phys(pa, 1, 0, 0, &x) == C2O_EAGAIN && !x);
    CHECK(shm_create(PAGE, 0, &x) == C2O_EAGAIN && !x);
    shm_put(o[17]);
    CHECK(shm_create(PAGE, 0, &o[17]) == 0);   /* a freed slot is used again */
    for (int i = 0; i < n; i++) shm_put(o[i]);
    pmm_free(pa, 0);
    CHECK(pmm_free_pages() == free0);
}

/* All processes' objects together: at most half the RAM. */
static void test_global(void) {
    uint64_t free0 = pmm_free_pages(), half = pmm_total_pages() / 2, held_pages = 0;
    struct shm *o[64];
    int n = 0;
    while (n < 64 && shm_create(128 * PAGE, 100 + n, &o[n]) == 0) held_pages += 128, n++;
    CHECK(n < 64 && held_pages <= half && held_pages + 128 > half);
    struct shm *x = 0;
    CHECK(shm_create(128 * PAGE, 999, &x) == C2O_EAGAIN && !x);   /* a fresh owner too */
    CHECK(shm_create(128 * PAGE, 0, &x) == 0);                   /* the kernel isn't counted */
    shm_put(x);
    while (n) shm_put(o[--n]);
    CHECK(pmm_free_pages() == free0);
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 16 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 16 * MiB } };
    CHECK(pmm_init(ram, 1, NULL, 0, 0, ~0ull) == 0);
    test_basics();
    test_limits();
    test_bytes();
    test_nomem();
    test_phys();
    test_model();
    test_table_full();
    test_global();
    CHECK_DONE("shm");
}
