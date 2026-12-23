// virtio over PCI (G-utm P3, decision 028), from the OASIS virtio 1.3
// specification's section 4.1 (research/g-utm-pci/EXTERNAL-virtio-pci.md):
// modern functions only (vendor 0x1af4, the modern and the transitional
// ids, always through their virtio capabilities; a transitional device's
// legacy I/O BAR is never used). The structures are located by
// virtio_pci_find (virtio_pci_core.cpp). Fields are accessed as wide as
// they are (4.1.3.1), 64-bit ones as two 32-bit halves, low first. MSI-X
// when the function has it and a GICv2m frame has SPIs left (P4): a vector
// for the configuration and one per queue, or one for all. Otherwise INTx:
// the ISR byte says whether the shared line was ours and lowers it. Bus
// mastering is turned on before DRIVER_OK (observed: docs/CLEANROOM.md).
// Our own code.
#include "virtio.h"
#include "virtio_pci.h"
#include "kernel.h"
#include "mmio.h"
#include "msi.h"

uint32_t virtio_pci_refuse;

namespace {

uintptr_t at(const virtio_dev *d, uint32_t off) { return d->common + off; }

uint32_t get_status(virtio_dev *d) { return mmio_read8(at(d, VPC_STATUS)); }
void set_status(virtio_dev *d, uint32_t s) { mmio_write8(at(d, VPC_STATUS), static_cast<uint8_t>(s)); }

uint64_t get_features(virtio_dev *d) {
    mmio_write32(at(d, VPC_DFSELECT), 0);
    uint64_t lo = mmio_read32(at(d, VPC_DF));
    mmio_write32(at(d, VPC_DFSELECT), 1);
    return lo | static_cast<uint64_t>(mmio_read32(at(d, VPC_DF))) << 32;
}

void set_features(virtio_dev *d, uint64_t f) {
    mmio_write32(at(d, VPC_GFSELECT), 0);
    mmio_write32(at(d, VPC_GF), static_cast<uint32_t>(f));
    mmio_write32(at(d, VPC_GFSELECT), 1);
    mmio_write32(at(d, VPC_GF), static_cast<uint32_t>(f >> 32));
}

// queue_size reads the device's maximum until written (4.1.5.1.3); a reset
// puts it back. A queue past num_queues doesn't exist, whatever it says
// (it would have no vector).
uint32_t queue_max(virtio_dev *d, int qi) {
    if (qi >= mmio_read16(at(d, VPC_NUM_QUEUES))) return 0;
    mmio_write16(at(d, VPC_Q_SELECT), static_cast<uint16_t>(qi));
    return mmio_read16(at(d, VPC_Q_SIZE));
}

void write64(virtio_dev *d, uint32_t off, uint64_t v) {
    mmio_write32(at(d, off), static_cast<uint32_t>(v));
    mmio_write32(at(d, off + 4), static_cast<uint32_t>(v >> 32));
}

pci_msix msix_of(const virtio_dev *d) { return { d->msix_at, d->msix_size, 0, 0 }; }
uint32_t bdf_of(const virtio_dev *d) { return pci_get(d->pci - 1)->bdf; }

// Back to INTx: vectors masked, MSI-X off. The SPIs stay registered and
// silent.
void msix_off(virtio_dev *d) {
    if (!d->vectors) return;
    for (uint32_t e = 0; e < d->vectors; e++)
        mmio_write32(d->msix_table + e * MSIX_ENTRY_BYTES + MSIX_CONTROL, MSIX_MASKED);
    pci_msix m = msix_of(d);
    pci_msix_enable(pci_kcfg(), bdf_of(d), &m, 0);
    d->vectors = 0;
}

void msi_handler(void *ctx) {
    virtio_msi *v = static_cast<virtio_msi *>(ctx);
    virtio_interrupt(v->d, v->causes);
}

// Give a vector and check that the device took it (4.1.5.1.2: it answers
// 0xffff if it can't).
bool set_vector(virtio_dev *d, uint32_t reg, uint16_t v, uint32_t refuse) {
    mmio_write16(at(d, reg), virtio_pci_refuse & refuse ? static_cast<uint16_t>(d->msix_size) : v);
    return mmio_read16(at(d, reg)) == v;
}

// Vectors for a freshly reset device, all still masked; none if anything
// is missing (the device then uses INTx).
void msix_start(virtio_dev *d) {
    if (!d->msix_table) return;
    uint32_t nq = mmio_read16(at(d, VPC_NUM_QUEUES));
    if (nq > VIRTIO_MAX_QUEUES) nq = VIRTIO_MAX_QUEUES;
    msi_plan p;
    msi_plan_make(nq, d->msix_size, pci_msi_free(d->pci - 1), &p);
    if (!p.vectors) return;
    uint32_t spi[1 + VIRTIO_MAX_QUEUES], got = 0;
    for (; got < p.vectors; got++) {
        d->msi[got].d = d;
        d->msi[got].causes = p.vectors == 1 ? VIRTIO_INT_USED | VIRTIO_INT_CONFIG
                           : got == p.config ? VIRTIO_INT_CONFIG : VIRTIO_INT_USED;
        if (pci_msi_take(d->pci - 1, d->msix_table, got, msi_handler, &d->msi[got], &spi[got]) != 0) break;
    }
    if (!got) return;                                        // INTx
    if (got < p.vectors) {                                   // some SPIs weren't usable: the first serves all
        p = msi_plan{};
        p.vectors = 1;
        d->msi[0].causes = VIRTIO_INT_USED | VIRTIO_INT_CONFIG;
    }
    d->vectors = p.vectors;
    pci_msix m = msix_of(d);
    pci_msix_enable(pci_kcfg(), bdf_of(d), &m, 1);
    for (uint32_t q = 0; q < nq; q++) d->qvector[q] = p.queue[q];
    if (!set_vector(d, VPC_MSIX_CONFIG, p.config, 1)) {
        msix_off(d);
        return;
    }
    d->intid = spi[p.vectors - 1];                           // the last: queues, or everything
}

int queue_program(virtio_dev *d, int qi, const virtq *q) {
    mmio_write16(at(d, VPC_Q_SELECT), static_cast<uint16_t>(qi));
    if (mmio_read16(at(d, VPC_Q_ENABLE)) != 0) return -1;
    virtio_pci_layout l{};
    l.notify.len = d->notify_len;
    l.notify_mult = d->notify_mult;
    uint32_t off;
    if (virtio_pci_notify_at(&l, mmio_read16(at(d, VPC_Q_NOTIFY_OFF)), &off) != 0) return -1;
    mmio_write16(at(d, VPC_Q_SIZE), q->size);
    write64(d, VPC_Q_DESC, q->phys);
    write64(d, VPC_Q_DRIVER, q->phys + virtq_avail_off(q->size));
    write64(d, VPC_Q_DEVICE, q->phys + virtq_used_off(q->size));
    d->qnotify[qi] = d->notify_base + off;
    // Before the queue is enabled (4.1.5.1.3). Refused: the whole device
    // goes back to INTx, which it uses once MSI-X is off.
    if (d->vectors && !set_vector(d, VPC_Q_MSIX, d->qvector[qi], 2u << qi)) msix_off(d);
    mmio_write16(at(d, VPC_Q_ENABLE), 1);
    return 0;
}

void notify(virtio_dev *d, int qi) {
    if (qi >= 0 && qi < VIRTIO_MAX_QUEUES && d->qnotify[qi]) mmio_write16(d->qnotify[qi], static_cast<uint16_t>(qi));
}

// Reading the ISR byte clears it and lowers INTx (4.1.4.5, observed).
uint32_t isr(virtio_dev *d) { return mmio_read8(d->isr_reg) & (VIRTIO_PCI_ISR_QUEUE | VIRTIO_PCI_ISR_CONFIG); }

uint32_t generation(virtio_dev *d) { return mmio_read8(at(d, VPC_GENERATION)); }

// The device structure: reads past its end give 0, writes there are dropped.
bool fits(const virtio_dev *d, uint32_t off, uint32_t n) {
    return d->devcfg && off <= d->devcfg_len && n <= d->devcfg_len - off;
}
uint8_t cfg8(virtio_dev *d, uint32_t off) { return fits(d, off, 1) ? mmio_read8(d->devcfg + off) : 0; }
uint32_t cfg32(virtio_dev *d, uint32_t off) { return fits(d, off, 4) ? mmio_read32(d->devcfg + off) : 0; }
void cfg_write8(virtio_dev *d, uint32_t off, uint8_t v) {
    if (fits(d, off, 1)) mmio_write8(d->devcfg + off, v);
}
void cfg_write32(virtio_dev *d, uint32_t off, uint32_t v) {
    if (fits(d, off, 4)) mmio_write32(d->devcfg + off, v);
}

// The handlers are set by now (virtio_ready): let the vectors through, or
// join the INTx line.
int irq(virtio_dev *d, void (*h)(void *)) {
    if (!d->vectors) return pci_intx_register(d->pci - 1, h, d, &d->intid);
    for (uint32_t e = 0; e < d->vectors; e++)
        mmio_write32(d->msix_table + e * MSIX_ENTRY_BYTES + MSIX_CONTROL, 0);
    const pci_func *f = pci_get(d->pci - 1);
    kprintf("c2o: virtio: pci %02x:%02x.%u: MSI-X, %u vector%s, irq %u%s\n", PCI_BUS(f->bdf), PCI_DEV(f->bdf),
            PCI_FN(f->bdf), d->vectors, d->vectors == 1 ? "" : "s", d->intid,
            d->vectors == 1 ? " for everything" : "");
    return 0;
}
int start(virtio_dev *d) {
    if (pci_set_master(d->pci - 1) != 0) return -1;
    msix_start(d);
    return 0;
}
void stop(virtio_dev *d) {
    msix_off(d);
    pci_clear_master(d->pci - 1);
}

const virtio_ops pci_ops = {
    get_status, set_status, get_features, set_features, queue_max, queue_program, notify, isr, generation,
    cfg8, cfg32, cfg_write8, cfg_write32, irq, start, stop,
};

}  // namespace

extern "C" int virtio_pci_probe(void) {
    int found = 0;
    for (int i = 0; i < pci_count(); i++) {
        const pci_func *f = pci_get(i);
        uint32_t type = virtio_pci_type(f->vendor, f->device);
        if (!type || !f->decode) continue;
        virtio_pci_layout l;
        if (virtio_pci_find(pci_kcfg(), f, &l) != 0) {
            kprintf("c2o: virtio: pci %02x:%02x.%u: no usable virtio structures\n", PCI_BUS(f->bdf),
                    PCI_DEV(f->bdf), PCI_FN(f->bdf));
            continue;
        }
        // Each BAR the structures use, mapped once (ioremap space is finite).
        uintptr_t bars[6] = {};
        const virtio_pci_region *rs[4] = { &l.common, &l.notify, &l.isr, &l.device };
        bool ok = true;
        for (int k = 0; k < 4 && ok; k++) {
            if (k == 3 && !l.has_device) break;
            if (!bars[rs[k]->bar]) bars[rs[k]->bar] = pci_bar_map(f, rs[k]->bar);
            ok = bars[rs[k]->bar] != 0;
        }
        virtio_dev *d = ok ? virtio_slot() : nullptr;
        if (!d) {
            kprintf("c2o: virtio: pci %02x:%02x.%u: %s\n", PCI_BUS(f->bdf), PCI_DEV(f->bdf), PCI_FN(f->bdf),
                    ok ? "too many devices" : "can't map its BARs");
            if (ok) break;
            continue;
        }
        d->ops = &pci_ops;
        d->pci = i + 1;
        d->version = 2;
        d->device_id = type;
        d->common = bars[l.common.bar] + l.common.off;
        d->isr_reg = bars[l.isr.bar] + l.isr.off;
        d->notify_base = bars[l.notify.bar] + l.notify.off;
        d->notify_len = l.notify.len;
        d->notify_mult = l.notify_mult;
        if (l.has_device) {
            d->devcfg = bars[l.device.bar] + l.device.off;
            d->devcfg_len = l.device.len;
        }
        d->phys = f->bar[l.common.bar].cpu + l.common.off;
        pci_msix m;
        if (pci_msix_find(pci_kcfg(), f, &m) == 0) {
            if (!bars[m.bar]) bars[m.bar] = pci_bar_map(f, static_cast<int>(m.bar));
            if (bars[m.bar]) {                               // else: INTx
                d->msix_table = bars[m.bar] + m.off;
                d->msix_at = m.at;
                d->msix_size = m.vectors;
            }
        }
        virtio_commit(d);
        kprintf("c2o: virtio: pci %02x:%02x.%u: type %u\n", PCI_BUS(f->bdf), PCI_DEV(f->bdf), PCI_FN(f->bdf), type);
        found++;
    }
    return found;
}
