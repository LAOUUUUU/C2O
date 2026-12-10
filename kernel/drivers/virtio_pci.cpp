// virtio over PCI (G-utm P3, decision 028), from the OASIS virtio 1.3
// specification's section 4.1 (research/g-utm-pci/EXTERNAL-virtio-pci.md):
// modern functions only (vendor 0x1af4, the modern and the transitional
// ids, always through their virtio capabilities; a transitional device's
// legacy I/O BAR is never used). The structures are located by
// virtio_pci_find (virtio_pci_core.cpp). Fields are accessed as wide as
// they are (4.1.3.1), 64-bit ones as two 32-bit halves, low first. INTx
// only: the ISR byte says whether the shared line was ours and lowers it
// (MSI-X is P4). Bus mastering is turned on before DRIVER_OK (observed:
// docs/CLEANROOM.md). Our own code.
#include "virtio.h"
#include "virtio_pci.h"
#include "kernel.h"
#include "mmio.h"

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
// puts it back.
uint32_t queue_max(virtio_dev *d, int qi) {
    mmio_write16(at(d, VPC_Q_SELECT), static_cast<uint16_t>(qi));
    return mmio_read16(at(d, VPC_Q_SIZE));
}

void write64(virtio_dev *d, uint32_t off, uint64_t v) {
    mmio_write32(at(d, off), static_cast<uint32_t>(v));
    mmio_write32(at(d, off + 4), static_cast<uint32_t>(v >> 32));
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

int irq(virtio_dev *d, void (*h)(void *)) { return pci_intx_register(d->pci - 1, h, d, &d->intid); }
int start(virtio_dev *d) { return pci_set_master(d->pci - 1); }
void stop(virtio_dev *d) { pci_clear_master(d->pci - 1); }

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
        virtio_commit(d);
        kprintf("c2o: virtio: pci %02x:%02x.%u: type %u\n", PCI_BUS(f->bdf), PCI_DEV(f->bdf), PCI_FN(f->bdf), type);
        found++;
    }
    return found;
}
