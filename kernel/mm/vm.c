/* The kernel's final address space: see vm.h. Our own code, written from
 * the Arm ARM D8 (translation regime, TTBR1/TTBR0, TCR_EL1.EPD0) and D7.5
 * (TLB maintenance after changing tables). */
#include "kernel.h"
#include "memory.h"
#include "pgtable.h"
#include "percpu.h"
#include "pmm.h"
#include "spinlock.h"
#include "sysreg.h"
#include "vm.h"

extern char __text_start[], __text_end[], __rodata_start[], __rodata_end[];
extern char __data_start[], __stacks_start[], __stacks_end[], __kernel_end[];

#define TCR_EPD0 (1ull << 7)
#define MAX_IOMAPS 32

static struct pgtable kpt;
static int ready;
static struct { uint64_t pa, size; } iomaps[MAX_IOMAPS];
static int niomaps;
/* Page tables, stack slots and iomaps after boot. */
static struct spinlock vm_lock = SPINLOCK_INIT("vm", LOCK_RANK_VM);
static uint8_t stack_used[STACK_SLOTS];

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
    uint64_t f = spin_lock_irqsave(&vm_lock);
    int bad = pt_map(&kpt, DEVICE_VBASE + start, start, end - start, PT_R | PT_W | PT_DEVICE);
    sync_tables();
    spin_unlock_irqrestore(&vm_lock, f);
    return bad ? 0 : DEVICE_VBASE + pa;
}

static uint64_t slot_base(int slot) { return STACK_VBASE + (uint64_t)slot * STACK_SLOT; }

uintptr_t vm_stack_alloc(int *slot) {
    if (!ready) return 0;
    uint64_t f = spin_lock_irqsave(&vm_lock);
    int s = 0;
    while (s < STACK_SLOTS && stack_used[s]) s++;
    uint64_t pa = s < STACK_SLOTS ? pmm_alloc(2) : 0;   /* 16 KiB */
    if (!pa || pt_map(&kpt, slot_base(s) + STACK_SLOT - STACK_SIZE, pa, STACK_SIZE, PT_R | PT_W)) {
        if (pa) pmm_free(pa, 2);
        spin_unlock_irqrestore(&vm_lock, f);
        return 0;
    }
    memset((void *)(uintptr_t)phys_to_virt(pa), 0, STACK_SIZE);   /* no old data in a new stack */
    stack_used[s] = 1;
    sync_tables();
    spin_unlock_irqrestore(&vm_lock, f);
    *slot = s;
    return (uintptr_t)(slot_base(s) + STACK_SLOT);
}

void vm_stack_free(int slot) {
    if (slot < 0 || slot >= STACK_SLOTS) panic("vm_stack_free: bad slot %d", slot);
    uint64_t va = slot_base(slot) + STACK_SLOT - STACK_SIZE, pa, fl;
    uint64_t f = spin_lock_irqsave(&vm_lock);
    if (!stack_used[slot] || pt_translate(&kpt, va, &pa, &fl) || pt_unmap(&kpt, va, STACK_SIZE))
        panic("vm_stack_free: slot %d isn't mapped", slot);
    /* Break before reuse: no CPU may keep a translation for these pages. */
    __asm__ volatile("dsb ishst" : : : "memory");
    for (uint64_t a = va; a < va + STACK_SIZE; a += PAGE_SIZE)
        __asm__ volatile("tlbi vaae1is, %0" : : "r"((a >> 12) & 0xfffffffffffull) : "memory");
    __asm__ volatile("dsb ish\n isb" : : : "memory");
    stack_used[slot] = 0;
    spin_unlock_irqrestore(&vm_lock, f);
    pmm_free(pa, 2);
}

/* ---- the module window (K7) ---- */
#define MODULE_PAGES (MODULE_WINDOW / PAGE_SIZE)
static uint8_t module_used[MODULE_PAGES / 8];   /* one bit per window page */
static uint64_t module_pages;

static int mod_bit(uint64_t i) { return module_used[i / 8] >> (i % 8) & 1; }
static void mod_set(uint64_t i, int on) {
    if (on) module_used[i / 8] |= (uint8_t)(1u << (i % 8));
    else module_used[i / 8] &= (uint8_t)~(1u << (i % 8));
}

/* Drop the translations for [va, va+size) on every CPU (lock held). */
static void tlb_drop(uint64_t va, uint64_t size) {
    __asm__ volatile("dsb ishst" : : : "memory");
    for (uint64_t a = va; a < va + size; a += PAGE_SIZE)
        __asm__ volatile("tlbi vaae1is, %0" : : "r"((a >> 12) & 0xfffffffffffull) : "memory");
    __asm__ volatile("dsb ish\n isb" : : : "memory");
}

static void module_unmap_free(uint64_t va, uint64_t size) {
    for (uint64_t a = va; a < va + size; a += PAGE_SIZE) {
        uint64_t pa, fl;
        if (pt_translate(&kpt, a, &pa, &fl) == 0) {
            pt_unmap(&kpt, a, PAGE_SIZE);
            tlb_drop(a, PAGE_SIZE);
            pmm_free(pa, 0);
            module_pages--;
        }
        mod_set((a - MODULE_VBASE) / PAGE_SIZE, 0);
    }
}

uint64_t vm_module_alloc(uint64_t size) {
    if (!ready || !size || size % PAGE_SIZE || size > MODULE_WINDOW) return 0;
    uint64_t want = size / PAGE_SIZE, run = 0, start = 0;
    uint64_t f = spin_lock_irqsave(&vm_lock);
    for (uint64_t i = 0; i < MODULE_PAGES && run < want; i++) {   /* first fit */
        if (mod_bit(i)) { run = 0; continue; }
        if (!run) start = i;
        run++;
    }
    if (run < want) {
        spin_unlock_irqrestore(&vm_lock, f);
        return 0;
    }
    uint64_t va = MODULE_VBASE + start * PAGE_SIZE;
    for (uint64_t i = 0; i < want; i++) mod_set(start + i, 1);
    for (uint64_t i = 0; i < want; i++) {
        uint64_t pa = pmm_alloc(0);
        if (!pa || pt_map(&kpt, va + i * PAGE_SIZE, pa, PAGE_SIZE, PT_R | PT_W)) {
            if (pa) pmm_free(pa, 0);
            module_unmap_free(va, size);
            spin_unlock_irqrestore(&vm_lock, f);
            return 0;
        }
        memset((void *)(uintptr_t)phys_to_virt(pa), 0, PAGE_SIZE);
        module_pages++;
    }
    sync_tables();
    spin_unlock_irqrestore(&vm_lock, f);
    return va;
}

int vm_module_protect(uint64_t va, uint64_t size, unsigned flags) {
    if (va < MODULE_VBASE || va % PAGE_SIZE || size % PAGE_SIZE || size > MODULE_WINDOW ||
        va - MODULE_VBASE > MODULE_WINDOW - size || (flags & (PT_W | PT_DEVICE | PT_U)))
        return -1;
    uint64_t f = spin_lock_irqsave(&vm_lock);
    int bad = 0;
    for (uint64_t a = va; a < va + size && !bad; a += PAGE_SIZE) {
        uint64_t pa, fl;
        /* Break before make: unmap, drop it from every TLB, map again. */
        if (pt_translate(&kpt, a, &pa, &fl) || pt_unmap(&kpt, a, PAGE_SIZE)) bad = 1;
        else {
            tlb_drop(a, PAGE_SIZE);
            bad = pt_map(&kpt, a, pa, PAGE_SIZE, flags | PT_R);
            /* Never lose the page: back as it was, or freed now (and
             * vm_module_free then skips the hole). */
            if (bad && pt_map(&kpt, a, pa, PAGE_SIZE, PT_R | PT_W)) {
                pmm_free(pa, 0);
                module_pages--;
            }
        }
    }
    sync_tables();
    spin_unlock_irqrestore(&vm_lock, f);
    return bad ? -1 : 0;
}

void vm_module_free(uint64_t va, uint64_t size) {
    if (va < MODULE_VBASE || va % PAGE_SIZE || size % PAGE_SIZE || size > MODULE_WINDOW ||
        va - MODULE_VBASE > MODULE_WINDOW - size)
        panic("vm_module_free: bad range %lx+%lx", (unsigned long)va, (unsigned long)size);
    uint64_t f = spin_lock_irqsave(&vm_lock);
    module_unmap_free(va, size);
    spin_unlock_irqrestore(&vm_lock, f);
}

uint64_t vm_module_pages(void) { return module_pages; }

/* ---- the file view window (K8 part b) ---- */
#define VIEW_PAGES (VIEW_WINDOW / PAGE_SIZE)
static uint8_t view_used[VIEW_PAGES / 8];   /* one bit per window page */
static uint64_t view_pages;

static int view_bit(uint64_t i) { return view_used[i / 8] >> (i % 8) & 1; }
static void view_set(uint64_t i, int on) {
    if (on) view_used[i / 8] |= (uint8_t)(1u << (i % 8));
    else view_used[i / 8] &= (uint8_t)~(1u << (i % 8));
}

/* Unmap [va, va+size) of the view window, free its pages, clear its bits. */
static void view_release(uint64_t va, uint64_t size) {
    for (uint64_t a = va; a < va + size; a += PAGE_SIZE) {
        uint64_t f = spin_lock_irqsave(&vm_lock), pa, fl;
        int had = pt_translate(&kpt, a, &pa, &fl) == 0;
        if (had) {
            pt_unmap(&kpt, a, PAGE_SIZE);
            tlb_drop(a, PAGE_SIZE);
            view_pages--;
        }
        view_set((a - VIEW_VBASE) / PAGE_SIZE, 0);
        spin_unlock_irqrestore(&vm_lock, f);
        if (had) pmm_free(pa, 0);
    }
}

uint64_t vm_view_alloc(uint64_t size) {
    if (!ready || !size || size % PAGE_SIZE || size > VIEW_WINDOW) return 0;
    uint64_t want = size / PAGE_SIZE, run = 0, start = 0;
    uint64_t f = spin_lock_irqsave(&vm_lock);
    for (uint64_t i = 0; i < VIEW_PAGES && run < want; i++) {   /* first fit, a byte of used pages at a time */
        if (i % 8 == 0 && view_used[i / 8] == 0xff && i + 8 <= VIEW_PAGES) { run = 0; i += 7; continue; }
        if (view_bit(i)) { run = 0; continue; }
        if (!run) start = i;
        run++;
    }
    if (run < want) {
        spin_unlock_irqrestore(&vm_lock, f);
        return 0;
    }
    for (uint64_t i = 0; i < want; i++) view_set(start + i, 1);
    spin_unlock_irqrestore(&vm_lock, f);
    /* Pages one at a time: a big file doesn't hold the lock (or mask
     * interrupts) for long. */
    uint64_t va = VIEW_VBASE + start * PAGE_SIZE;
    for (uint64_t i = 0; i < want; i++) {
        uint64_t pa = pmm_alloc(0);
        if (pa) memset((void *)(uintptr_t)phys_to_virt(pa), 0, PAGE_SIZE);
        f = spin_lock_irqsave(&vm_lock);
        int bad = !pa || pt_map(&kpt, va + i * PAGE_SIZE, pa, PAGE_SIZE, PT_R | PT_W);
        if (!bad) view_pages++;
        spin_unlock_irqrestore(&vm_lock, f);
        if (bad) {
            if (pa) pmm_free(pa, 0);
            view_release(va, size);
            return 0;
        }
    }
    sync_tables();
    return va;
}

void vm_view_free(uint64_t va, uint64_t size) {
    if (va < VIEW_VBASE || va % PAGE_SIZE || size % PAGE_SIZE || size > VIEW_WINDOW || va - VIEW_VBASE > VIEW_WINDOW - size)
        panic("vm_view_free: bad range %lx+%lx", (unsigned long)va, (unsigned long)size);
    view_release(va, size);
}

uint64_t vm_view_pages(void) { return view_pages; }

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
        map_kernel((uint64_t)__data_start, (uint64_t)__stacks_start, PT_R | PT_W) ||
        map_kernel((uint64_t)__stacks_end, (uint64_t)__kernel_end, PT_R | PT_W))
        return -1;
    /* The boot and exception stacks: the upper half of each 32 KiB slot;
     * the lower half stays unmapped as its guard. */
    for (uint64_t at = (uint64_t)__stacks_start; at < (uint64_t)__stacks_end; at += STACK_SLOT)
        if (map_kernel(at + STACK_SLOT - STACK_SIZE, at + STACK_SLOT, PT_R | PT_W)) return -1;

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
        if (e > STACK_VBASE - KERNEL_VBASE) e = STACK_VBASE - KERNEL_VBASE;   /* 112 TiB */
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

    /* The file view window's tables, once (K8 part b). */
    if (pt_prealloc(&kpt, VIEW_VBASE, VIEW_WINDOW)) return -1;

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
