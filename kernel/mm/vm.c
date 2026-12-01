/* The kernel's final address space: see vm.h. Our own code, written from
 * the Arm ARM D8 (translation regime, TTBR1/TTBR0, TCR_EL1.EPD0) and D7.5
 * (TLB maintenance after changing tables). */
#include "kernel.h"
#include "memory.h"
#include "pgtable.h"
#include "pmm.h"
#include "sysreg.h"
#include "vm.h"

extern char __text_start[], __text_end[], __rodata_start[], __rodata_end[];
extern char __data_start[], __stack_guard[], __stack_bottom[], __kernel_end[];

#define TCR_EPD0 (1ull << 7)
#define MAX_IOMAPS 32

static struct pgtable kpt;
static int ready;
static struct { uint64_t pa, size; } iomaps[MAX_IOMAPS];
static int niomaps;

static uint64_t page_down(uint64_t a) { return a & ~0xfffull; }
static uint64_t page_up(uint64_t a) { return (a + 0xfff) & ~0xfffull; }

static uint64_t alloc_table(void) { return pmm_alloc(0); }

static void sync_tables(void) {
    __asm__ volatile("dsb ishst\n isb" : : : "memory");
}

uintptr_t ioremap(uint64_t pa, uint64_t size) {
    if (!size || pa + size < pa) return 0;
    uint64_t start = page_down(pa), end = page_up(pa + size);
    if (!ready) {
        /* Boot tables map all devices below 1 GiB; remember the region so
         * vm_init maps it in the final tables too. */
        if (end > EARLY_DEVICE_LIMIT || niomaps == MAX_IOMAPS) return 0;
        iomaps[niomaps].pa = start;
        iomaps[niomaps++].size = end - start;
        return DEVICE_VBASE + pa;
    }
    if (pt_map(&kpt, DEVICE_VBASE + start, start, end - start, PT_R | PT_W | PT_DEVICE)) return 0;
    sync_tables();
    return DEVICE_VBASE + pa;
}

static int map_kernel(uint64_t from, uint64_t to, unsigned flags) {
    if (to <= from) return 0;
    return pt_map(&kpt, from, virt_to_phys(from), to - from, flags);
}

int vm_init(void) {
    if (pt_init(&kpt, alloc_table, KERNEL_VBASE)) return -1;

    /* The kernel image, section by section (W^X). */
    uint64_t kstart = virt_to_phys((uint64_t)__text_start), kend = virt_to_phys((uint64_t)__kernel_end);
    if (map_kernel((uint64_t)__text_start, (uint64_t)__text_end, PT_R | PT_X) ||
        map_kernel((uint64_t)__rodata_start, (uint64_t)__rodata_end, PT_R) ||
        map_kernel((uint64_t)__data_start, (uint64_t)__stack_guard, PT_R | PT_W) ||
        map_kernel((uint64_t)__stack_bottom, (uint64_t)__kernel_end, PT_R | PT_W))
        return -1;

    /* All other RAM: read-write, never executable, 2 MiB blocks where
     * possible. The kernel's own range is left to the mappings above. */
    const struct mem_range *ram;
    int nram = memory_ram_ranges(&ram);
    for (int i = 0; i < nram; i++) {
        uint64_t b = page_up(ram[i].base), e = page_down(ram[i].base + ram[i].size);
        uint64_t parts[2][2] = { { b, e < kstart ? e : kstart }, { b > kend ? b : kend, e } };
        for (int p = 0; p < 2; p++)
            if (parts[p][1] > parts[p][0] &&
                pt_map(&kpt, phys_to_virt(parts[p][0]), parts[p][0], parts[p][1] - parts[p][0],
                       PT_R | PT_W | PT_BLOCKS))
                return -1;
    }

    /* Devices mapped during boot. */
    for (int i = 0; i < niomaps; i++)
        if (pt_map(&kpt, DEVICE_VBASE + iomaps[i].pa, iomaps[i].pa, iomaps[i].size,
                   PT_R | PT_W | PT_DEVICE))
            return -1;

    /* Switch: new kernel tables, and no translation at all for low
     * addresses until user space brings its own (address 0 faults). */
    __asm__ volatile("dsb ishst" : : : "memory");
    write_sysreg(ttbr1_el1, kpt.root);
    write_sysreg(tcr_el1, read_sysreg(tcr_el1) | TCR_EPD0);
    isb();
    __asm__ volatile("tlbi vmalle1\n dsb nsh\n isb" : : : "memory");
    ready = 1;
    return 0;
}
