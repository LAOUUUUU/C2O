// GICv2m (G-utm P4, decision 028): the register frame that turns a PCI
// device's message into an SPI, beside the GICv3. QEMU has one under
// Apple's HVF, where there is no ITS, and with msi=gicv2m. The frame's
// numbers are in msi.h (observed, docs/CLEANROOM.md). Without a frame, or
// for a function the device tree sends elsewhere (an ITS), msi_free is 0
// and drivers use INTx. Our own code.
#include "msi.h"
#include "kernel.h"
#include "mmio.h"
#include "vm.h"

namespace {

// All under pci_lock (pci.cpp calls in with it held, in thread context).
const fdt *tree;
int host_node = -1, frame_node = -1;
uint64_t frame_pa;
uint32_t next_spi, end_spi;       // the SPIs not given out yet: [next, end)

}  // namespace

extern "C" void msi_init(const struct fdt *f, int host) {
    int node = fdt_find_compatible(f, "arm,gic-v2m-frame", -1);
    uint64_t base, size;
    if (node < 0) return;
    if (fdt_reg(f, node, 0, &base, &size) != 0 || size < V2M_FRAME_MIN || base % V2M_FRAME_MIN) {
        kprintf("c2o: gicv2m: damaged device tree node: not used\n");
        return;
    }
    uintptr_t va = ioremap(base, V2M_FRAME_MIN);
    uint32_t first, count;
    if (!va || v2m_range(mmio_read32(va + V2M_TYPER), &first, &count) != 0) {
        kprintf("c2o: gicv2m: frame at 0x%lx gives no usable SPIs\n", static_cast<unsigned long>(base));
        return;
    }
    tree = f;
    host_node = host;
    frame_node = node;
    frame_pa = base;
    next_spi = first;
    end_spi = first + count;
    kprintf("c2o: gicv2m: frame at 0x%lx, SPIs %u-%u\n", static_cast<unsigned long>(base), first, end_spi - 1);
}

extern "C" uint32_t msi_free(uint32_t bdf) {
    int ctrl;
    uint32_t id;
    if (frame_node < 0 || fdt_pci_msi(tree, host_node, bdf, &ctrl, &id) != 0 || ctrl != frame_node) return 0;
    return end_spi - next_spi;
}

extern "C" int msi_take(uint32_t bdf, irq_handler h, void *ctx, uint32_t *spi, uint64_t *addr) {
    if (!msi_free(bdf)) return -1;
    // An SPI someone else has registered, or past the GIC's lines, is skipped.
    while (next_spi < end_spi) {
        uint32_t id = next_spi++;
        if (irq_register(id, IRQ_EDGE, h, ctx) != 0) continue;
        *spi = id;
        *addr = frame_pa + V2M_SETSPI;
        return 0;
    }
    return -1;
}
