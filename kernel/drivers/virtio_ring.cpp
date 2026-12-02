// Split virtqueues (G2), from the virtio specification's section 2.7
// ("Split Virtqueues": descriptor table, available ring, used ring, the
// legacy layout with the used ring aligned to QueueAlign). The driver owns
// the descriptors and the available ring; everything read from the used
// ring is checked (head range, a chain really in flight, length within the
// writable buffers, the used index never more than the ring ahead) and a
// device that breaks the rules gets its queue marked broken. Pure: no
// locks (callers hold the device's), built into the kernel and into
// tests/host/test_virtq.c. Our own code.
#include "virtio.h"

namespace {

// Publication order: descriptors and ring entry before the index; the
// index read before the entries it covers.
inline void wmb() {
#ifdef C2O_HOST_TEST
    __atomic_thread_fence(__ATOMIC_RELEASE);
#else
    __asm__ volatile("dmb ish" ::: "memory");
#endif
}
inline void rmb() {
#ifdef C2O_HOST_TEST
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#else
    __asm__ volatile("dmb ish" ::: "memory");
#endif
}

bool pow2(unsigned n) { return n && n <= VQ_MAX && !(n & (n - 1)); }

}  // namespace

extern "C" uint64_t virtq_avail_off(unsigned n) { return 16ull * n; }

extern "C" uint64_t virtq_used_off(unsigned n) {
    uint64_t end = virtq_avail_off(n) + 6 + 2ull * n;
    return (end + VQ_ALIGN - 1) & ~static_cast<uint64_t>(VQ_ALIGN - 1);
}

extern "C" size_t virtq_bytes(unsigned n) {
    if (!pow2(n)) return 0;
    uint64_t end = virtq_used_off(n) + 6 + 8ull * n;
    return static_cast<size_t>((end + 4095) & ~4095ull);
}

extern "C" int virtq_init(struct virtq *q, unsigned n, void *mem, uint64_t phys) {
    if (!q || !mem || !pow2(n) || (phys & 4095)) return -1;
    uint8_t *m = static_cast<uint8_t *>(mem);
    q->size = static_cast<uint16_t>(n);
    q->desc = reinterpret_cast<volatile vring_desc *>(m);
    q->avail = reinterpret_cast<volatile uint16_t *>(m + virtq_avail_off(n));
    q->used = reinterpret_cast<volatile uint16_t *>(m + virtq_used_off(n));
    q->phys = phys;
    q->free_head = 0;
    q->num_free = static_cast<uint16_t>(n);
    q->last_used = 0;
    q->avail_idx = 0;
    q->inflight = 0;
    q->broken = 0;
    for (unsigned i = 0; i < VQ_MAX; i++) {
        q->chain[i] = 0;
        q->wlen[i] = 0;
        q->cookie[i] = nullptr;
    }
    for (unsigned i = 0; i < n; i++) {
        q->desc[i].addr = 0;
        q->desc[i].len = 0;
        q->desc[i].flags = 0;
        q->desc[i].next = static_cast<uint16_t>(i + 1 < n ? i + 1 : 0);
    }
    q->avail[0] = 0;      // flags: interrupts wanted
    q->avail[1] = 0;
    q->used[0] = 0;
    q->used[1] = 0;
    return 0;
}

extern "C" int virtq_add(struct virtq *q, const struct vbuf *b, int n, void *cookie) {
    if (!q || q->broken || !b || n <= 0 || n > q->num_free) return -1;
    uint32_t wbytes = 0;
    bool writing = false;
    for (int i = 0; i < n; i++) {
        if (!b[i].len || !b[i].phys) return -1;
        if (b[i].device_writes) {
            writing = true;
            if (b[i].len > 0xffffffffu - wbytes) return -1;
            wbytes += b[i].len;
        } else if (writing) {
            return -1;                         // readable buffers come first
        }
    }
    uint16_t head = q->free_head, d = head;
    for (int i = 0; i < n; i++) {
        volatile vring_desc *e = &q->desc[d];
        e->addr = b[i].phys;
        e->len = b[i].len;
        e->flags = static_cast<uint16_t>((b[i].device_writes ? VRING_DESC_F_WRITE : 0) |
                                         (i + 1 < n ? VRING_DESC_F_NEXT : 0));
        if (i + 1 < n) d = e->next;
    }
    q->free_head = q->desc[d].next;
    q->num_free = static_cast<uint16_t>(q->num_free - n);
    q->chain[head] = static_cast<uint16_t>(n);
    q->wlen[head] = wbytes;
    q->cookie[head] = cookie;
    q->inflight = static_cast<uint16_t>(q->inflight + 1);
    q->avail[2 + q->avail_idx % q->size] = head;
    wmb();
    q->avail_idx = static_cast<uint16_t>(q->avail_idx + 1);
    q->avail[1] = q->avail_idx;
    return head;
}

extern "C" int virtq_get_used(struct virtq *q, void **cookie, uint32_t *len) {
    if (!q || q->broken) return -1;
    uint16_t idx = q->used[1];
    uint16_t ahead = static_cast<uint16_t>(idx - q->last_used);
    if (!ahead) return 0;
    if (ahead > q->inflight) {                 // more requests than we have in flight
        q->broken = 1;
        return -1;
    }
    rmb();
    const volatile uint32_t *ring = reinterpret_cast<const volatile uint32_t *>(q->used + 2);
    uint16_t slot = static_cast<uint16_t>(q->last_used % q->size);
    uint32_t id = ring[slot * 2], l = ring[slot * 2 + 1];
    if (id >= q->size || !q->chain[id] || (q->wlen[id] && l > q->wlen[id])) {
        q->broken = 1;
        return -1;
    }
    // Nothing writable: the length means nothing. (QEMU's virtio-input
    // status queue reports the bytes it read there; the spec says written.)
    if (!q->wlen[id]) l = 0;
    // Give the chain back: walk our own count, never a device-supplied one.
    uint16_t n = q->chain[id], d = static_cast<uint16_t>(id);
    for (uint16_t i = 1; i < n; i++) d = q->desc[d].next;
    q->desc[d].next = q->free_head;
    q->free_head = static_cast<uint16_t>(id);
    q->num_free = static_cast<uint16_t>(q->num_free + n);
    q->chain[id] = 0;
    q->last_used = static_cast<uint16_t>(q->last_used + 1);
    q->inflight = static_cast<uint16_t>(q->inflight - 1);
    if (cookie) *cookie = q->cookie[id];
    if (len) *len = l;
    q->cookie[id] = nullptr;
    return 1;
}

extern "C" unsigned virtq_in_flight(const struct virtq *q) { return q->inflight; }
