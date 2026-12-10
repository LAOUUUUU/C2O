// virtio over PCI, the pure part (G-utm P3, decision 028): device types and
// the vendor capabilities that locate a function's structures, from the
// OASIS virtio 1.3 specification, 4.1.2 and 4.1.4 (see
// kernel/include/virtio_pci.h). Our own code.
#include "virtio_pci.h"

namespace {

bool is_mem(const pci_bar &b) { return b.kind == PCI_BAR_MEM32 || b.kind == PCI_BAR_MEM64; }

// Checks one capability's structure and fills r: the BAR, the bounds, the
// alignment and the minimum length for its type.
bool usable(const pci_func &f, uint32_t type, uint32_t bar, uint32_t off, uint32_t len, virtio_pci_region &r) {
    if (bar > 5 || !f.bar[bar].placed || !is_mem(f.bar[bar])) return false;
    if (!len || static_cast<uint64_t>(off) + len > f.bar[bar].size) return false;
    switch (type) {
    case VIRTIO_PCI_COMMON: if (off % 4 || len < VPC_MIN_LEN) return false; break;
    case VIRTIO_PCI_NOTIFY: if (off % 2 || len < 2) return false; break;
    case VIRTIO_PCI_DEVICE: if (off % 4) return false; break;
    default: break;                                          // ISR: any byte
    }
    r.bar = static_cast<uint8_t>(bar);
    r.off = off;
    r.len = len;
    return true;
}

}  // namespace

extern "C" uint32_t virtio_pci_type(uint16_t vendor, uint16_t device) {
    if (vendor != VIRTIO_PCI_VENDOR) return 0;
    if (device > 0x1040 && device <= 0x107f) return device - 0x1040u;
    switch (device) {                                        // the transitional ids (4.1.2.1)
    case 0x1000: return 1;                                   // network
    case 0x1001: return 2;                                   // block
    case 0x1002: return 5;                                   // memory balloon
    case 0x1003: return 3;                                   // console
    case 0x1004: return 8;                                   // SCSI host
    case 0x1005: return 4;                                   // entropy source
    case 0x1009: return 9;                                   // 9P transport
    default: return 0;
    }
}

extern "C" int virtio_pci_find(const struct pci_cfg *c, const struct pci_func *f, struct virtio_pci_layout *l) {
    *l = virtio_pci_layout{};
    bool have[5] = {};
    uint8_t id;
    for (uint32_t p = pci_cap_next(c, f->bdf, 0, &id); p; p = pci_cap_next(c, f->bdf, p, &id)) {
        if (id != VIRTIO_PCI_CAP_ID || p + 16 > 256) continue;
        uint32_t d0 = c->read(c->ctx, f->bdf, p);
        uint32_t cap_len = d0 >> 16 & 0xff, type = d0 >> 24;
        if (type < VIRTIO_PCI_COMMON || type > VIRTIO_PCI_DEVICE || have[type] || cap_len < 16) continue;
        uint32_t bar = c->read(c->ctx, f->bdf, p + 4) & 0xff;
        uint32_t off = c->read(c->ctx, f->bdf, p + 8), len = c->read(c->ctx, f->bdf, p + 12);
        uint32_t mult = 0;
        if (type == VIRTIO_PCI_NOTIFY) {
            if (cap_len < 20 || p + 20 > 256) continue;
            mult = c->read(c->ctx, f->bdf, p + 16);
            if (mult && (mult % 2 || (mult & (mult - 1)))) continue;   // 0 or an even power of two
        }
        virtio_pci_region *r = type == VIRTIO_PCI_COMMON ? &l->common
                             : type == VIRTIO_PCI_NOTIFY ? &l->notify
                             : type == VIRTIO_PCI_ISR    ? &l->isr
                                                         : &l->device;
        if (!usable(*f, type, bar, off, len, *r)) continue;
        if (type == VIRTIO_PCI_NOTIFY) l->notify_mult = mult;
        have[type] = true;
    }
    l->has_device = have[VIRTIO_PCI_DEVICE];
    return have[VIRTIO_PCI_COMMON] && have[VIRTIO_PCI_NOTIFY] && have[VIRTIO_PCI_ISR] ? 0 : -1;
}

extern "C" int virtio_pci_notify_at(const struct virtio_pci_layout *l, uint16_t qoff, uint32_t *off) {
    uint64_t at = static_cast<uint64_t>(qoff) * l->notify_mult;
    if (at + 2 > l->notify.len) return -1;
    *off = l->notify.off + static_cast<uint32_t>(at);
    return 0;
}
