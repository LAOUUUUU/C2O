// virtio-input driver (G3), from the virtio specification's section 5.8:
// device id 18, eventq 0 (device-writable 8-byte events: le16 type, le16
// code, le32 value) and statusq 1 (the same events from the driver, used
// for LEDs), the select/subsel configuration (name, ids, supported-event
// bitmaps, absolute axis ranges). The eventq is kept full; each event goes
// to the kernel queue (input.cpp) from the interrupt handler. QEMU's names:
// virtio-keyboard-device, virtio-mouse-device, virtio-tablet-device.
// Our own code.
#include "input.h"
#include "kernel.h"
#include "pmm.h"
#include "virtio.h"
#include "vm.h"

namespace {

enum : uint8_t { CFG_ID_NAME = 0x01, CFG_ID_DEVIDS = 0x03, CFG_EV_BITS = 0x11, CFG_ABS_INFO = 0x12 };
enum : uint32_t { CFG_SELECT = 0, CFG_SUBSEL = 1, CFG_SIZE = 2, CFG_U = 8 };
constexpr uint16_t EV_SYN = 0, EV_LED = 0x11;
constexpr unsigned EVENTS = 64, STATUS = 8;
constexpr uint64_t STATUS_OFF = 1024;     // in the device's page, after the event buffers

struct VIn {
    virtio_dev *v;
    int id;                               // kernel input device
    uint8_t *page;
    uint64_t phys;
    volatile uint8_t status_busy[STATUS];
    unsigned nevents;                     // event buffers (the queue's real size, up to EVENTS)
    bool dead_said;
};
VIn vins[INPUT_MAX_DEVICES];
int nvin;
volatile uint32_t status_taken;

// One configuration query: bytes available (0-128), copied to out.
unsigned query(virtio_dev *v, uint8_t sel, uint8_t sub, uint8_t *out, unsigned max) {
    virtio_cfg_write8(v, CFG_SELECT, sel);
    virtio_cfg_write8(v, CFG_SUBSEL, sub);
    unsigned n = virtio_cfg8(v, CFG_SIZE);
    if (n > 128) n = 128;
    if (n > max) n = max;
    if (n && virtio_cfg_read(v, CFG_U, out, n) != 0) return 0;
    return n;
}

int32_t le32(const uint8_t *p) {
    return static_cast<int32_t>(static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
                                static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24);
}

int give_event_buffer(VIn *d, unsigned slot, int kick) {
    vbuf b = { d->phys + slot * 8ull, 8, 1 };
    return virtio_add(d->v, 0, &b, 1, reinterpret_cast<void *>(static_cast<uintptr_t>(slot)), kick);
}

void on_used(virtio_dev *v) {
    VIn *d = static_cast<VIn *>(v->priv);
    void *ck;
    uint32_t len;
    bool requeued = false;
    int r;
    while ((r = virtio_get_used(v, 0, &ck, &len)) == 1) {
        unsigned slot = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ck));
        if (slot >= d->nevents) continue;
        const uint8_t *e = d->page + slot * 8;
        if (len >= 8)
            input_report(d->id, static_cast<uint16_t>(e[0] | e[1] << 8), static_cast<uint16_t>(e[2] | e[3] << 8),
                         le32(e + 4));
        if (give_event_buffer(d, slot, 0) >= 0) requeued = true;
    }
    if (requeued) virtio_kick(v, 0);
    if (r < 0 && !d->dead_said) {
        d->dead_said = true;
        kprintf("c2o: virtio-input: device %d broke the queue rules; no more events from it\n", d->id);
    }
    while (virtio_get_used(v, 1, &ck, &len) == 1) {
        unsigned slot = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ck));
        if (slot < STATUS) d->status_busy[slot] = 0;
        status_taken = status_taken + 1;
    }
}

// LED state to the device: three EV_LED events and an EV_SYN on statusq.
// Called from input_report, i.e. from a virtio-input interrupt; status_busy
// needs no lock because every device interrupt (SPI) goes to CPU 0, so this
// and on_used never run at the same time.
void set_leds(void *ctx, uint32_t leds) {
    VIn *d = static_cast<VIn *>(ctx);
    static const uint16_t code[3] = { 0, 1, 2 };            // num, caps, scroll lock
    static const uint32_t bit[3] = { INPUT_LED_NUM, INPUT_LED_CAPS, INPUT_LED_SCROLL };
    unsigned slots[4], n = 0;
    for (unsigned s = 0; s < STATUS && n < 4; s++)
        if (!d->status_busy[s]) slots[n++] = s;
    if (n < 4) return;                                      // the device is behind; the next change resends all
    for (unsigned i = 0; i < 4; i++) {
        uint8_t *e = d->page + STATUS_OFF + slots[i] * 8;
        uint16_t type = i < 3 ? EV_LED : EV_SYN, c = i < 3 ? code[i] : 0;
        uint32_t val = i < 3 ? (leds & bit[i] ? 1 : 0) : 0;
        e[0] = static_cast<uint8_t>(type);
        e[1] = static_cast<uint8_t>(type >> 8);
        e[2] = static_cast<uint8_t>(c);
        e[3] = static_cast<uint8_t>(c >> 8);
        for (int k = 0; k < 4; k++) e[4 + k] = static_cast<uint8_t>(val >> (8 * k));
        d->status_busy[slots[i]] = 1;
        vbuf b = { d->phys + STATUS_OFF + slots[i] * 8ull, 8, 0 };
        if (virtio_add(d->v, 1, &b, 1, reinterpret_cast<void *>(static_cast<uintptr_t>(slots[i])), i == 3) < 0)
            d->status_busy[slots[i]] = 0;
    }
}

int fail(VIn *d, virtio_dev *v) {
    virtio_abandon(v);
    if (d->phys) pmm_free(d->phys, 0);
    *d = VIn{};
    return -1;
}

// Every fallible step first; the device joins the kernel's list last, so a
// failure leaves nothing behind (events before that are dropped: id -1).
int start(virtio_dev *v) {
    if (nvin >= INPUT_MAX_DEVICES) return -1;
    VIn *d = &vins[nvin];
    *d = VIn{};
    d->v = v;
    d->id = -1;
    d->phys = pmm_alloc(0);
    if (!d->phys) return -1;
    d->page = reinterpret_cast<uint8_t *>(phys_to_virt(d->phys));
    memset(d->page, 0, PAGE_SIZE);
    if (virtio_begin(v, 0) != 0 || virtio_queue_setup(v, 0, EVENTS) != 0) return fail(d, v);
    d->nevents = v->q[0].size < EVENTS ? v->q[0].size : EVENTS;
    bool statusq = virtio_queue_setup(v, 1, STATUS) == 0;

    input_device_info info;
    memset(&info, 0, sizeof info);
    unsigned n = query(v, CFG_ID_NAME, 0, reinterpret_cast<uint8_t *>(info.name), sizeof info.name - 1);
    info.name[n] = 0;
    uint8_t ids[8];
    if (query(v, CFG_ID_DEVIDS, 0, ids, 8) == 8) {
        info.bus = static_cast<uint16_t>(ids[0] | ids[1] << 8);
        info.vendor = static_cast<uint16_t>(ids[2] | ids[3] << 8);
        info.product = static_cast<uint16_t>(ids[4] | ids[5] << 8);
        info.version = static_cast<uint16_t>(ids[6] | ids[7] << 8);
    }
    uint8_t ev[128] = {}, keys[128] = {}, rel[128] = {}, abs[128] = {}, led[128] = {};
    unsigned evn = query(v, CFG_EV_BITS, 0, ev, 128);
    unsigned keyn = query(v, CFG_EV_BITS, 1, keys, 128);
    unsigned reln = query(v, CFG_EV_BITS, 2, rel, 128);
    unsigned absn = query(v, CFG_EV_BITS, 3, abs, 128);
    unsigned ledn = query(v, CFG_EV_BITS, EV_LED, led, 128);
    // EV_BITS with subsel = a type: size 0 means the type is unsupported,
    // so the presence of each answer stands for the type's bit too.
    if (keyn) ev[0] |= 1 << 1;
    if (reln) ev[0] |= 1 << 2;
    if (absn) ev[0] |= 1 << 3;
    if (!evn) evn = 1;
    info.kinds = input_classify(ev, evn, keys, keyn, rel, reln, abs, absn);
    info.has_leds = statusq && ledn > 0;
    for (int axis = 0; axis < 2; axis++) {
        uint8_t ai[20];
        if (query(v, CFG_ABS_INFO, static_cast<uint8_t>(axis), ai, 20) >= 8) {
            info.abs_min[axis] = le32(ai);
            info.abs_max[axis] = le32(ai + 4);
        }
    }
    v->priv = d;
    for (unsigned s = 0; s < d->nevents; s++)
        if (give_event_buffer(d, s, 0) < 0) return fail(d, v);
    if (virtio_ready(v, on_used, nullptr) != 0) return fail(d, v);
    int id = input_register(&info, info.has_leds ? set_leds : nullptr, d);
    if (id < 0) return fail(d, v);
    d->id = id;
    nvin++;
    virtio_kick(v, 0);
    return 0;
}

}  // namespace

extern "C" int virtio_input_start_all(void) {
    int started = 0;
    for (int i = 0; virtio_dev *v = virtio_find(VIRTIO_ID_INPUT, i); i++) {
        if (v->claimed) continue;
        if (start(v) == 0) started++;
        else kprintf("c2o: virtio-input: device at %p failed to start\n", (void *)v->phys);
    }
    return started;
}

extern "C" uint32_t virtio_input_status_taken(void) { return status_taken; }
