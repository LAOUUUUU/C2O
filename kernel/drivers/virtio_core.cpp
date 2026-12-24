// The virtio device core (G2, made transport-neutral in G-utm P3, decision
// 028): the general initialisation of the virtio specification's section
// 3.1 (reset, ACKNOWLEDGE, DRIVER, features, FEATURES_OK, queues,
// DRIVER_OK), queues, the interrupt, abandoning a device and the panic
// path. Each transport (virtio_mmio.cpp, virtio_pci.cpp) supplies the
// register access through struct virtio_ops. Our own code.
#include "virtio.h"
#include "kernel.h"
extern "C" {
#include "kmalloc.h"
}
#include "pmm.h"
#include "vm.h"

namespace {

enum : uint32_t { ACKNOWLEDGE = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8, NEEDS_RESET = 64, FAILED = 128 };

// Each device on the heap as it is found (7.5 KiB each: 32 static slots
// were 240 KiB, too much for the small-ram machine). Never freed: drivers
// keep pointers.
virtio_dev *devs[VIRTIO_MAX_DEVICES];
int ndevs;
int counts[32];
bool probed;

// Reset and wait for the status to read 0 (it may finish later). Bounded.
int reset(virtio_dev *d) {
    d->ops->set_status(d, 0);
    for (int i = 0; i < 1000000; i++)
        if (d->ops->get_status(d) == 0) return 0;
    return -1;
}

void fail(virtio_dev *d, const char *why) {
    d->ops->set_status(d, d->ops->get_status(d) | FAILED);
    kprintf("c2o: virtio: device %u at %p: %s\n", d->device_id, (void *)d->phys, why);
}

// MMIO's line is edge-triggered on virt but stays high while any status bit
// is set, and PCI's INTx is a level: either way, loop until no cause is left
// (a cause that arrives between the read and the acknowledgement would
// otherwise be lost on MMIO). MSI-X vectors don't come here: they call
// virtio_interrupt with their own causes.
void interrupt(void *ctx) {
    virtio_dev *d = static_cast<virtio_dev *>(ctx);
    for (int round = 0; round < 64; round++) {
        uint32_t st = d->ops->isr(d) & (VIRTIO_INT_USED | VIRTIO_INT_CONFIG);
        if (!st) return;
        virtio_interrupt(d, st);
    }
}

}  // namespace

extern "C" void virtio_interrupt(struct virtio_dev *d, uint32_t causes) {
    d->interrupts = d->interrupts + 1;
    virtio_handler used = __atomic_load_n(&d->on_used, __ATOMIC_ACQUIRE);   // abandon may clear it meanwhile
    if ((causes & VIRTIO_INT_USED) && used) used(d);
    if (!(causes & VIRTIO_INT_CONFIG)) return;
    if ((d->ops->get_status(d) & NEEDS_RESET) && !d->needs_reset) {
        d->needs_reset = 1;
        kprintf("c2o: virtio: device %u at %p needs a reset; its queues stop\n", d->device_id, (void *)d->phys);
        uint64_t fl = spin_lock_irqsave(&d->lock);
        for (int q = 0; q < d->nq; q++) d->q[q].broken = 1;
        spin_unlock_irqrestore(&d->lock, fl);
    }
    virtio_handler cfg = __atomic_load_n(&d->on_config, __ATOMIC_ACQUIRE);
    if (cfg) cfg(d);
}

extern "C" const char *virtio_transport(const struct virtio_dev *d) {
    return d->pci ? "pci" : d->version == 1 ? "legacy" : "modern";
}

extern "C" struct virtio_dev *virtio_slot(void) {
    if (ndevs >= VIRTIO_MAX_DEVICES) return nullptr;
    if (!devs[ndevs]) devs[ndevs] = static_cast<virtio_dev *>(kmalloc(sizeof(virtio_dev)));
    if (!devs[ndevs]) return nullptr;
    memset(devs[ndevs], 0, sizeof *devs[ndevs]);       // a slot found unusable before is used again
    return devs[ndevs];
}

extern "C" void virtio_commit(struct virtio_dev *d) {
    d->index = d->device_id < 32 ? counts[d->device_id]++ : 0;
    d->lock = SPINLOCK_INIT("virtio", LOCK_RANK_VIRTIO);
    ndevs++;
}

extern "C" void virtio_probe(const struct fdt *f) {
    if (probed) return;
    probed = true;
    int m = virtio_mmio_probe(f);
    // QEMU fills its slots from the top address down; DTB order is fine as
    // long as it is the same every boot.
    if (m) kprintf("c2o: virtio: %d device%s on mmio\n", m, m == 1 ? "" : "s");
    int p = virtio_pci_probe();
    if (p) kprintf("c2o: virtio: %d device%s on pci\n", p, p == 1 ? "" : "s");
}

extern "C" struct virtio_dev *virtio_find(uint32_t device_id, int nth) {
    for (int i = 0; i < ndevs; i++)
        if (devs[i]->device_id == device_id && nth-- == 0) return devs[i];
    return nullptr;
}

extern "C" int virtio_count(uint32_t device_id) {
    int n = 0;
    for (int i = 0; i < ndevs; i++) n += devs[i]->device_id == device_id;
    return n;
}

extern "C" int virtio_begin(struct virtio_dev *d, uint64_t want) {
    if (!d || d->claimed) return -1;
    d->claimed = 1;
    if (reset(d) != 0) {
        fail(d, "reset never finished");
        return -1;
    }
    if (d->ops->start && d->ops->start(d) != 0) {
        fail(d, "can't start its transport");
        return -1;
    }
    d->ops->set_status(d, ACKNOWLEDGE);
    d->ops->set_status(d, ACKNOWLEDGE | DRIVER);
    uint64_t offered = d->ops->get_features(d);
    if (d->version >= 2) {
        if (!(offered & VIRTIO_F_VERSION_1)) {
            fail(d, "modern transport without VIRTIO_F_VERSION_1");
            return -1;
        }
        want |= VIRTIO_F_VERSION_1;
    } else {
        want &= 0xffffffffu;                         // legacy: 32 feature bits
    }
    uint64_t use = offered & want;
    d->ops->set_features(d, use);
    if (d->version >= 2) {
        d->ops->set_status(d, ACKNOWLEDGE | DRIVER | FEATURES_OK);
        if (!(d->ops->get_status(d) & FEATURES_OK)) {
            fail(d, "features refused");
            return -1;
        }
    }
    d->features = use;
    return 0;
}

extern "C" int virtio_queue_setup(struct virtio_dev *d, int qi, unsigned max) {
    if (!d || qi < 0 || qi >= VIRTIO_MAX_QUEUES) return -1;
    uint32_t dev_max = d->ops->queue_max(d, qi);
    if (!dev_max) return -1;
    unsigned n = 1;
    while (n * 2 <= max && n * 2 <= dev_max && n * 2 <= VQ_MAX) n *= 2;
    size_t bytes = virtq_bytes(n);
    unsigned order = 0;
    while ((PAGE_SIZE << order) < bytes) order++;
    uint64_t phys = pmm_alloc(order);
    if (!phys) return -1;
    void *mem = reinterpret_cast<void *>(phys_to_virt(phys));
    memset(mem, 0, PAGE_SIZE << order);
    if (virtq_init(&d->q[qi], n, mem, phys) != 0 || d->ops->queue_program(d, qi, &d->q[qi]) != 0) {
        pmm_free(phys, order);
        return -1;
    }
    d->qmem[qi] = phys;
    d->qorder[qi] = order;
    if (qi + 1 > d->nq) d->nq = qi + 1;
    return 0;
}

extern "C" int virtio_ready(struct virtio_dev *d, virtio_handler on_used, virtio_handler on_config) {
    d->on_used = on_used;
    d->on_config = on_config;
    if (d->ops->irq(d, interrupt) != 0) {
        fail(d, "can't register its interrupt");
        return -1;
    }
    uint32_t st = ACKNOWLEDGE | DRIVER | (d->version >= 2 ? FEATURES_OK : 0) | DRIVER_OK;
    __asm__ volatile("dsb sy" ::: "memory");          // queues in memory before DRIVER_OK
    d->ops->set_status(d, st);
    if (d->ops->get_status(d) & NEEDS_RESET) {
        fail(d, "needs a reset right after start");
        return -1;
    }
    return 0;
}

// Disk lane D1: abandon may run while the device is in use (a block device
// that broke the protocol), so the queues are taken away under the device
// lock first (virtio_add and virtio_get_used then refuse), and their memory
// goes back only once the reset has finished (until then the device may
// still write into it; if it never finishes, the memory is kept).
extern "C" int virtio_abandon(struct virtio_dev *d) {
    if (!d) return -1;
    uint64_t mem[VIRTIO_MAX_QUEUES] = {};
    unsigned order[VIRTIO_MAX_QUEUES] = {};
    uint64_t fl = spin_lock_irqsave(&d->lock);
    __atomic_store_n(&d->on_used, nullptr, __ATOMIC_RELEASE);
    __atomic_store_n(&d->on_config, nullptr, __ATOMIC_RELEASE);
    for (int q = 0; q < d->nq; q++) {
        d->q[q].broken = 1;
        mem[q] = d->qmem[q];
        order[q] = d->qorder[q];
        d->qmem[q] = 0;
    }
    d->nq = 0;
    spin_unlock_irqrestore(&d->lock, fl);
    int r = reset(d);
    d->ops->set_status(d, FAILED);
    if (d->ops->stop) d->ops->stop(d);
    if (r != 0) {
        kprintf("c2o: virtio: device %u at %p never finished its reset; its queue memory is kept\n", d->device_id,
                (void *)d->phys);
        return -1;
    }
    for (int q = 0; q < VIRTIO_MAX_QUEUES; q++)
        if (mem[q]) pmm_free(mem[q], order[q]);
    return 0;
}

extern "C" void virtio_kick(struct virtio_dev *d, int qi) {
    __asm__ volatile("dsb sy" ::: "memory");          // ring writes before the doorbell
    d->ops->notify(d, qi);
}

extern "C" int virtio_add(struct virtio_dev *d, int qi, const struct vbuf *b, int n, void *cookie, int kick) {
    if (!d || qi < 0 || qi >= VIRTIO_MAX_QUEUES) return -1;
    uint64_t fl = spin_lock_irqsave(&d->lock);
    int h = qi < d->nq ? virtq_add(&d->q[qi], b, n, cookie) : -1;   // nq is 0 once abandoned
    spin_unlock_irqrestore(&d->lock, fl);
    if (h >= 0 && kick) virtio_kick(d, qi);
    return h;
}

extern "C" int virtio_get_used(struct virtio_dev *d, int qi, void **cookie, uint32_t *len) {
    if (!d || qi < 0 || qi >= VIRTIO_MAX_QUEUES) return -1;
    uint64_t fl = spin_lock_irqsave(&d->lock);
    int r = qi < d->nq ? virtq_get_used(&d->q[qi], cookie, len) : -1;
    spin_unlock_irqrestore(&d->lock, fl);
    return r;
}

extern "C" int virtio_cfg_read(struct virtio_dev *d, uint32_t off, void *out, uint32_t n) {
    uint8_t *o = static_cast<uint8_t *>(out);
    for (int tries = 0; tries < 100; tries++) {
        uint32_t gen = d->version >= 2 ? d->ops->generation(d) : 0;
        for (uint32_t i = 0; i < n; i++) o[i] = d->ops->cfg8(d, off + i);
        if (d->version < 2 || d->ops->generation(d) == gen) return 0;
    }
    return -1;
}

extern "C" uint8_t virtio_cfg8(struct virtio_dev *d, uint32_t off) { return d->ops->cfg8(d, off); }
extern "C" uint32_t virtio_cfg32(struct virtio_dev *d, uint32_t off) { return d->ops->cfg32(d, off); }
extern "C" void virtio_cfg_write8(struct virtio_dev *d, uint32_t off, uint8_t v) { d->ops->cfg_write8(d, off, v); }
extern "C" void virtio_cfg_write32(struct virtio_dev *d, uint32_t off, uint32_t v) { d->ops->cfg_write32(d, off, v); }

// The panic path: no locks, no interrupts, no allocation. The device's
// queues and resources are forgotten by the reset; queue 0 comes back in
// the memory the caller set aside, other queues stay off. (Bus mastering,
// on PCI, stays as virtio_begin left it.)
extern "C" int virtio_panic_restart(struct virtio_dev *d, struct virtq *q, unsigned n, void *mem, uint64_t phys) {
    if (!d || reset(d) != 0) return -1;
    d->ops->set_status(d, ACKNOWLEDGE);
    d->ops->set_status(d, ACKNOWLEDGE | DRIVER);
    d->ops->set_features(d, d->features);
    if (d->version >= 2) d->ops->set_status(d, ACKNOWLEDGE | DRIVER | FEATURES_OK);
    uint8_t *m = static_cast<uint8_t *>(mem);
    for (size_t i = 0; i < virtq_bytes(n); i++) m[i] = 0;
    if (virtq_init(q, n, mem, phys) != 0 || d->ops->queue_program(d, 0, q) != 0) return -1;
    __asm__ volatile("dsb sy" ::: "memory");
    d->ops->set_status(d, ACKNOWLEDGE | DRIVER | (d->version >= 2 ? FEATURES_OK : 0) | DRIVER_OK);
    return 0;
}

extern "C" void virtio_panic_kick(struct virtio_dev *d, int qi) { virtio_kick(d, qi); }
