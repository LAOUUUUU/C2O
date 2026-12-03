// virtio 9P transport (disk lane D7, decision 027): device id 9, one
// request queue; each request is a T-message the device reads followed by
// a buffer it writes the R-message into. The mount tag sits in the
// configuration space (u16 length, then the bytes) when feature bit 0
// (MOUNT_TAG) is offered. Device id from VIRTIO 1.3's device list; the
// feature bit and config layout as QEMU's virtio-9p-device presents them
// (observed: docs/CLEANROOM.md, Records). The file system on top is
// fs/p9fs.c. QEMU: -fsdev local,id=h,path=DIR,security_model=mapped-xattr
// -device virtio-9p-device,fsdev=h,mount_tag=host. Our own code.
#include "kernel.h"
#include "pmm.h"
#include "timer.h"
#include "virtio.h"
#include "vm.h"
extern "C" {
#include "c2o_abi.h"
#include "kfmt.h"
#include "kmutex.h"
#include "p9.h"
#include "thread.h"
#include "vfs.h"
}

namespace {

constexpr uint32_t VIRTIO_ID_9P = 9;
constexpr uint64_t F_MOUNT_TAG = 1;
constexpr int SLOTS = 4;
constexpr unsigned BUF_ORDER = 4;                 // 64 KiB per buffer: msize
constexpr uint32_t CAP = PAGE_SIZE << BUF_ORDER;
constexpr int MAX_LINKS = 4;
constexpr uint64_t TIMEOUT_S = 30;              // a host that doesn't answer for this long is given up

}  // namespace

struct p9_link {
    virtio_dev *v;
    p9_slot slot[SLOTS];
    uint64_t tphys[SLOTS], rphys[SLOTS];
    volatile uint32_t done[SLOTS];
    volatile uint32_t used_len[SLOTS];            // bytes the device says it wrote
    uint32_t busy;                                // under lock
    kmutex lock;
    waitq wq;
    volatile int dead;
    int abandoned;                                // under lock
    int reset_ok;                                 // the reset after abandoning finished
    char tag[64];
};

namespace {

p9_link links[MAX_LINKS];
int nlinks;

void on_used(virtio_dev *v) {
    p9_link *l = static_cast<p9_link *>(v->priv);
    void *ck;
    uint32_t len;
    int r;
    while ((r = virtio_get_used(v, 0, &ck, &len)) == 1) {
        uintptr_t i = reinterpret_cast<uintptr_t>(ck);
        if (i < SLOTS) {
            l->used_len[i] = len;
            __atomic_store_n(&l->done[i], 1, __ATOMIC_RELEASE);   // the length before done
        }
    }
    if (r < 0 || v->needs_reset) __atomic_store_n(&l->dead, 1, __ATOMIC_RELEASE);
    waitq_wake_all(&l->wq);
}

void on_config(virtio_dev *v) {
    p9_link *l = static_cast<p9_link *>(v->priv);
    if (v->needs_reset) __atomic_store_n(&l->dead, 1, __ATOMIC_RELEASE);
    waitq_wake_all(&l->wq);
}

bool is_dead(p9_link *l) { return __atomic_load_n(&l->dead, __ATOMIC_ACQUIRE) != 0; }

void give_up(p9_link *l, const char *why) {
    // As virtio_blk's bury: reset first, so no buffer is written later.
    __atomic_store_n(&l->dead, 1, __ATOMIC_RELEASE);
    kmutex_lock(&l->lock);
    if (!l->abandoned) {
        l->abandoned = 1;
        int r = virtio_abandon(l->v);
        l->reset_ok = r == 0;
        kprintf("c2o: host: the 9P device %s; it is reset%s and /host fails from now on\n", why,
                r ? " (it never finished)" : "");
    }
    kmutex_unlock(&l->lock);
    waitq_wake_all(&l->wq);
}

void free_bufs(p9_link *l) {
    for (int i = 0; i < SLOTS; i++) {
        if (l->tphys[i]) pmm_free(l->tphys[i], BUF_ORDER);
        if (l->rphys[i]) pmm_free(l->rphys[i], BUF_ORDER);
        l->tphys[i] = l->rphys[i] = 0;
    }
}

int start(virtio_dev *v) {
    if (nlinks >= MAX_LINKS) return -1;
    p9_link *l = &links[nlinks];
    l->v = v;
    l->lock = KMUTEX_INIT("virtio-9p");
    l->wq = WAITQ_INIT;
    for (int i = 0; i < SLOTS; i++) {
        l->tphys[i] = pmm_alloc(BUF_ORDER);
        l->rphys[i] = pmm_alloc(BUF_ORDER);
        if (!l->tphys[i] || !l->rphys[i]) {
            free_bufs(l);
            return -1;
        }
        l->slot[i] = { reinterpret_cast<uint8_t *>(phys_to_virt(l->tphys[i])),
                       reinterpret_cast<uint8_t *>(phys_to_virt(l->rphys[i])), CAP, static_cast<uint16_t>(i) };
    }
    v->priv = l;
    uint8_t len2[2];
    uint32_t tl = 0;
    if (virtio_begin(v, F_MOUNT_TAG) != 0 || virtio_queue_setup(v, 0, VQ_MAX) != 0 || v->q[0].size < 2) goto fail;
    if (v->features & F_MOUNT_TAG) {
        if (virtio_cfg_read(v, 0, len2, 2) != 0) goto fail;
        tl = len2[0] | static_cast<uint32_t>(len2[1]) << 8;
        if (tl >= sizeof l->tag) tl = sizeof l->tag - 1;
        if (tl && virtio_cfg_read(v, 2, l->tag, tl) != 0) goto fail;
    }
    l->tag[tl] = 0;
    if (virtio_ready(v, on_used, on_config) != 0) goto fail;
    nlinks++;
    return 0;
fail:
    virtio_abandon(v);
    free_bufs(l);
    *l = p9_link{};
    return -1;
}

}  // namespace

extern "C" struct p9_slot *p9_slot_get(struct p9_link *l) {
    for (;;) {
        uint32_t seq = waitq_seq(&l->wq);
        if (is_dead(l)) return nullptr;
        kmutex_lock(&l->lock);
        int i = -1;
        for (int k = 0; k < SLOTS; k++)
            if (!(l->busy & (1u << k))) {
                i = k;
                l->busy |= 1u << k;
                break;
            }
        kmutex_unlock(&l->lock);
        if (i >= 0) return &l->slot[i];
        waitq_wait(&l->wq, seq);
    }
}

extern "C" void p9_slot_put(struct p9_link *l, struct p9_slot *s) {
    kmutex_lock(&l->lock);
    l->busy &= ~(1u << s->tag);
    kmutex_unlock(&l->lock);
    waitq_wake_all(&l->wq);
}

extern "C" uint32_t p9_link_cap(const struct p9_link *) { return CAP; }

extern "C" int p9_call(struct p9_link *l, struct p9_slot *s, uint32_t tlen, uint32_t *rlen) {
    int i = s->tag;
    if (!tlen || tlen > CAP) return C2O_EINVAL;
    __atomic_store_n(&l->done[i], 0, __ATOMIC_RELAXED);
    for (int k = 0; k < 4; k++) s->r[k] = 0;                  // no size until the device writes one
    vbuf b[2] = { { l->tphys[i], tlen, 0 }, { l->rphys[i], CAP, 1 } };
    for (;;) {                                               // 4 slots x 2 descriptors always fit
        uint32_t seq = waitq_seq(&l->wq);
        if (is_dead(l)) return C2O_EIO;
        if (virtio_add(l->v, 0, b, 2, reinterpret_cast<void *>(static_cast<uintptr_t>(i)), 1) >= 0) break;
        if (l->v->q[0].broken) {
            give_up(l, "broke the protocol");
            return C2O_EIO;
        }
        waitq_wait(&l->wq, seq);
    }
    // Metadata calls wait here holding the VFS lock: a host that stops
    // answering must not freeze every file operation for good.
    uint64_t deadline = counter_now() + TIMEOUT_S * counter_freq();
    for (;;) {
        uint32_t seq = waitq_seq(&l->wq);
        if (__atomic_load_n(&l->done[i], __ATOMIC_ACQUIRE) || is_dead(l)) break;
        if (sched_block(&l->wq, seq, deadline, 0) == SCHED_TIMEOUT && !__atomic_load_n(&l->done[i], __ATOMIC_ACQUIRE)) {
            give_up(l, "didn't answer for 30 s");
            return C2O_EIO;
        }
    }
    if (!__atomic_load_n(&l->done[i], __ATOMIC_ACQUIRE)) {
        give_up(l, "broke the protocol");
        return C2O_EIO;
    }
    // The reply's own size, no more than the device says it wrote (so
    // nothing stale from an earlier reply in this buffer is read).
    uint32_t n = s->r[0] | s->r[1] << 8 | s->r[2] << 16 | static_cast<uint32_t>(s->r[3]) << 24;
    if (n < P9_HDR || n > CAP || n > l->used_len[i]) return C2O_EIO;
    *rlen = n;
    return 0;
}

// The share tagged "host" is /host; the others are /host1, /host2... in
// device-tree order (QEMU lists the last -device first, so order alone
// wouldn't say which is which).
extern "C" int virtio_9p_start_all(void) {
    for (int i = 0; virtio_dev *v = virtio_find(VIRTIO_ID_9P, i); i++) {
        if (v->claimed) continue;
        if (start(v) != 0) kprintf("c2o: host: virtio-9p at %p failed to start\n", reinterpret_cast<void *>(v->phys));
    }
    int mounted = 0, next = 1;
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < nlinks; k++) {
            p9_link *l = &links[k];
            bool is_host = !strcmp(l->tag, "host");
            if (is_host != (pass == 0) || l->dead) continue;
            char path[16];
            if (is_host && pass == 0 && !mounted) ksnprintf(path, sizeof path, "/host");
            else ksnprintf(path, sizeof path, "/host%d", next++);
            int r = p9fs_mount(l, path);
            if (r) {
                kprintf("c2o: host: can't mount the folder tagged \"%s\" at %s (%d); the device is given up\n", l->tag,
                        path, r);
                give_up(l, "couldn't be mounted");
                if (l->reset_ok) free_bufs(l);       // no request can be in the device any more
                continue;
            }
            kprintf("c2o: host: %s is the host's folder tagged \"%s\" (9P2000.L, %s transport)\n", path, l->tag,
                    l->v->version == 1 ? "legacy" : "modern");
            mounted++;
        }
    return mounted;
}
