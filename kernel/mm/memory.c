/* Boot-time memory setup: RAM and reserved regions from the device tree
 * (/memory nodes, /memreserve/, /reserved-memory), plus the kernel image and
 * the device tree itself, handed to the page allocator. */
#include "fdt.h"
#include "kernel.h"
#include "memory.h"
#include "pmm.h"

#define MAX_RANGES 16

extern char __kernel_start[], __kernel_end[];

static struct mem_range ram[MAX_RANGES], res[MAX_RANGES];
static int nram, nres;

static void add(struct mem_range *list, int *n, uint64_t base, uint64_t size, const char *what) {
    if (!size) return;
    if (*n == MAX_RANGES) panic("too many %s ranges in the device tree", what);
    list[*n].base = base;
    list[*n].size = size;
    (*n)++;
}

static int starts_with(const char *s, const char *prefix) {
    while (*prefix)
        if (*s++ != *prefix++) return 0;
    return 1;
}

int memory_init(const struct fdt *f, const void *dtb, uint32_t dtb_size) {
    uint64_t a, s;
    nram = nres = 0;
    for (int i = 0, c; (c = fdt_child(f, 0, i)) >= 0; i++) {
        const char *name = fdt_node_name(f, c);
        uint32_t len;
        const char *type = fdt_prop(f, c, "device_type", &len);
        if (!(name && starts_with(name, "memory")) && !(type && !strcmp(type, "memory"))) continue;
        for (int r = 0; fdt_reg(f, c, r, &a, &s) == 0; r++) add(ram, &nram, a, s, "memory");
    }
    if (!nram) return -1;

    add(res, &nres, (uint64_t)(uintptr_t)__kernel_start,
        (uint64_t)(__kernel_end - __kernel_start), "reserved");
    add(res, &nres, (uint64_t)(uintptr_t)dtb, dtb_size, "reserved");
    for (int i = 0; fdt_memreserve(f, i, &a, &s) == 0; i++) add(res, &nres, a, s, "reserved");
    int rm = fdt_find_path(f, "/reserved-memory");
    for (int i = 0, c; rm >= 0 && (c = fdt_child(f, rm, i)) >= 0; i++)
        for (int r = 0; fdt_reg(f, c, r, &a, &s) == 0; r++) add(res, &nres, a, s, "reserved");

    if (pmm_init(ram, nram, res, nres) != 0) return -1;
    kprintf("c2o: memory: %lu MiB RAM, %lu MiB free; kernel %lu KiB, page metadata %lu KiB\n",
            (unsigned long)(pmm_total_pages() * PAGE_SIZE >> 20),
            (unsigned long)(pmm_free_pages() * PAGE_SIZE >> 20),
            (unsigned long)((__kernel_end - __kernel_start) >> 10),
            (unsigned long)(pmm_meta_bytes() >> 10));
    return 0;
}

/* Allocate every order, write and check it, free it: the free count must
 * come back exactly. */
int memory_selftest(void) {
    uint64_t before = pmm_free_pages(), blocks[PMM_MAX_ORDER + 1];
    for (unsigned k = 0; k <= PMM_MAX_ORDER; k++) {
        blocks[k] = pmm_alloc(k);
        if (!blocks[k] || blocks[k] % (PAGE_SIZE << k)) return -1;
        volatile uint64_t *first = (uint64_t *)(uintptr_t)blocks[k];
        volatile uint64_t *last = (uint64_t *)(uintptr_t)(blocks[k] + (PAGE_SIZE << k) - 8);
        *first = blocks[k];
        *last = ~blocks[k];
    }
    for (unsigned k = 0; k <= PMM_MAX_ORDER; k++) {
        if (*(uint64_t *)(uintptr_t)blocks[k] != blocks[k]) return -1;
        if (*(uint64_t *)(uintptr_t)(blocks[k] + (PAGE_SIZE << k) - 8) != ~blocks[k]) return -1;
        if (pmm_free(blocks[k], k)) return -1;
    }
    return pmm_free_pages() == before ? 0 : -1;
}
