// MSI-X and GICv2m, the pure part (G-utm P4, decision 028): see
// kernel/include/msi.h for where each number comes from. Our own code.
#include "msi.h"

extern "C" int pci_msix_find(const struct pci_cfg *c, const struct pci_func *f, struct pci_msix *m) {
    *m = pci_msix{};
    uint8_t id;
    uint32_t p = pci_cap_next(c, f->bdf, 0, &id);
    while (p && id != PCI_CAP_MSIX) p = pci_cap_next(c, f->bdf, p, &id);
    if (!p || p + 12 > 256) return -1;
    uint32_t vectors = PCI_MSIX_LAST(c->read(c->ctx, f->bdf, p)) + 1;
    uint32_t where = c->read(c->ctx, f->bdf, p + 4), bar = where & 7, off = where & ~7u;
    if (bar > 5 || !f->bar[bar].placed) return -1;
    const pci_bar &b = f->bar[bar];
    if (b.kind != PCI_BAR_MEM32 && b.kind != PCI_BAR_MEM64) return -1;
    if (static_cast<uint64_t>(off) + vectors * MSIX_ENTRY_BYTES > b.size) return -1;
    *m = { p, vectors, bar, off };
    return 0;
}

extern "C" void pci_msix_enable(const struct pci_cfg *c, uint32_t bdf, const struct pci_msix *m, int on) {
    uint32_t v = c->read(c->ctx, bdf, m->at) & ~(PCI_MSIX_ENABLE | PCI_MSIX_HOLD);
    c->write(c->ctx, bdf, m->at, on ? v | PCI_MSIX_ENABLE : v);
}

extern "C" int v2m_range(uint32_t typer, uint32_t *first, uint32_t *count) {
    uint32_t a = typer >> 16, n = typer & 0xffff;             // the whole halves: anything odd is refused
    if (!n || a < 32 || a + n > 1020) return -1;
    *first = a;
    *count = n;
    return 0;
}

extern "C" void msi_plan_make(uint32_t queues, uint32_t table, uint32_t spis, struct msi_plan *p) {
    *p = msi_plan{};
    uint32_t room = table < spis ? table : spis;
    if (!room) return;
    p->vectors = 1;
    if (queues > MSI_PLAN_QUEUES || queues + 1 > room) return;
    p->vectors = queues + 1;
    for (uint32_t q = 0; q < queues; q++) p->queue[q] = static_cast<uint8_t>(q + 1);
}
