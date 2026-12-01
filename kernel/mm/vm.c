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

/* In vectors.S: switch TTBR1 from the identity map (see vm_init). */
void vm_switch_ttbr1(uint64_t root);

uintptr_t ioremap(uint64_t pa, uint64_t size) {
    if (!size || pa + size < pa || pa + size > (1ull << 47)) return 0;   /* fits the window */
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
     * possible; minus the kernel (mapped above) and no-map regions. */
    const struct mem_range *ram, *nomap;
    int nram = memory_ram_ranges(&ram), nno = memory_nomap_ranges(&nomap);
    struct mem_range holes[65];
    int nholes = 0;
    holes[nholes].base = kstart;
    holes[nholes++].size = kend - kstart;
    for (int i = 0; i < nno && nholes < 65; i++) holes[nholes++] = nomap[i];
    for (int i = 0; i < nram; i++) {
        uint64_t at = page_up(ram[i].base), e = page_down(ram[i].base + ram[i].size);
        while (at < e) {
            /* Inside a hole: jump past it. */
            int moved = 0;
            for (int h = 0; h < nholes && !moved; h++) {
                uint64_t hb = page_down(holes[h].base), he = page_up(holes[h].base + holes[h].size);
                if (hb <= at && at < he) { at = he; moved = 1; }
            }
            if (moved) continue;
            /* Otherwise map up to the next hole (or the end of the range). */
            uint64_t stop = e;
            for (int h = 0; h < nholes; h++) {
                uint64_t hb = page_down(holes[h].base);
                if (hb > at && hb < stop) stop = hb;
            }
            if (pt_map(&kpt, phys_to_virt(at), at, stop - at, PT_R | PT_W | PT_BLOCKS)) return -1;
            at = stop;
        }
    }

    /* Devices mapped during boot. */
    for (int i = 0; i < niomaps; i++)
        if (pt_map(&kpt, DEVICE_VBASE + iomaps[i].pa, iomaps[i].pa, iomaps[i].size,
                   PT_R | PT_W | PT_DEVICE))
            return -1;

#ifdef C2O_EARLY_UART
    /* The early console must keep working for panics after the switch. */
    if (pt_map(&kpt, DEVICE_VBASE + C2O_EARLY_UART, C2O_EARLY_UART, 0x1000, PT_R | PT_W | PT_DEVICE))
        return -1;
#endif

    /* Switch TTBR1 from the identity map (TTBR0, still the boot tables):
     * the old and new tables map the kernel with different block sizes, so
     * TTBR1 walks are turned off and the TLB emptied before the new tables
     * go in (break-before-make). vm_switch_ttbr1 runs at its physical
     * address and returns to the high one. */
    __asm__ volatile("dsb ishst" : : : "memory");
    void (*switch_low)(uint64_t) = (void (*)(uint64_t))(uintptr_t)virt_to_phys((uint64_t)vm_switch_ttbr1);
    switch_low(kpt.root);

    /* No translation for low addresses until user space brings its own:
     * address 0 now faults. */
    write_sysreg(tcr_el1, read_sysreg(tcr_el1) | TCR_EPD0);
    isb();
    __asm__ volatile("tlbi vmalle1\n dsb nsh\n isb" : : : "memory");
    ready = 1;
    return 0;
}
