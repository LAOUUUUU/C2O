/* virtio core (G2): split virtqueues and the device core, over two
 * transports behind an ops table (G-utm P3, decision 028): MMIO (legacy
 * version 1 and modern versions 2-3; QEMU's virt machine defaults to
 * legacy; virtio_mmio.cpp) and PCI (modern, virtio 1.3 4.1;
 * virtio_pci.cpp). MMIO devices are found first, so device indexes and
 * names stay as they were. Split virtqueues. Written from the OASIS virtio specification (the virtio-spec
 * sources, sections 2.7 "Split Virtqueues", 4.2 "Virtio Over MMIO" and its
 * legacy interface, read 2026-12-01). Shared by virtio-gpu, virtio-input and
 * later virtio-blk/net. See docs/modules/display.md. Our own code. */
#ifndef C2O_VIRTIO_H
#define C2O_VIRTIO_H
#include <stddef.h>
#include <stdint.h>
#ifdef C2O_KERNEL
#include "spinlock.h"
#endif
#ifdef __cplusplus
extern "C" {
#endif

/* ---- Split virtqueues (virtio_ring.cpp: pure, host-tested) ---- */
#define VQ_MAX 256                  /* largest queue we use */
#define VQ_ALIGN 4096               /* used ring alignment (legacy QueueAlign) */
#define VRING_DESC_F_NEXT 1
#define VRING_DESC_F_WRITE 2

struct vring_desc {                 /* little-endian, like the target */
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

/* A buffer of a request: device_writes = 1 for buffers the device fills. */
struct vbuf {
    uint64_t phys;
    uint32_t len;
    int device_writes;
};

struct virtq {
    uint16_t size;                  /* power of two, 1..VQ_MAX */
    volatile struct vring_desc *desc;
    volatile uint16_t *avail;       /* flags, idx, ring[size], used_event */
    volatile uint16_t *used;        /* flags, idx, then {u32 id, u32 len}[size] */
    uint64_t phys;                  /* of desc; avail and used follow (virtq_bytes layout) */
    uint16_t free_head, num_free;
    uint16_t last_used, avail_idx;
    uint16_t inflight;              /* requests (chains) the device holds */
    uint16_t chain[VQ_MAX];         /* descriptors in the chain at each head, 0 = free */
    uint32_t wlen[VQ_MAX];          /* bytes the device may write for that chain */
    void *cookie[VQ_MAX];
    int broken;                     /* the device broke the ring rules */
};

/* Bytes for a queue of size n: descriptors, the available ring, then the
 * used ring at the next VQ_ALIGN boundary (the legacy layout, which modern
 * devices accept too). 0 if n is not a power of two in 1..VQ_MAX. */
size_t virtq_bytes(unsigned n);
uint64_t virtq_avail_off(unsigned n);
uint64_t virtq_used_off(unsigned n);
/* mem: virtq_bytes(n) zeroed bytes at physical address phys. 0 or -1. */
int virtq_init(struct virtq *q, unsigned n, void *mem, uint64_t phys);
/* Queue one request (n buffers, read-only ones first) and publish it.
 * Returns its head, or -1 (no room, bad arguments, broken queue). The
 * caller notifies the device. */
int virtq_add(struct virtq *q, const struct vbuf *b, int n, void *cookie);
/* Take one finished request: 1 (cookie and the length the device wrote;
 * 0 for a request with nothing device-writable, whatever the device says),
 * 0 if none, -1 if the device broke the rules (unknown head, length past
 * what it may write, the used index running ahead): the queue is marked
 * broken and gives nothing more. */
int virtq_get_used(struct virtq *q, void **cookie, uint32_t *len);
unsigned virtq_in_flight(const struct virtq *q);

/* ---- Devices and transports (virtio_core.cpp, virtio_mmio.cpp, virtio_pci.cpp) ---- */
#define VIRTIO_MAX_DEVICES 32
#define VIRTIO_MAX_QUEUES 2
#define VIRTIO_ID_GPU 16
#define VIRTIO_ID_INPUT 18
#define VIRTIO_F_VERSION_1 (1ull << 32)

struct fdt;
struct virtio_dev;
typedef void (*virtio_handler)(struct virtio_dev *d);

/* What a transport does; the core (virtio_core.cpp) does the rest. */
struct virtio_ops {
    uint32_t (*get_status)(struct virtio_dev *d);
    void (*set_status)(struct virtio_dev *d, uint32_t s);
    uint64_t (*get_features)(struct virtio_dev *d);           /* what the device offers */
    void (*set_features)(struct virtio_dev *d, uint64_t f);
    uint32_t (*queue_max)(struct virtio_dev *d, int qi);      /* 0: no such queue */
    int (*queue_program)(struct virtio_dev *d, int qi, const struct virtq *q);   /* 0 or -1 */
    void (*notify)(struct virtio_dev *d, int qi);
    uint32_t (*isr)(struct virtio_dev *d);                    /* pending causes (1 used, 2 config), acknowledged */
    uint32_t (*generation)(struct virtio_dev *d);             /* 0 where the transport has none */
    uint8_t (*cfg8)(struct virtio_dev *d, uint32_t off);
    uint32_t (*cfg32)(struct virtio_dev *d, uint32_t off);
    void (*cfg_write8)(struct virtio_dev *d, uint32_t off, uint8_t v);
    void (*cfg_write32)(struct virtio_dev *d, uint32_t off, uint32_t v);
    int (*irq)(struct virtio_dev *d, void (*h)(void *ctx));   /* route the interrupt to h(d): 0 or -1 */
    int (*start)(struct virtio_dev *d);                       /* after the reset in virtio_begin (PCI: bus mastering) */
    void (*stop)(struct virtio_dev *d);                       /* after the reset in virtio_abandon */
};

/* Why a device interrupted (the ISR bits; with MSI-X, the vector says). */
#define VIRTIO_INT_USED 1u
#define VIRTIO_INT_CONFIG 2u

/* One MSI-X vector of a device (PCI, P4): what its handler gets. */
struct virtio_msi {
    struct virtio_dev *d;
    uint32_t causes;                /* VIRTIO_INT_*: both when one vector serves all */
};

struct virtio_dev {
    const struct virtio_ops *ops;
    uintptr_t base;                 /* MMIO: the register block */
    uint64_t phys;                  /* MMIO: its address; PCI: the common structure's */
    uint32_t version;               /* MMIO: 1 legacy, 2 or 3 modern; PCI: 2 (modern rules) */
    uint32_t device_id;
    uint32_t intid;
    int edge;
    uint64_t features;              /* negotiated */
    struct virtq q[VIRTIO_MAX_QUEUES];
    uint64_t qmem[VIRTIO_MAX_QUEUES];    /* physical, from the page allocator */
    unsigned qorder[VIRTIO_MAX_QUEUES];
    int nq;
    int claimed;
    int index;                      /* among devices of its type, in DTB order */
    virtio_handler on_used;         /* interrupt: a queue has used buffers */
    virtio_handler on_config;       /* interrupt: the configuration changed */
    void *priv;
#ifdef C2O_KERNEL
    struct spinlock lock;
#endif
    volatile uint64_t interrupts;   /* interrupts that had a cause for this device */
    int needs_reset;                /* DEVICE_NEEDS_RESET seen: queues marked broken */
    /* PCI (virtio_pci.cpp). */
    int pci;                        /* 1 + index in pci_get(), 0 for MMIO */
    uintptr_t common, isr_reg, notify_base, devcfg;
    uint32_t notify_len, notify_mult, devcfg_len;
    uintptr_t qnotify[VIRTIO_MAX_QUEUES];
    uintptr_t msix_table;           /* its MSI-X table, 0: no MSI-X (INTx) */
    uint32_t msix_at, msix_size;    /* the capability, and the table's entries */
    uint32_t vectors;               /* in use: 0 = INTx */
    uint16_t qvector[VIRTIO_MAX_QUEUES];
    struct virtio_msi msi[1 + VIRTIO_MAX_QUEUES];
};

/* "legacy", "modern" (MMIO) or "pci", for log lines. */
const char *virtio_transport(const struct virtio_dev *d);

/* For the transports: a free slot (zeroed), then commit it once filled
 * (ops, device_id, ...): the index among its type and the lock are set. */
struct virtio_dev *virtio_slot(void);
void virtio_commit(struct virtio_dev *d);
/* A device interrupted for these causes: count it and call its handlers
 * (interrupt context, or any with the device quiet). */
void virtio_interrupt(struct virtio_dev *d, uint32_t causes);
int virtio_mmio_probe(const struct fdt *f);   /* devices found */
int virtio_pci_probe(void);

/* Find every device (once): "virtio,mmio" nodes in DTB order, then virtio
 * functions in PCI order (after pci_init). */
void virtio_probe(const struct fdt *f);
/* The nth unclaimed-or-not device with this id (DTB order), or 0. */
struct virtio_dev *virtio_find(uint32_t device_id, int nth);
int virtio_count(uint32_t device_id);
/* Reset, acknowledge, negotiate: device features & want (plus VERSION_1 on
 * modern devices). 0, or -1 (and the device marked FAILED). */
int virtio_begin(struct virtio_dev *d, uint64_t want);
/* Set up queue qi with at most max entries: 0 or -1. */
int virtio_queue_setup(struct virtio_dev *d, int qi, unsigned max);
/* Register the interrupt handlers and set DRIVER_OK: 0 or -1. */
int virtio_ready(struct virtio_dev *d, virtio_handler on_used, virtio_handler on_config);
/* Give a device up (after a failed start, or one that broke the protocol
 * while in use): handlers and queues off under the device lock (later
 * virtio_add/get_used fail), reset, FAILED, queue memory back once the
 * reset finished. 0, or -1 if the reset never finished (the device may
 * still write to memory it was given: the queue memory is kept). It stays
 * claimed. Thread context. */
int virtio_abandon(struct virtio_dev *d);
/* Locked queue calls (any context; the device's spinlock, rank
 * LOCK_RANK_VIRTIO). virtio_add notifies the device unless kick is 0. */
int virtio_add(struct virtio_dev *d, int qi, const struct vbuf *b, int n, void *cookie, int kick);
int virtio_get_used(struct virtio_dev *d, int qi, void **cookie, uint32_t *len);
void virtio_kick(struct virtio_dev *d, int qi);
/* Device configuration space (offset from 0x100), with the generation
 * check on modern devices. */
uint8_t virtio_cfg8(struct virtio_dev *d, uint32_t off);
uint32_t virtio_cfg32(struct virtio_dev *d, uint32_t off);
void virtio_cfg_write8(struct virtio_dev *d, uint32_t off, uint8_t v);
void virtio_cfg_write32(struct virtio_dev *d, uint32_t off, uint32_t v);
/* Copy n config bytes (one generation): 0 or -1. */
int virtio_cfg_read(struct virtio_dev *d, uint32_t off, void *out, uint32_t n);

/* Lock-free, polled pieces for the panic path (other CPUs stopped,
 * interrupts off): reset the device and bring it back with queue 0 in
 * mem (virtq_bytes(n) bytes at phys). 0 or -1. */
int virtio_panic_restart(struct virtio_dev *d, struct virtq *q, unsigned n, void *mem, uint64_t phys);
void virtio_panic_kick(struct virtio_dev *d, int qi);

#define LOCK_RANK_VIRTIO 45         /* a device's queues; nests inside nothing of ours, wakes (sched 50) */

#ifdef __cplusplus
}
#endif
#endif
