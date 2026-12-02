// virtio entropy device (K10), from the virtio specification's section 5.4:
// device id 4, one queue (requestq) of device-writable buffers that the
// device fills with random bytes, no feature bits. Each answer goes into
// the kernel's random pool, credited in full (the host's generator: QEMU's
// default backend). QEMU's name: virtio-rng-device. Our own code.
#include "kernel.h"
#include "pmm.h"
#include "random.h"
#include "virtio.h"
#include "vm.h"

namespace {

constexpr uint32_t VIRTIO_ID_RNG = 4;
constexpr unsigned ASK = 64;                  // bytes per request
constexpr int MAX_RNG = 2;

struct VRng {
    virtio_dev *v;
    uint8_t *page;
    uint64_t phys;
};
VRng rngs[MAX_RNG];
int nrng;
volatile uint32_t bytes_in;                   // bytes the devices gave, all told

void on_used(virtio_dev *v) {
    VRng *d = static_cast<VRng *>(v->priv);
    void *ck;
    uint32_t len;
    while (virtio_get_used(v, 0, &ck, &len) == 1) {
        if (len > ASK) len = ASK;
        if (len) random_add(d->page, len, len * 8, RNG_VIRTIO);
        volatile uint8_t *w = d->page;        // not left lying around
        for (unsigned i = 0; i < ASK; i++) w[i] = 0;
        __atomic_fetch_add(&bytes_in, len, __ATOMIC_RELAXED);
    }
}

int ask(VRng *d) {
    vbuf b = { d->phys, ASK, 1 };
    return virtio_add(d->v, 0, &b, 1, nullptr, 1) < 0 ? -1 : 0;
}

int start(virtio_dev *v) {
    if (nrng >= MAX_RNG) return -1;
    VRng *d = &rngs[nrng];
    *d = VRng{};
    d->v = v;
    d->phys = pmm_alloc(0);
    if (!d->phys) return -1;
    d->page = reinterpret_cast<uint8_t *>(phys_to_virt(d->phys));
    memset(d->page, 0, PAGE_SIZE);
    v->priv = d;
    if (virtio_begin(v, 0) != 0 || virtio_queue_setup(v, 0, 1) != 0 || virtio_ready(v, on_used, nullptr) != 0) {
        virtio_abandon(v);
        pmm_free(d->phys, 0);
        *d = VRng{};
        return -1;
    }
    nrng++;
    return ask(d);
}

}  // namespace

extern "C" int virtio_rng_start_all(void) {
    int started = 0;
    for (int i = 0; virtio_dev *v = virtio_find(VIRTIO_ID_RNG, i); i++) {
        if (v->claimed) continue;
        if (start(v) == 0) started++;
        else kprintf("c2o: virtio-rng: device at %p failed to start\n", (void *)v->phys);
    }
    return started;
}

extern "C" uint32_t virtio_rng_bytes(void) { return __atomic_load_n(&bytes_in, __ATOMIC_RELAXED); }

// Ask every device for another buffer (after the first answer).
extern "C" void virtio_rng_refill(void) {
    for (int i = 0; i < nrng; i++) ask(&rngs[i]);
}
