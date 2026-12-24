/* user/lib/heap.c: blocks are aligned, inside the memory and never overlap;
 * sizes that would wrap are refused; freed blocks are used again. Our own
 * code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "heap.h"

#define SIZE (1u << 20)
#define N 400
static struct { uint8_t *p; size_t n; uint8_t mark; } live[N];

int main(void) {
    uint8_t *mem = aligned_alloc(16, SIZE);
    struct heap h;
    heap_init(&h, mem, SIZE);
    /* Over the size, and sizes whose sum with the head would wrap. */
    CHECK(!heap_alloc(SIZE, &h) && !heap_alloc(SIZE + 1, &h) && !heap_alloc(SIZE_MAX, &h) && !heap_alloc(SIZE_MAX - 5, &h));
    CHECK(h.used == 0);
    heap_free(NULL, &h);
    void *a = heap_alloc(0, &h), *b = heap_alloc(16, &h), *c = heap_alloc(17, &h);
    CHECK(a && b && c && h.used == 32 + 32 + 64);
    heap_free(b, &h);
    CHECK(heap_alloc(1, &h) == b);              /* the same class again */
    heap_free(a, &h);
    heap_free(b, &h);
    CHECK(heap_alloc(8, &h) == b && heap_alloc(8, &h) == a);
    /* The whole of it can be used, and not one byte more. */
    heap_init(&h, mem, SIZE);
    CHECK(heap_alloc(SIZE - 16, &h) == mem + 16 && !heap_alloc(0, &h));

    heap_init(&h, mem, SIZE);
    uint32_t r = 12345;
    unsigned made = 0, refused = 0;
    for (int i = 0; i < 200000; i++) {
        r = r * 1103515245u + 12345u;
        unsigned k = (r >> 8) % N;
        if (live[k].p) {
            int ok = 1;
            for (size_t j = 0; j < live[k].n; j++) ok &= live[k].p[j] == live[k].mark;
            if (!ok) { CHECK(!"a block was written by another"); break; }
            heap_free(live[k].p, &h);
            live[k].p = NULL;
            continue;
        }
        size_t n = (r >> 20) % ((r & 0x40) ? 4000 : 60);
        uint8_t *p = heap_alloc(n, &h);
        if (!p) { refused++; continue; }
        made++;
        if ((uintptr_t)p % 16 || p < mem + 16 || p + n > mem + SIZE) { CHECK(!"out of place"); break; }
        live[k].p = p, live[k].n = n, live[k].mark = (uint8_t)i;
        memset(p, (uint8_t)i, n);
    }
    CHECK(made > 90000);
    printf("heap: %u blocks, %u refused\n", made, refused);
    free(mem);
    CHECK_DONE("test_heap");
}
