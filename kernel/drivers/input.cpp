// Kernel input (G3): the device list, the one kernel event queue (filled
// from drivers' interrupt handlers, read by threads), the lock keys and
// their LEDs, and the input boot test (c2o.test=input-log). See
// docs/modules/display.md. Our own code.
#include "devctl.h"
#include "display.h"
#include "fdt.h"
#include "input.h"
#include "kernel.h"
extern "C" {
#include "kmalloc.h"
}
#include "spinlock.h"
#include "thread.h"
#include "timer.h"

extern "C" void virtio_probe(const struct fdt *f);
extern "C" int virtio_input_start_all(void);
extern "C" uint32_t virtio_input_status_taken(void);

namespace {

constexpr uint8_t LOCK_RANK_INPUT = 47;   // the queue; inside nothing but IRQ entry, wakes (sched 50)

struct Dev {
    input_device_info info;
    void (*set_leds)(void *, uint32_t);
    void *ctx;
};
Dev devs[INPUT_MAX_DEVICES];
int ndev;
input_ring ring;
spinlock lock = SPINLOCK_INIT("input", LOCK_RANK_INPUT);
waitq readers = WAITQ_INIT;
volatile uint32_t leds;
uint32_t mods;                      // modifier keys held (under lock)
bool to_tty;                        // G4: keyboards type into the console terminal
// G5: devices a program owns: their events go to the owner's ring.
input_ring *owned[INPUT_MAX_DEVICES];   // under lock
waitq owner_wq[INPUT_MAX_DEVICES];

uint64_t now_ns() {
    uint64_t c = counter_now(), f = counter_freq();
    return f ? (c / f) * 1000000000ull + (c % f) * 1000000000ull / f : 0;
}

const char *kind_name(uint32_t k) {
    return k & INPUT_KIND_KEYBOARD ? "keyboard" : k & INPUT_KIND_TABLET ? "tablet" : k & INPUT_KIND_MOUSE ? "mouse"
                                                                                                         : "other";
}

const char *type_name(uint16_t t) {
    static const char *const n[] = { "sync", "key", "rel", "abs" };
    return t < 4 ? n[t] : "?";
}

// c2o.test=input-log: list the devices, then for each step print
// "ready N", wait for the harness (it sends QMP input events, then a line)
// and print every event that arrived. c2o.input_steps=N (default 1).
void test_log(const struct fdt *f) {
    char arg[8];
    int steps = 1;
    if (display_bootarg(f, "c2o.input_steps", arg, sizeof arg) == 0 && arg[0] >= '1' && arg[0] <= '9')
        steps = arg[0] - '0';
    for (int step = 1; step <= steps; step++) {
        kprintf("c2o: input: ready %d\n", step);
        display_test_answer();
        input_event ev[32];
        int n;
        while ((n = input_read(ev, 32, 1)) > 0)
            for (int i = 0; i < n; i++) {
                const char *dev = ev[i].device < ndev ? kind_name(devs[ev[i].device].info.kinds) : "?";
                if (ev[i].type == INPUT_SYNC)
                    kprintf("c2o: input: ev %s sync%s\n", dev, ev[i].flags & INPUT_F_DROPPED ? " dropped" : "");
                else
                    kprintf("c2o: input: ev %s %s %u %d\n", dev, type_name(ev[i].type), ev[i].code, ev[i].value);
            }
        kprintf("c2o: input: step %d done, leds 0x%x, %u status events taken, %u dropped\n", step, input_leds(),
                virtio_input_status_taken(), input_dropped());
    }
    kprintf("c2o: test: input-log ok\n");
}

}  // namespace

extern "C" int input_register(const struct input_device_info *info, void (*set_leds)(void *, uint32_t), void *ctx) {
    if (!info || ndev >= INPUT_MAX_DEVICES) return -1;
    devs[ndev] = { *info, set_leds, ctx };
    devs[ndev].info.name[sizeof devs[ndev].info.name - 1] = 0;
    return ndev++;
}

extern "C" void input_report(int device, uint16_t type, uint16_t code, int32_t value) {
    if (device < 0 || device >= ndev) return;
    input_event e;
    if (!input_translate(&devs[device].info, type, code, value, &e)) return;
    e.time_ns = now_ns();
    e.device = static_cast<uint16_t>(device);
    uint64_t fl = spin_lock_irqsave(&lock);
    input_ring *own = owned[device];
    input_ring_push(own ? own : &ring, &e);
    uint32_t before = leds, after = before;
    int typed = -1;
    if (e.type == INPUT_KEY && (devs[device].info.kinds & INPUT_KIND_KEYBOARD)) {
        after = input_lock_update(before, e.code, e.value);
        mods = input_mod_update(mods, e.code, e.value);
        if (to_tty && e.value && !own) typed = input_key_char(e.code, mods, after);
    }
    leds = after;
    spin_unlock_irqrestore(&lock, fl);
    waitq_wake_all(own ? &owner_wq[device] : &readers);
    // The terminal outside the queue lock: it echoes through the console.
    if (typed >= 0) console_input(static_cast<char>(typed));
    // LEDs outside the queue lock: a driver takes its device lock (rank 45).
    if (after != before)
        for (int i = 0; i < ndev; i++)
            if (devs[i].set_leds) devs[i].set_leds(devs[i].ctx, after);
}

extern "C" int input_read(struct input_event *ev, int max, int nonblock) {
    if (!ev || max <= 0) return -1;
    for (;;) {
        uint32_t seq = waitq_seq(&readers);
        uint64_t fl = spin_lock_irqsave(&lock);
        int n = 0;
        while (n < max && input_ring_pop(&ring, &ev[n])) n++;
        spin_unlock_irqrestore(&lock, fl);
        if (n || nonblock) return n;
        waitq_wait(&readers, seq);
    }
}

extern "C" int input_acquire(int i) {
    if (i < 0 || i >= ndev) return -1;
    auto *r = static_cast<input_ring *>(kmalloc(sizeof(input_ring)));
    if (!r) return -2;
    input_ring_init(r);
    uint64_t fl = spin_lock_irqsave(&lock);
    bool ok = !owned[i];
    if (ok) owned[i] = r;
    spin_unlock_irqrestore(&lock, fl);
    if (!ok) kfree(r);
    return ok ? 0 : -1;
}

extern "C" void input_release(int i) {
    if (i < 0 || i >= ndev) return;
    uint64_t fl = spin_lock_irqsave(&lock);
    input_ring *r = owned[i];
    owned[i] = nullptr;
    spin_unlock_irqrestore(&lock, fl);
    waitq_wake_all(&owner_wq[i]);
    kfree(r);   // no reader is left: one would hold the file open
}

extern "C" int input_owner_read(int i, struct input_event *ev, int max, int nonblock) {
    if (i < 0 || i >= ndev || !ev || max <= 0) return C2O_EINVAL;
    for (;;) {
        uint32_t seq = waitq_seq(&owner_wq[i]);
        uint64_t fl = spin_lock_irqsave(&lock);
        input_ring *r = owned[i];
        int n = 0;
        while (r && n < max && input_ring_pop(r, &ev[n])) n++;
        spin_unlock_irqrestore(&lock, fl);
        if (!r) return C2O_EINVAL;
        if (n || nonblock) return n;
        if (waitq_wait_intr(&owner_wq[i], seq) == SCHED_INTR) return C2O_EINTR;
    }
}

extern "C" int input_owner_ready(int i, struct waitq **q) {
    *q = &owner_wq[i];
    uint64_t fl = spin_lock_irqsave(&lock);
    int r = owned[i] && owned[i]->head != owned[i]->tail;
    spin_unlock_irqrestore(&lock, fl);
    return r;
}

extern "C" int input_device_count(void) { return ndev; }

extern "C" int input_device_get(int i, struct input_device_info *out) {
    if (i < 0 || i >= ndev || !out) return -1;
    *out = devs[i].info;
    return 0;
}

extern "C" uint32_t input_leds(void) { return leds; }
extern "C" uint32_t input_dropped(void) { return ring.dropped; }

extern "C" void input_init(const struct fdt *f) {
    input_ring_init(&ring);
    virtio_probe(f);
    virtio_input_start_all();
    for (int i = 0; i < ndev; i++) {
        const input_device_info &d = devs[i].info;
        kprintf("c2o: input: device %d \"%s\":%s%s%s%s\n", i, d.name, d.kinds & INPUT_KIND_KEYBOARD ? " keyboard" : "",
                d.kinds & INPUT_KIND_MOUSE ? " mouse" : "", d.kinds & INPUT_KIND_TABLET ? " tablet" : "",
                d.has_leds ? " (leds)" : "");
    }
    char t[24];
    bool testing = display_bootarg(f, "c2o.test", t, sizeof t) == 0;
    // The input and display tests read raw events and keep the terminal
    // quiet; everything else (the shell, other tests) types into it.
    to_tty = !(testing && (!strncmp(t, "input-", 6) || !strncmp(t, "display-", 8)));
    if (testing && !strcmp(t, "input-log")) test_log(f);
    // G5: /dev/display0 and /dev/input/N for programs.
    devices_init(f);
    // G4: the text console takes over the screen from here (unless a test
    // owns it or c2o.console=off).
    display_console_start(f);
}
