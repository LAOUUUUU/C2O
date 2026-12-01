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

static struct mem_range ram[MAX_RANGES], res[MAX_RANGES], nomap[MAX_RANGES];
static int nram, nres, nnomap;

#define BOOT_RAM_END 0x80000000ull   /* the boot tables map RAM below this */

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
    nram = nres = nnomap = 0;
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

    /* Sort the RAM ranges and merge overlapping or touching ones. */
    for (int i = 1; i < nram; i++)
        for (int j = i; j > 0 && ram[j].base < ram[j - 1].base; j--) {
            struct mem_range t = ram[j]; ram[j] = ram[j - 1]; ram[j - 1] = t;
        }
    int m = 0;
    for (int i = 1; i < nram; i++) {
        uint64_t end = ram[m].base + ram[m].size;
        if (ram[i].base <= end) {
            uint64_t e2 = ram[i].base + ram[i].size;
            if (e2 > end) ram[m].size = e2 - ram[m].base;
        } else {
            ram[++m] = ram[i];
        }
    }
    nram = m + 1;

    add(res, &nres, virt_to_phys((uint64_t)__kernel_start),
        (uint64_t)(__kernel_end - __kernel_start), "reserved");
    add(res, &nres, virt_to_phys((uint64_t)dtb), dtb_size, "reserved");
    for (int i = 0; fdt_memreserve(f, i, &a, &s) == 0; i++) add(res, &nres, a, s, "reserved");
    int rm = fdt_find_path(f, "/reserved-memory");
    for (int i = 0, c; rm >= 0 && (c = fdt_child(f, rm, i)) >= 0; i++) {
        int got = 0;
        uint32_t nlen;
        int no_map = fdt_prop(f, c, "no-map", &nlen) != 0;
        for (int r = 0; fdt_reg(f, c, r, &a, &s) == 0; r++, got++) {
            add(res, &nres, a, s, "reserved");
            if (no_map) add(nomap, &nnomap, a, s, "no-map");   /* not even in the linear map */
        }
        /* No translation (firmware that leaves out /reserved-memory's
         * required empty "ranges"): its children's addresses are then CPU
         * addresses in practice, so reserve them untranslated (reserving
         * too much is safe). A no-map region we can't place for sure might
         * be secure memory we'd map cacheable: refuse to boot instead. */
        if (!got && fdt_reg_raw(f, c, 0, &a, &s) == 0) {
            if (no_map) {
                kprintf("c2o: memory: reserved-memory/%s is no-map but can't be translated (no ranges): "
                        "refusing to boot\n", fdt_node_name(f, c));
                return -1;
            }
            for (int r = 0; fdt_reg_raw(f, c, r, &a, &s) == 0; r++, got++) add(res, &nres, a, s, "reserved");
            kprintf("c2o: memory: reserved-memory/%s: no ranges, reserved untranslated\n", fdt_node_name(f, c));
        }
        /* A region with no readable reg (dynamic, or cells we can't read)
         * can't be honoured; say so instead of silently using its memory. */
        if (!got) kprintf("c2o: memory: ignoring reserved-memory/%s (no usable reg)\n",
                          fdt_node_name(f, c));
    }

    /* Only RAM the boot tables map can be touched yet; the rest is held
     * back until vm_init has built the full linear map. */
    if (pmm_init(ram, nram, res, nres, KERNEL_VBASE, BOOT_RAM_END) != 0) {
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

int memory_nomap_ranges(const struct mem_range **out) {
    *out = nomap;
    return nnomap;
}

void memory_finish(void) {
    uint64_t added = pmm_release_held();
    if (added)
        kprintf("c2o: memory: added %lu MiB above the boot map, %lu MiB free\n",
                (unsigned long)(added * PAGE_SIZE >> 20),
                (unsigned long)(pmm_free_pages() * PAGE_SIZE >> 20));
}
