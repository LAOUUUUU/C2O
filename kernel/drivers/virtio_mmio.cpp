// virtio over MMIO (G2), from the virtio specification's section 4.2 and
// its legacy interface, plus the general initialisation steps of section
// 3.1 (reset, ACKNOWLEDGE, DRIVER, features, FEATURES_OK, queues,
// DRIVER_OK). QEMU's virt machine presents legacy (Version 1) transports
// unless -global virtio-mmio.force-legacy=false; both are handled: legacy
// uses GuestPageSize/QueueAlign/QueuePFN and 32 feature bits, modern the
// three queue addresses, QueueReady and VIRTIO_F_VERSION_1. Registers are
// 32-bit plain LDR/STR (mmio.h, for Apple's hypervisor). Our own code.
#include "virtio.h"
#include "fdt.h"
#include "irq.h"
#include "kernel.h"
#include "mmio.h"
#include "pmm.h"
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
enum : uint32_t { ACKNOWLEDGE = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8, NEEDS_RESET = 64, FAILED = 128 };
enum : uint32_t { INT_USED = 1, INT_CONFIG = 2 };

virtio_dev devs[VIRTIO_MAX_DEVICES];
int ndevs;
bool probed;

inline uint32_t rd(const virtio_dev *d, uintptr_t r) { return mmio_read32(d->base + r); }
inline void wr(const virtio_dev *d, uintptr_t r, uint32_t v) { mmio_write32(d->base + r, v); }
inline uint8_t rd8(const virtio_dev *d, uintptr_t r) {
    uint32_t v;
    __asm__ volatile("ldrb %w0, [%1]" : "=r"(v) : "r"(d->base + r) : "memory");
    return static_cast<uint8_t>(v);
}
inline void wr8(const virtio_dev *d, uintptr_t r, uint8_t v) {
    __asm__ volatile("strb %w0, [%1]" : : "r"(static_cast<uint32_t>(v)), "r"(d->base + r) : "memory");
}

// Reset and wait for Status to read 0 (Version 3 may finish later). Bounded.
int reset(virtio_dev *d) {
    wr(d, STATUS, 0);
    for (int i = 0; i < 1000000; i++)
        if (rd(d, STATUS) == 0) return 0;
    return -1;
}

void fail(virtio_dev *d, const char *why) {
    wr(d, STATUS, rd(d, STATUS) | FAILED);
    kprintf("c2o: virtio: device %u at %p: %s\n", d->device_id, (void *)d->phys, why);
}

// Point the device at queue qi's memory (q already initialised).
int program_queue(virtio_dev *d, int qi, const virtq *q) {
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

// The line is edge-triggered on virt but stays high while any status bit
// is set: a bit that arrives between our read and our ACK would leave it
// high with no new edge, so loop until the status reads 0.
void interrupt(void *ctx) {
    virtio_dev *d = static_cast<virtio_dev *>(ctx);
    d->interrupts = d->interrupts + 1;
    for (int round = 0; round < 64; round++) {
        uint32_t st = rd(d, INTERRUPT_STATUS) & (INT_USED | INT_CONFIG);
        if (!st) return;
        wr(d, INTERRUPT_ACK, st);
        virtio_handler used = __atomic_load_n(&d->on_used, __ATOMIC_ACQUIRE);   // abandon may clear it meanwhile
        if ((st & INT_USED) && used) used(d);
        if (st & INT_CONFIG) {
            if ((rd(d, STATUS) & NEEDS_RESET) && !d->needs_reset) {
                d->needs_reset = 1;
                kprintf("c2o: virtio: device %u at %p needs a reset; its queues stop\n", d->device_id,
                        (void *)d->phys);
                uint64_t fl = spin_lock_irqsave(&d->lock);
                for (int q = 0; q < d->nq; q++) d->q[q].broken = 1;
                spin_unlock_irqrestore(&d->lock, fl);
            }
            virtio_handler cfg = __atomic_load_n(&d->on_config, __ATOMIC_ACQUIRE);
            if (cfg) cfg(d);
        }
    }
}

}  // namespace

extern "C" void virtio_probe(const struct fdt *f) {
    if (probed) return;
    probed = true;
    int counts[32] = {};
    for (int node = fdt_find_compatible(f, "virtio,mmio", -1); node >= 0 && ndevs < VIRTIO_MAX_DEVICES;
         node = fdt_find_compatible(f, "virtio,mmio", node)) {
        uint64_t addr, size;
        uint32_t intid;
        int edge;
        if (fdt_reg(f, node, 0, &addr, &size) != 0 || size < CONFIG) continue;
        if (fdt_interrupt(f, node, 0, &intid, &edge) != 0) continue;
        uintptr_t base = ioremap(addr, size);
        if (!base) continue;
        virtio_dev *d = &devs[ndevs];
        d->base = base;
        if (rd(d, MAGIC) != MAGIC_VALUE) continue;
        d->version = rd(d, VERSION);
        d->device_id = rd(d, DEVICE_ID);
        if (d->device_id == 0) continue;            // an empty slot: no error
        if (d->version < 1 || d->version > 3) {
            kprintf("c2o: virtio: %p: unknown transport version %u\n", (void *)addr, d->version);
            continue;
        }
        d->phys = addr;
        d->intid = intid;
        d->edge = edge;
        d->index = d->device_id < 32 ? counts[d->device_id]++ : 0;
        d->lock = SPINLOCK_INIT("virtio", LOCK_RANK_VIRTIO);
        ndevs++;
    }
    // QEMU fills its slots from the top address down; DTB order is fine as
    // long as it is the same every boot.
    if (ndevs) kprintf("c2o: virtio: %d device%s on mmio\n", ndevs, ndevs == 1 ? "" : "s");
}

extern "C" struct virtio_dev *virtio_find(uint32_t device_id, int nth) {
    for (int i = 0; i < ndevs; i++)
        if (devs[i].device_id == device_id && nth-- == 0) return &devs[i];
    return nullptr;
}

extern "C" int virtio_count(uint32_t device_id) {
    int n = 0;
    for (int i = 0; i < ndevs; i++) n += devs[i].device_id == device_id;
    return n;
}

extern "C" int virtio_begin(struct virtio_dev *d, uint64_t want) {
    if (!d || d->claimed) return -1;
    d->claimed = 1;
    if (reset(d) != 0) {
        fail(d, "reset never finished");
        return -1;
    }
    wr(d, STATUS, ACKNOWLEDGE);
    wr(d, STATUS, ACKNOWLEDGE | DRIVER);
    wr(d, DEVICE_FEATURES_SEL, 0);
    uint64_t offered = rd(d, DEVICE_FEATURES);
    if (d->version >= 2) {
        wr(d, DEVICE_FEATURES_SEL, 1);
        offered |= static_cast<uint64_t>(rd(d, DEVICE_FEATURES)) << 32;
        if (!(offered & VIRTIO_F_VERSION_1)) {
            fail(d, "modern transport without VIRTIO_F_VERSION_1");
            return -1;
        }
        want |= VIRTIO_F_VERSION_1;
    } else {
        want &= 0xffffffffu;                         // legacy: 32 feature bits
    }
    uint64_t use = offered & want;
    wr(d, DRIVER_FEATURES_SEL, 0);
    wr(d, DRIVER_FEATURES, static_cast<uint32_t>(use));
    if (d->version >= 2) {
        wr(d, DRIVER_FEATURES_SEL, 1);
        wr(d, DRIVER_FEATURES, static_cast<uint32_t>(use >> 32));
        wr(d, STATUS, ACKNOWLEDGE | DRIVER | FEATURES_OK);
        if (!(rd(d, STATUS) & FEATURES_OK)) {
            fail(d, "features refused");
            return -1;
        }
    } else {
        wr(d, GUEST_PAGE_SIZE, 4096);
    }
    d->features = use;
    return 0;
}

extern "C" int virtio_queue_setup(struct virtio_dev *d, int qi, unsigned max) {
    if (!d || qi < 0 || qi >= VIRTIO_MAX_QUEUES) return -1;
    wr(d, QUEUE_SEL, static_cast<uint32_t>(qi));
    uint32_t dev_max = rd(d, QUEUE_NUM_MAX);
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
    if (virtq_init(&d->q[qi], n, mem, phys) != 0 || program_queue(d, qi, &d->q[qi]) != 0) {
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
    if (irq_register(d->intid, d->edge, interrupt, d) != 0) {
        fail(d, "can't register its interrupt");
        return -1;
    }
    uint32_t st = ACKNOWLEDGE | DRIVER | (d->version >= 2 ? FEATURES_OK : 0) | DRIVER_OK;
    __asm__ volatile("dsb sy" ::: "memory");          // queues in memory before DRIVER_OK
    wr(d, STATUS, st);
    if (rd(d, STATUS) & NEEDS_RESET) {
        fail(d, "needs a reset right after start");
        return -1;
    }
    return 0;
}

// Disk lane D1: abandon may now run while the device is in use (a block
// device that broke the protocol), so the queues are taken away under the
// device lock first (virtio_add and virtio_get_used then refuse), and their
// memory goes back only once the reset has finished (until then the device
// may still write into it; if it never finishes, the memory is kept).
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
    wr(d, STATUS, FAILED);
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
    wr(d, QUEUE_NOTIFY, static_cast<uint32_t>(qi));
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
        uint32_t gen = d->version >= 2 ? rd(d, CONFIG_GENERATION) : 0;
        for (uint32_t i = 0; i < n; i++) o[i] = rd8(d, CONFIG + off + i);
        if (d->version < 2 || rd(d, CONFIG_GENERATION) == gen) return 0;
    }
    return -1;
}

extern "C" uint8_t virtio_cfg8(struct virtio_dev *d, uint32_t off) { return rd8(d, CONFIG + off); }

extern "C" uint32_t virtio_cfg32(struct virtio_dev *d, uint32_t off) {
    // A 32-bit field: one aligned 32-bit access (the spec's rule), which
    // reads the device's little-endian value on both transports.
    return rd(d, CONFIG + off);
}

extern "C" void virtio_cfg_write8(struct virtio_dev *d, uint32_t off, uint8_t v) { wr8(d, CONFIG + off, v); }
extern "C" void virtio_cfg_write32(struct virtio_dev *d, uint32_t off, uint32_t v) { wr(d, CONFIG + off, v); }

// The panic path: no locks, no interrupts, no allocation. The device's
// queues and resources are forgotten by the reset; queue 0 comes back in
// the memory the caller set aside, other queues stay off.
extern "C" int virtio_panic_restart(struct virtio_dev *d, struct virtq *q, unsigned n, void *mem, uint64_t phys) {
    if (!d || reset(d) != 0) return -1;
    wr(d, STATUS, ACKNOWLEDGE);
    wr(d, STATUS, ACKNOWLEDGE | DRIVER);
    wr(d, DRIVER_FEATURES_SEL, 0);
    wr(d, DRIVER_FEATURES, static_cast<uint32_t>(d->features));
    if (d->version >= 2) {
        wr(d, DRIVER_FEATURES_SEL, 1);
        wr(d, DRIVER_FEATURES, static_cast<uint32_t>(d->features >> 32));
        wr(d, STATUS, ACKNOWLEDGE | DRIVER | FEATURES_OK);
    } else {
        wr(d, GUEST_PAGE_SIZE, 4096);
    }
    uint8_t *m = static_cast<uint8_t *>(mem);
    for (size_t i = 0; i < virtq_bytes(n); i++) m[i] = 0;
    if (virtq_init(q, n, mem, phys) != 0 || program_queue(d, 0, q) != 0) return -1;
    __asm__ volatile("dsb sy" ::: "memory");
    wr(d, STATUS, ACKNOWLEDGE | DRIVER | (d->version >= 2 ? FEATURES_OK : 0) | DRIVER_OK);
    return 0;
}

extern "C" void virtio_panic_kick(struct virtio_dev *d, int qi) { virtio_kick(d, qi); }
