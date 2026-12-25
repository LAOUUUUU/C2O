// virtio block device (disk lane D1, decision 027), written from the OASIS
// VIRTIO 1.3 specification, section 5.2: device id 2, one request queue,
// each request a chain of a 16-byte header (device reads), the data
// segments (device reads for OUT, writes for IN) and one status byte
// (device writes). The pure parts (features, config, headers, status) are
// in kernel/blk/vblk_proto.c; this file talks to the virtio core and
// sleeps callers until their request comes back. QEMU's name:
// virtio-blk-device (virtio-blk-pci once the PCI transport exists).
// Our own code.
#include "kernel.h"
#include "pmm.h"
#include "timer.h"
#include "virtio.h"
#include "vm.h"
extern "C" {
#include "kfmt.h"
#include "blk.h"
#include "c2o_abi.h"
#include "kmutex.h"
#include "thread.h"
}

namespace {

constexpr int SLOTS = 32;            // requests in flight per disk
constexpr uint64_t TIMEOUT_S = 30;   // a request the device hasn't answered by then: the device is given up
constexpr int MAX_DISKS = 8;

// The device-visible part of a request: header and status, 32 bytes per
// slot in one page from the page allocator.
struct Slot {
    uint8_t hdr[VBLK_HDR_BYTES];
    volatile uint8_t status;
    uint8_t pad[15];
};
static_assert(sizeof(Slot) == 32, "slot layout");

struct Disk {
    virtio_dev *v;
    blkdev bd;
    vblk_geom g;
    Slot *dma;
    uint64_t dma_phys;
    volatile uint32_t done[SLOTS];   // set by the interrupt handler
    uint32_t busy;                   // slot bits, under lock
    kmutex lock;
    waitq wq;                        // a request finished, a slot freed, or the device died
    volatile int dead;               // the device broke the protocol: every request fails
    const char *why;                 // the first reason somebody gave for that, for the log
    int abandoned;                   // under lock: the device was reset (no more DMA)
    uint64_t timeout_s;              // TIMEOUT_S, or less for a test
    volatile int hold_next;          // test: the next request to reach the queue isn't announced (one
                                     // test thread; a later announced request would carry it along)
    volatile uint32_t completions;   // requests the device answered, all told
};
Disk disks[MAX_DISKS];
int ndisks;

void on_used(virtio_dev *v) {
    Disk *d = static_cast<Disk *>(v->priv);
    void *ck;
    uint32_t len;
    int r;
    while ((r = virtio_get_used(v, 0, &ck, &len)) == 1) {
        uintptr_t i = reinterpret_cast<uintptr_t>(ck);
        if (i < SLOTS) __atomic_store_n(&d->done[i], 1, __ATOMIC_RELEASE);
        __atomic_fetch_add(&d->completions, 1, __ATOMIC_RELAXED);
    }
    if (r < 0 || v->needs_reset) __atomic_store_n(&d->dead, 1, __ATOMIC_RELEASE);
    waitq_wake_all(&d->wq);
}

void on_config(virtio_dev *v) {
    // A capacity change (a host resize) isn't followed in v1; only a
    // device asking for a reset matters here.
    Disk *d = static_cast<Disk *>(v->priv);
    if (v->needs_reset) __atomic_store_n(&d->dead, 1, __ATOMIC_RELEASE);
    waitq_wake_all(&d->wq);
}

bool is_dead(Disk *d) { return __atomic_load_n(&d->dead, __ATOMIC_ACQUIRE) != 0; }

// The device is gone for good: reset it so it can't write into buffers
// their owners are about to reuse, then fail everyone. Thread context.
// (If the reset never finishes, virtio_abandon keeps the queue memory;
// the callers' buffers can't be kept, which only a device that ignores
// its reset could exploit: logged.)
void bury(Disk *d, const char *why) {
    // The first reason counts: once dead is set, a thread waiting on a request
    // may get to the lock before us and only knows that its request failed.
    const char *none = nullptr;
    __atomic_compare_exchange_n(&d->why, &none, why, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    __atomic_store_n(&d->dead, 1, __ATOMIC_RELEASE);
    kmutex_lock(&d->lock);
    if (!d->abandoned) {
        d->abandoned = 1;
        int r = virtio_abandon(d->v);
        kprintf("c2o: disk: %s: %s; the device is reset%s and every request fails\n", d->bd.name, d->why,
                r ? " (it never finished)" : "");
    }
    kmutex_unlock(&d->lock);
    waitq_wake_all(&d->wq);
}

int take_slot(Disk *d) {
    for (;;) {
        uint32_t seq = waitq_seq(&d->wq);
        if (is_dead(d)) return -1;
        kmutex_lock(&d->lock);
        int i = -1;
        for (int k = 0; k < SLOTS; k++)
            if (!(d->busy & (1u << k))) {
                i = k;
                d->busy |= 1u << k;
                break;
            }
        kmutex_unlock(&d->lock);
        if (i >= 0) return i;
        waitq_wait(&d->wq, seq);
    }
}

void give_slot(Disk *d, int i) {
    kmutex_lock(&d->lock);
    d->busy &= ~(1u << i);
    kmutex_unlock(&d->lock);
    waitq_wake_all(&d->wq);
}

int submit(blkdev *bd, int op, uint64_t sector, const blkseg *s, int nseg) {
    Disk *d = static_cast<Disk *>(bd->priv);
    if (op != BLK_FLUSH && (nseg <= 0 || nseg > static_cast<int>(d->g.max_segs))) return C2O_EINVAL;
    if (op == BLK_FLUSH && nseg) return C2O_EINVAL;
    if (op == BLK_WRITE && d->g.ro) return C2O_EROFS;
    if (op == BLK_FLUSH && !d->g.flush) return 0;            // write-through: nothing to do
    int i = take_slot(d);
    if (i < 0) return C2O_EIO;

    Slot *sl = &d->dma[i];
    uint64_t sp = d->dma_phys + static_cast<uint64_t>(i) * sizeof(Slot);
    uint32_t type = op == BLK_READ ? VBLK_T_IN : op == BLK_WRITE ? VBLK_T_OUT : VBLK_T_FLUSH;
    vblk_header(sl->hdr, type, sector);
    sl->status = VBLK_STATUS_UNSET;
    __atomic_store_n(&d->done[i], 0, __ATOMIC_RELAXED);

    vbuf b[VBLK_MAX_SEGS + 2];
    int n = 0;
    b[n++] = { sp, VBLK_HDR_BYTES, 0 };
    for (int k = 0; k < nseg; k++) b[n++] = { s[k].phys, s[k].len, op == BLK_READ };
    b[n++] = { sp + VBLK_HDR_BYTES, 1, 1 };
    // virtq_add also refuses empty buffers, address 0 and chains longer
    // than the queue: those would never fit, however long we waited.
    for (int k = 1; k + 1 < n; k++)
        if (!b[k].len || !b[k].phys) {
            give_slot(d, i);
            return C2O_EINVAL;
        }

    // The queue may be full of other requests: wait for one to finish.
    int kick = !__atomic_exchange_n(&d->hold_next, 0, __ATOMIC_ACQ_REL);
    for (;;) {
        uint32_t seq = waitq_seq(&d->wq);
        if (is_dead(d)) break;
        if (virtio_add(d->v, 0, b, n, reinterpret_cast<void *>(static_cast<uintptr_t>(i)), kick) >= 0) break;
        if (d->v->q[0].broken) {
            __atomic_store_n(&d->dead, 1, __ATOMIC_RELEASE);
            break;
        }
        waitq_wait(&d->wq, seq);
    }
    // A device that never answers (a stalled host) must not hold its
    // callers, and everything waiting behind them, for good. The deadline
    // moves on while the device answers other requests (a busy device is
    // not a dead one), and a last look at the used ring comes before giving
    // up (the answer may have arrived as the time ran out).
    uint64_t deadline = counter_now() + d->timeout_s * counter_freq();
    uint32_t seen = __atomic_load_n(&d->completions, __ATOMIC_RELAXED);
    int timed_out = 0;
    for (;;) {
        uint32_t seq = waitq_seq(&d->wq);
        if (__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE) || is_dead(d)) break;
        if (sched_block(&d->wq, seq, deadline, 0) != SCHED_TIMEOUT) continue;
        uint32_t now_seen = __atomic_load_n(&d->completions, __ATOMIC_RELAXED);
        if (now_seen != seen) {
            seen = now_seen;
            deadline = counter_now() + d->timeout_s * counter_freq();
            continue;
        }
        on_used(d->v);
        if (!__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE)) {
            timed_out = 1;
            break;
        }
    }
    int r;
    if (__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE)) {
        r = vblk_status(sl->status);
    } else {
        // The request may still be in the device: stop it first.
        bury(d, timed_out ? "the device didn't answer in time" : "the device broke the protocol");
        r = C2O_EIO;
    }
    give_slot(d, i);
    return r;
}

const char *size_text(uint64_t bytes, char *buf) {
    const char *unit = "KiB";
    uint64_t v = bytes >> 10;
    if (v >= 10240) v >>= 10, unit = "MiB";
    if (v >= 10240) v >>= 10, unit = "GiB";
    ksnprintf(buf, 24, "%lu %s", static_cast<unsigned long>(v), unit);
    return buf;
}

int start(virtio_dev *v) {
    if (ndisks >= MAX_DISKS || blk_count() >= MAX_DISKS) return -1;
    Disk *d = &disks[ndisks];
    d->v = v;
    d->lock = KMUTEX_INIT("virtio-blk");
    d->wq = WAITQ_INIT;
    d->timeout_s = TIMEOUT_S;
    d->dma_phys = pmm_alloc(0);
    if (!d->dma_phys) return -1;
    d->dma = reinterpret_cast<Slot *>(phys_to_virt(d->dma_phys));
    memset(d->dma, 0, PAGE_SIZE);
    v->priv = d;
    uint8_t cfg[VBLK_CFG_BYTES];
    if (virtio_begin(v, vblk_features_want()) != 0 || virtio_queue_setup(v, 0, VQ_MAX) != 0 ||
        virtio_cfg_read(v, 0, cfg, sizeof cfg) != 0 ||
        vblk_parse_config(cfg, sizeof cfg, v->features, v->q[0].size, &d->g) != 0 ||
        virtio_ready(v, on_used, on_config) != 0) {
        virtio_abandon(v);
        pmm_free(d->dma_phys, 0);
        d->dma_phys = 0;
        return -1;
    }
    blkdev *bd = &d->bd;
    ksnprintf(bd->name, sizeof bd->name, "vd%d", blk_count());   // the index blk_register gives it
    bd->sectors = d->g.sectors;
    bd->block_size = d->g.block_size;
    bd->max_sectors = d->g.max_sectors;
    bd->max_seg_bytes = d->g.max_seg_bytes;
    bd->max_segs = d->g.max_segs;
    bd->ro = d->g.ro;
    bd->writeback = d->g.writeback;
    bd->submit = submit;
    bd->priv = d;
    if (blk_register(bd) != 0) {
        kprintf("c2o: disk: %s: no room in /dev or no memory; the device is given up\n", bd->name);
        virtio_abandon(v);
        pmm_free(d->dma_phys, 0);
        *d = Disk{};
        return -1;
    }
    ndisks++;
    char sz[24];
    kprintf("c2o: disk: /dev/%s: virtio-blk (%s), %s, %u-byte blocks, %s%s, %u KiB per request\n", bd->name,
            virtio_transport(v), size_text(bd->sectors * 512, sz), bd->block_size,
            bd->ro ? "read-only" : bd->writeback ? "write-back cache" : "write-through",
            d->g.flush ? ", flush" : "", bd->max_sectors / 2);
    return 0;
}

}  // namespace

// Boot tests only (ktest_disk.c, c2o.test=disk-dead): treat disk i as if it
// had broken the protocol, while other threads use it.
extern "C" int virtio_blk_test_kill(int i) {
    if (i < 0 || i >= ndisks) return -1;
    bury(&disks[i], "killed by a test");
    return 0;
}

// Boot tests only (c2o.test=disk-timeout): disk i's next request is put in
// the queue but the device isn't told, so it never answers; requests give
// up after seconds instead of TIMEOUT_S.
extern "C" int virtio_blk_test_hold(int i, uint64_t seconds) {
    if (i < 0 || i >= ndisks) return -1;
    disks[i].timeout_s = seconds;
    __atomic_store_n(&disks[i].hold_next, 1, __ATOMIC_RELEASE);
    return 0;
}

extern "C" int virtio_blk_start_all(void) {
    int started = 0;
    for (int i = 0; virtio_dev *v = virtio_find(VIRTIO_ID_BLOCK, i); i++) {
        if (v->claimed) continue;
        if (start(v) == 0) started++;
        else kprintf("c2o: disk: virtio-blk at %p failed to start\n", reinterpret_cast<void *>(v->phys));
    }
    for (int i = 0; i < ndisks; i++) blk_scan_partitions(&disks[i].bd);   // D2: /dev/vdNpM
    return started;
}
