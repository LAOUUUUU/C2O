/* Host tests for the kernel heap (kernel/mm/kmalloc.c) on top of the real
 * page allocator over a malloc'd arena. Run under ASan/UBSan. Our own code. */
#include "check.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <setjmp.h>
#include "kmalloc.h"
#include "pmm.h"

#define MiB (1024ull * 1024)

static jmp_buf panic_jmp;
static int panics;
void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[200];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    panics++;
    longjmp(panic_jmp, 1);
}

static uint64_t rng = 88172645463325252ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 64 * MiB);
    uint64_t A = (uint64_t)(uintptr_t)arena;
    struct mem_range ram[] = { { A, 64 * MiB } };
    CHECK(pmm_init(ram, 1, 0, 0, 0, ~0ull) == 0);
    uint64_t free0 = pmm_free_pages();

    /* --- basics --- */
    CHECK(kmalloc(0) == 0);
    kfree(0);                                   /* allowed, does nothing */
    CHECK(kmalloc(kmalloc_max() + 1) == 0);
    for (size_t n = 1; n <= 5000; n += 7) {
        uint8_t *p = kmalloc(n);
        CHECK(p != 0);
        CHECK(((uintptr_t)p & 15) == 0);        /* 16-byte aligned */
        int zero = 1;
        for (size_t i = 0; i < n; i++) zero &= p[i] == 0;
        CHECK(zero);                            /* always zeroed */
        memset(p, 0xa5, n);                     /* ASan: the whole size is ours */
        kfree(p);
    }
    CHECK(pmm_free_pages() == free0);           /* empty pages go back */

    /* --- the biggest block --- */
    uint8_t *big = kmalloc(kmalloc_max());
    CHECK(big != 0);
    if (big) { big[0] = 1; big[kmalloc_max() - 1] = 2; }
    kfree(big);
    CHECK(pmm_free_pages() == free0);

    /* --- many objects of one size share pages --- */
    void *objs[1000];
    for (int i = 0; i < 1000; i++) objs[i] = kmalloc(48);
    uint64_t used = free0 - pmm_free_pages();
    CHECK(used > 0 && used <= 1000 * 64 / 4000 + 2);
    for (int i = 0; i < 1000; i++) kfree(objs[i]);
    CHECK(pmm_free_pages() == free0);

    /* --- random sizes, random order, contents kept --- */
    enum { N = 4000 };
    static uint8_t *ptr[N];
    static size_t len[N];
    for (int round = 0; round < 200000; round++) {
        int i = (int)(next() % N);
        if (ptr[i]) {
            for (size_t k = 0; k < len[i]; k++)
                if (ptr[i][k] != (uint8_t)(i + k)) { CHECK(!"contents changed"); break; }
            kfree(ptr[i]);
            ptr[i] = 0;
        } else {
            uint64_t r = next();
            len[i] = r % 8 == 0 ? 1 + r % 20000 : 1 + r % 600;
            ptr[i] = kmalloc(len[i]);
            if (!ptr[i]) continue;
            for (size_t k = 0; k < len[i]; k++) ptr[i][k] = (uint8_t)(i + k);
        }
    }
    for (int i = 0; i < N; i++) kfree(ptr[i]);
    CHECK(pmm_free_pages() == free0);

    /* --- running out: 0, never a crash; everything comes back --- */
    static void *all[20000];
    int n = 0;
    while (n < 20000 && (all[n] = kmalloc(8000))) n++;
    CHECK(n > 0 && n < 20000);
    CHECK(kmalloc(8000) == 0);
    for (int i = 0; i < n; i++) kfree(all[i]);
    CHECK(pmm_free_pages() == free0);

    /* --- bad frees panic --- */
    static uint8_t not_heap[8192] __attribute__((aligned(4096)));
    if (!setjmp(panic_jmp)) kfree(not_heap + 16);
    CHECK(panics == 1);
    void *p = kmalloc(32);
    kfree(p);
    if (!setjmp(panic_jmp)) kfree(p);           /* double free */
    CHECK(panics == 2);
    p = kmalloc(64);
    if (!setjmp(panic_jmp)) kfree((uint8_t *)p + 16);   /* inside an object */
    CHECK(panics == 3);
    kfree(p);
    CHECK(pmm_free_pages() == free0);

    free(arena);
    CHECK_DONE("kmalloc");
}
