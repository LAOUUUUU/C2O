// virtio over MMIO (G2), from the virtio specification's section 4.2 and
// its legacy interface. QEMU's virt machine presents legacy (Version 1)
// transports unless -global virtio-mmio.force-legacy=false; both are
// handled: legacy uses GuestPageSize/QueueAlign/QueuePFN and 32 feature
// bits, modern the three queue addresses, QueueReady and
// VIRTIO_F_VERSION_1. Registers are 32-bit plain LDR/STR (mmio.h, for
// Apple's hypervisor). The device core is virtio_core.cpp (G-utm P3). Our
// own code.
#include "virtio.h"
#include "fdt.h"
#include "irq.h"
#include "kernel.h"
#include "mmio.h"
#include "vm.h"

namespace {

enum : uintptr_t {
    MAGIC = 0x000, VERSION = 0x004, DEVICE_ID = 0x008, VENDOR_ID = 0x00c,
    DEVICE_FEATURES = 0x010, DEVICE_FEATURES_SEL = 0x014,
    DRIVER_FEATURES = 0x020, DRIVER_FEATURES_SEL = 0x024,
    GUEST_PAGE_SIZE = 0x028,                    // legacy
    QUEUE_SEL = 0x030, QUEUE_NUM_MAX = 0x034, QUEUE_NUM = 0x038,
    QUEUE_ALIGN = 0x03c, QUEUE_PFN = 0x040,     // legacy
    QUEUE_READY = 0x044, QUEUE_NOTIFY = 0x050,
    INTERRUPT_STATUS = 0x060, INTERRUPT_ACK = 0x064, STATUS = 0x070,
    QUEUE_DESC_LOW = 0x080, QUEUE_DESC_HIGH = 0x084,
    QUEUE_DRIVER_LOW = 0x090, QUEUE_DRIVER_HIGH = 0x094,
    QUEUE_DEVICE_LOW = 0x0a0, QUEUE_DEVICE_HIGH = 0x0a4,
    CONFIG_GENERATION = 0x0fc, CONFIG = 0x100,
};
constexpr uint32_t MAGIC_VALUE = 0x74726976;    // "virt"

inline uint32_t rd(const virtio_dev *d, uintptr_t r) { return mmio_read32(d->base + r); }
inline void wr(const virtio_dev *d, uintptr_t r, uint32_t v) { mmio_write32(d->base + r, v); }

uint32_t get_status(virtio_dev *d) { return rd(d, STATUS); }
void set_status(virtio_dev *d, uint32_t s) { wr(d, STATUS, s); }

uint64_t get_features(virtio_dev *d) {
    wr(d, DEVICE_FEATURES_SEL, 0);
    uint64_t offered = rd(d, DEVICE_FEATURES);
    if (d->version >= 2) {
        wr(d, DEVICE_FEATURES_SEL, 1);
        offered |= static_cast<uint64_t>(rd(d, DEVICE_FEATURES)) << 32;
    }
    return offered;
}

void set_features(virtio_dev *d, uint64_t f) {
    wr(d, DRIVER_FEATURES_SEL, 0);
    wr(d, DRIVER_FEATURES, static_cast<uint32_t>(f));
    if (d->version >= 2) {
        wr(d, DRIVER_FEATURES_SEL, 1);
        wr(d, DRIVER_FEATURES, static_cast<uint32_t>(f >> 32));
    } else {
        wr(d, GUEST_PAGE_SIZE, 4096);
    }
}

uint32_t queue_max(virtio_dev *d, int qi) {
    wr(d, QUEUE_SEL, static_cast<uint32_t>(qi));
    return rd(d, QUEUE_NUM_MAX);
}

// Point the device at queue qi's memory (q already initialised).
int queue_program(virtio_dev *d, int qi, const virtq *q) {
    wr(d, QUEUE_SEL, static_cast<uint32_t>(qi));
    if (d->version == 1) {
        if (rd(d, QUEUE_PFN) != 0) return -1;
        wr(d, QUEUE_NUM, q->size);
        wr(d, QUEUE_ALIGN, VQ_ALIGN);
        wr(d, QUEUE_PFN, static_cast<uint32_t>(q->phys >> 12));
        return 0;
    }
    if (rd(d, QUEUE_READY) != 0) return -1;
    uint64_t desc = q->phys, avail = q->phys + virtq_avail_off(q->size), used = q->phys + virtq_used_off(q->size);
    wr(d, QUEUE_NUM, q->size);
    wr(d, QUEUE_DESC_LOW, static_cast<uint32_t>(desc));
    wr(d, QUEUE_DESC_HIGH, static_cast<uint32_t>(desc >> 32));
    wr(d, QUEUE_DRIVER_LOW, static_cast<uint32_t>(avail));
    wr(d, QUEUE_DRIVER_HIGH, static_cast<uint32_t>(avail >> 32));
    wr(d, QUEUE_DEVICE_LOW, static_cast<uint32_t>(used));
    wr(d, QUEUE_DEVICE_HIGH, static_cast<uint32_t>(used >> 32));
    wr(d, QUEUE_READY, 1);
    return 0;
}

void notify(virtio_dev *d, int qi) { wr(d, QUEUE_NOTIFY, static_cast<uint32_t>(qi)); }

uint32_t isr(virtio_dev *d) {
    uint32_t st = rd(d, INTERRUPT_STATUS) & 3u;
    if (st) wr(d, INTERRUPT_ACK, st);
    return st;
}

uint32_t generation(virtio_dev *d) { return d->version >= 2 ? rd(d, CONFIG_GENERATION) : 0; }

uint8_t cfg8(virtio_dev *d, uint32_t off) { return mmio_read8(d->base + CONFIG + off); }
// A 32-bit field: one aligned 32-bit access (the spec's rule), which reads
// the device's little-endian value on both versions.
uint32_t cfg32(virtio_dev *d, uint32_t off) { return rd(d, CONFIG + off); }
void cfg_write8(virtio_dev *d, uint32_t off, uint8_t v) { mmio_write8(d->base + CONFIG + off, v); }
void cfg_write32(virtio_dev *d, uint32_t off, uint32_t v) { wr(d, CONFIG + off, v); }

int irq(virtio_dev *d, void (*h)(void *)) { return irq_register(d->intid, d->edge, h, d); }

const virtio_ops mmio_ops = {
    get_status, set_status, get_features, set_features, queue_max, queue_program, notify, isr, generation,
    cfg8, cfg32, cfg_write8, cfg_write32, irq, nullptr, nullptr,
};

}  // namespace

extern "C" int virtio_mmio_probe(const struct fdt *f) {
    int found = 0;
    for (int node = fdt_find_compatible(f, "virtio,mmio", -1); node >= 0;
         node = fdt_find_compatible(f, "virtio,mmio", node)) {
        uint64_t addr, size;
        uint32_t intid;
        int edge;
        if (fdt_reg(f, node, 0, &addr, &size) != 0 || size < CONFIG) continue;
        if (fdt_interrupt(f, node, 0, &intid, &edge) != 0) continue;
        virtio_dev *d = virtio_slot();
        if (!d) break;
        uintptr_t base = ioremap(addr, size);
        if (!base) continue;
        d->base = base;
        if (rd(d, MAGIC) != MAGIC_VALUE) continue;
        d->version = rd(d, VERSION);
        d->device_id = rd(d, DEVICE_ID);
        if (d->device_id == 0) continue;            // an empty slot: no error
        if (d->version < 1 || d->version > 3) {
            kprintf("c2o: virtio: %p: unknown transport version %u\n", (void *)addr, d->version);
            continue;
        }
        d->ops = &mmio_ops;
        d->phys = addr;
        d->intid = intid;
        d->edge = edge;
        virtio_commit(d);
        found++;
    }
    return found;
}
