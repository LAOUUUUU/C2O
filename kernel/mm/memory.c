/* Boot-time memory setup: RAM and reserved regions from the device tree
 * (/memory nodes, /memreserve/, /reserved-memory), plus the kernel image and
 * the device tree itself, handed to the page allocator. */
#include "fdt.h"
#include "kernel.h"
#include "memory.h"
#include "pmm.h"
#include "vm.h"

#define MAX_RANGES 64

extern char __kernel_start[], __kernel_end[];

static struct mem_range ram[MAX_RANGES], res[MAX_RANGES];
static int nram, nres;

static void add(struct mem_range *list, int *n, uint64_t base, uint64_t size, const char *what) {
    if (!size) return;
    if (size > ~0ull - base) size = ~0ull - base;   /* saturate, never wrap */
    if (*n == MAX_RANGES) panic("too many %s ranges in the device tree", what);
    list[*n].base = base;
    list[*n].size = size;
    (*n)++;
}

/* "memory" or "memory@..." exactly (not "memory-controller"). */
static int is_memory_name(const char *s) {
    const char *m = "memory";
    while (*m)
        if (*s++ != *m++) return 0;
    return *s == '\0' || *s == '@';
}

static int disabled(const struct fdt *f, int node) {
    uint32_t len;
    const char *st = fdt_prop(f, node, "status", &len);
    return st && strcmp(st, "okay") && strcmp(st, "ok");
}

int memory_init(const struct fdt *f, const void *dtb, uint32_t dtb_size) {
    uint64_t a, s;
    nram = nres = 0;
    for (int i = 0, c; (c = fdt_child(f, 0, i)) >= 0; i++) {
        const char *name = fdt_node_name(f, c);
        uint32_t len;
        const char *type = fdt_prop(f, c, "device_type", &len);
        /* The spec says device_type = "memory"; a node named exactly
         * memory[@addr] is accepted too. */
        int is_mem = (type && !strcmp(type, "memory")) || (name && is_memory_name(name));
        if (!is_mem || disabled(f, c)) continue;
        for (int r = 0; fdt_reg(f, c, r, &a, &s) == 0; r++) add(ram, &nram, a, s, "memory");
    }
    if (!nram) return -1;

    add(res, &nres, virt_to_phys((uint64_t)__kernel_start),
        (uint64_t)(__kernel_end - __kernel_start), "reserved");
    add(res, &nres, virt_to_phys((uint64_t)dtb), dtb_size, "reserved");
    for (int i = 0; fdt_memreserve(f, i, &a, &s) == 0; i++) add(res, &nres, a, s, "reserved");
    int rm = fdt_find_path(f, "/reserved-memory");
    for (int i = 0, c; rm >= 0 && (c = fdt_child(f, rm, i)) >= 0; i++) {
        int got = 0;
        for (int r = 0; fdt_reg(f, c, r, &a, &s) == 0; r++, got++) add(res, &nres, a, s, "reserved");
        /* A region with no readable reg (dynamic, or cells we can't read)
         * can't be honoured; say so instead of silently using its memory. */
        if (!got) kprintf("c2o: memory: ignoring reserved-memory/%s (no usable reg)\n",
                          fdt_node_name(f, c));
    }

    if (pmm_init(ram, nram, res, nres, KERNEL_VBASE) != 0) {
        kprintf("c2o: memory: page allocator found no room (RAM banks too far apart, or all reserved)\n");
        return -1;
    }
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
    /* Small machines may have no free 4 MiB block: test up to what fits. */
    unsigned top = 0;
    while (top < PMM_MAX_ORDER && (2ull << top) * 4 <= before) top++;
    for (unsigned k = 0; k <= PMM_MAX_ORDER; k++) blocks[k] = 0;
    for (unsigned k = 0; k <= top; k++) {
        blocks[k] = pmm_alloc(k);
        if (!blocks[k] || blocks[k] % (PAGE_SIZE << k)) return -1;
        volatile uint64_t *first = (uint64_t *)(uintptr_t)phys_to_virt(blocks[k]);
        volatile uint64_t *last = (uint64_t *)(uintptr_t)phys_to_virt(blocks[k] + (PAGE_SIZE << k) - 8);
        *first = blocks[k];
        *last = ~blocks[k];
    }
    for (unsigned k = 0; k <= top; k++) {
        if (*(uint64_t *)(uintptr_t)phys_to_virt(blocks[k]) != blocks[k]) return -1;
        if (*(uint64_t *)(uintptr_t)phys_to_virt(blocks[k] + (PAGE_SIZE << k) - 8) != ~blocks[k]) return -1;
        if (pmm_free(blocks[k], k)) return -1;
    }
    return pmm_free_pages() == before ? 0 : -1;
}

int memory_ram_ranges(const struct mem_range **out) {
    *out = ram;
    return nram;
}
