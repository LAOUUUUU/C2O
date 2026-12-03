// The kernel display (G1/G2): one primary display chosen at boot
// (virtio-gpu over ramfb), the contiguous frame carve-out, the boot frame,
// the display_* API and the display boot tests (c2o.test=display-*).
// See docs/modules/display.md. Our own code.
#include "display.h"
#include "fdt.h"
#include "kernel.h"
#include "pmm.h"
#include "timer.h"
#include "vm.h"
extern "C" {
#include "kmutex.h"
#include "tty.h"
}

extern "C" int ramfb_start(const struct fdt *f, uint32_t w, uint32_t h, uint64_t cap);
extern "C" int virtio_gpu_start(const struct fdt *f, uint32_t w, uint32_t h);
extern "C" void virtio_probe(const struct fdt *f);
extern "C" int display_test_virtio(const char *name);
extern "C" void display_panic_screen_register(void);

namespace {

display_dev *primary;
int primary_prio = -1;
kmutex lock = KMUTEX_INIT("display");
volatile uint32_t host_changes;
bool booted;                                  // display_init done: carving is no longer at boot
void (*redraw)(const display_surface *) = display_boot_frame;
const display_client *client;                 // G4: the console, told around mode changes
bool owned;                                   // G5: a program owns the screen (under the lock)
volatile uint32_t generation;                 // G5: mode changes (written under the lock)

constexpr uint64_t BLOCK = PAGE_SIZE << PMM_MAX_ORDER;   // 4 MiB
constexpr int CARVE_TRIES = 64;

unsigned order_for(uint64_t bytes) {
    unsigned o = 0;
    while ((PAGE_SIZE << o) < bytes) o++;
    return o;
}

void zero(uint64_t phys, uint64_t bytes) {
    memset(reinterpret_cast<void *>(phys_to_virt(phys)), 0, bytes);
}

}  // namespace

extern "C" int display_carve(uint64_t bytes, uint64_t *phys) {
    if (!bytes || !phys || bytes > 64 * BLOCK) return -1;
    if (bytes <= BLOCK) {
        uint64_t p = pmm_alloc(order_for(bytes));
        if (!p) return -1;
        zero(p, PAGE_SIZE << order_for(bytes));
        *phys = p;
        return 0;
    }
    int k = static_cast<int>((bytes + BLOCK - 1) / BLOCK), n = 0;
    uint64_t got[CARVE_TRIES], first = 0;
    int found = -1;
    // After boot (a hot resize) hold back at most a few blocks beyond the
    // run while hunting, so other allocations don't run dry meanwhile.
    int tries = booted ? (k + 4 < CARVE_TRIES ? k + 4 : CARVE_TRIES) : CARVE_TRIES;
    while (n < tries && found != 0) {
        uint64_t p = pmm_alloc(PMM_MAX_ORDER);
        if (!p) break;
        got[n++] = p;
        found = display_find_run(got, n, k, BLOCK, &first);
    }
    for (int i = 0; i < n; i++)
        if (found != 0 || got[i] < first || got[i] >= first + static_cast<uint64_t>(k) * BLOCK)
            pmm_free(got[i], PMM_MAX_ORDER);
    if (found != 0) return -1;
    zero(first, static_cast<uint64_t>(k) * BLOCK);
    *phys = first;
    return 0;
}

extern "C" void display_carve_free(uint64_t phys, uint64_t bytes) {
    if (bytes <= BLOCK) {
        pmm_free(phys, order_for(bytes));
        return;
    }
    for (uint64_t off = 0; off < bytes; off += BLOCK) pmm_free(phys + off, PMM_MAX_ORDER);
}

extern "C" int display_register(struct display_dev *d, int priority) {
    if (!d || !d->ops || !d->frame || priority <= primary_prio) return -1;
    primary = d;
    primary_prio = priority;
    return 0;
}

// /chosen/bootargs: copy the value of "key=" (a whole word) into out.
extern "C" int display_bootarg(const struct fdt *f, const char *key, char *out, size_t n) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len = 0;
    const char *a = chosen >= 0 ? static_cast<const char *>(fdt_prop(f, chosen, "bootargs", &len)) : nullptr;
    if (!a || !n) return -1;
    size_t kl = strlen(key);
    for (uint32_t i = 0; i + kl < len; i++) {
        if ((i && a[i - 1] != ' ') || memcmp(a + i, key, kl) != 0 || a[i + kl] != '=') continue;
        size_t j = 0;
        for (uint32_t p = i + static_cast<uint32_t>(kl) + 1; p < len && a[p] && a[p] != ' ' && j + 1 < n; p++)
            out[j++] = a[p];
        out[j] = 0;
        return 0;
    }
    return -1;
}

namespace {

// "WxH" with both sides in range; 0 or -1.
int parse_mode(const char *s, uint32_t *w, uint32_t *h) {
    uint32_t v[2] = { 0, 0 };
    int i = 0;
    for (; *s; s++) {
        if (*s == 'x' && i == 0) { i = 1; continue; }
        if (*s < '0' || *s > '9' || v[i] > DISPLAY_MAX_SIDE) return -1;
        v[i] = v[i] * 10 + static_cast<uint32_t>(*s - '0');
    }
    if (i != 1 || v[0] < DISPLAY_MIN_SIDE || v[1] < DISPLAY_MIN_SIDE || v[0] > DISPLAY_MAX_SIDE ||
        v[1] > DISPLAY_MAX_SIDE)
        return -1;
    *w = v[0];
    *h = v[1];
    return 0;
}

display_surface surface_of(const display_dev *d) {
    return { d->frame, d->width, d->height, d->stride };
}

void frame_done(const char *tag) { display_test_frame_done(tag); }

void draw_and_flush(void (*draw)(const display_surface *)) {
    display_surface s;
    if (display_surface_get(&s) != 0) panic("display test: no surface");
    draw(&s);
    if (display_flush(nullptr, 0) != 0) panic("display test: flush failed");
}

void run_test(const char *name) {
    if (!strcmp(name, "display-boot")) {
        draw_and_flush(display_boot_frame);
        frame_done("boot");
        draw_and_flush(display_test_pattern);
        frame_done("pattern");
    } else if (!strcmp(name, "display-modes")) {
        // Guest-chosen mode changes, each with its own boot frame.
        static const uint32_t modes[3][2] = { { 640, 480 }, { 1280, 800 }, { 1920, 1080 } };
        for (auto &m : modes) {
            if (display_set_mode(m[0], m[1]) != 0) panic("display test: mode %ux%u refused", m[0], m[1]);
            draw_and_flush(display_boot_frame);
            frame_done("boot");
        }
    } else if (display_test_virtio(name) != 0) {
        kprintf("c2o: display: unknown test %s\n", name);
        return;
    }
    kprintf("c2o: test: %s ok\n", name);
}

}  // namespace

extern "C" void display_init(const struct fdt *f) {
    char arg[24];
    uint32_t w = 1280, h = 800;
    bool asked = false;
    if (display_bootarg(f, "c2o.display", arg, sizeof arg) == 0) {
        if (!strcmp(arg, "off")) {
            kprintf("c2o: display: off (c2o.display=off)\n");
            return;
        }
        if (parse_mode(arg, &w, &h) == 0) asked = true;
        else kprintf("c2o: display: ignoring c2o.display=%s\n", arg);
    }
    virtio_probe(f);
    // virtio-gpu takes the host's preferred mode unless c2o.display= asks.
    virtio_gpu_start(f, asked ? w : 0, asked ? h : 0);
    if (!primary) {
        uint64_t cap = static_cast<uint64_t>(w) * h * 4;
        char t[24];
        if (display_bootarg(f, "c2o.test", t, sizeof t) == 0 && !strcmp(t, "display-modes"))
            cap = 1920ull * 1080 * 4;      // room for every mode the test sets
        ramfb_start(f, w, h, cap);
    }
    if (!primary) {
        kprintf("c2o: display: none (no virtio-gpu, no ramfb)\n");
        return;
    }
    display_surface s = surface_of(primary);
    display_boot_frame(&s);
    int r = display_flush(nullptr, 0);
    kprintf("c2o: display: %s %ux%u at %p, %lu KiB frame, boot frame %s\n", primary->name, primary->width,
            primary->height, (void *)primary->frame_phys, (unsigned long)(primary->frame_bytes >> 10),
            r == 0 ? "shown" : "NOT shown");
    booted = true;
    display_panic_screen_register();
    char t[24];
    if (display_bootarg(f, "c2o.test", t, sizeof t) == 0 && !strncmp(t, "display-", 8)) run_test(t);
}

// Boot tests: the harness (tests/boot/display/harness.py) takes a
// screendump when it sees "frame done", then sends a line back.
extern "C" void display_test_frame_done(const char *tag) {
    display_info i;
    display_get(&i);
    kprintf("c2o: display: frame done %s-%ux%u\n", tag, i.width, i.height);
    display_test_answer();
}

// Every marker the harness acts on gets one line back.
extern "C" void display_test_answer(void) {
    char line[16];
    iobuf io = { nullptr, reinterpret_cast<uint64_t>(line) };
    if (tty_read(&io, sizeof line - 1) < 1) panic("display test: no answer from the harness");
}

extern "C" int display_get(struct display_info *out) {
    display_dev *d = primary;
    if (!d || !out) return -1;
    *out = { d->name, d->width, d->height, d->stride, DISPLAY_FMT_XRGB8888, d->pref_width, d->pref_height };
    return 0;
}

extern "C" int display_surface_get(struct display_surface *out) {
    display_dev *d = primary;
    if (!d || !out) return -1;
    *out = surface_of(d);
    return 0;
}

// Clip and flush with the lock held (the mode can't change underneath).
extern "C" int display_flush_locked(const struct display_rect *r, int n) {
    display_dev *d = primary;
    if (!d) return -1;
    if (n < 0 || n > 64 || (n && !r)) return -1;
    display_rect clipped[64];
    display_surface s = surface_of(d);
    int m = 0;
    if (!r || !n) {
        clipped[m++] = { 0, 0, d->width, d->height };
    } else {
        for (int i = 0; i < n; i++) {
            display_rect c = r[i];
            if (display_clip(&s, &c)) clipped[m++] = c;
        }
        if (!m) return 0;
    }
    return d->ops->flush(d, clipped, m);
}

extern "C" void display_lock(void) { kmutex_lock(&lock); }
extern "C" void display_unlock(void) { kmutex_unlock(&lock); }

extern "C" int display_flush(const struct display_rect *r, int n) {
    if (!primary) return -1;
    kmutex_lock(&lock);
    int ret = display_flush_locked(r, n);
    kmutex_unlock(&lock);
    return ret;
}

namespace {
// The client stops drawing before the frame may move and gets the new
// surface after (redrawing itself), whether or not the change worked.
int set_mode_locked(display_dev *d, uint32_t w, uint32_t h) {
    if (!d || !d->ops->set_mode || w < DISPLAY_MIN_SIDE || h < DISPLAY_MIN_SIDE || w > DISPLAY_MAX_SIDE ||
        h > DISPLAY_MAX_SIDE)
        return -1;
    const display_client *c = client;
    if (c) c->suspend();
    int r = d->ops->set_mode(d, w, h);
    generation = generation + 1;
    if (c && !owned) {                // G5: an owned screen keeps the client away
        display_surface s = surface_of(d);
        c->resume(&s);
    }
    return r;
}
}  // namespace

extern "C" void display_set_client(const struct display_client *c) { client = c; }

extern "C" int display_acquire(void) {
    if (!primary) return -1;
    kmutex_lock(&lock);
    int r = -1;
    if (!owned) {
        owned = true;
        if (client) client->suspend();
        r = 0;
    }
    kmutex_unlock(&lock);
    return r;
}

extern "C" void display_release(void) {
    display_dev *d = primary;
    if (!d) return;
    kmutex_lock(&lock);
    if (owned) {
        owned = false;
        display_surface s = surface_of(d);
        if (client) {
            client->resume(&s);              // the console repaints itself (its flush thread)
        } else {
            redraw(&s);
            display_flush_locked(nullptr, 0);
        }
    }
    kmutex_unlock(&lock);
}

extern "C" int display_owned(void) { return owned; }
extern "C" uint32_t display_generation(void) { return generation; }

extern "C" int display_set_mode(uint32_t w, uint32_t h) {
    display_dev *d = primary;
    if (!d) return -1;
    kmutex_lock(&lock);
    int ret = set_mode_locked(d, w, h);
    kmutex_unlock(&lock);
    return ret;
}

extern "C" int display_cursor_image(const uint32_t *img, uint32_t hx, uint32_t hy) {
    display_dev *d = primary;
    if (!d || !d->ops->cursor_image || hx >= 64 || hy >= 64) return -1;
    kmutex_lock(&lock);
    int ret = d->ops->cursor_image(d, img, hx, hy);
    kmutex_unlock(&lock);
    return ret;
}

extern "C" int display_cursor_move(uint32_t x, uint32_t y) {
    display_dev *d = primary;
    if (!d || !d->ops->cursor_move) return -1;
    kmutex_lock(&lock);
    int ret = d->ops->cursor_move(d, x, y);
    kmutex_unlock(&lock);
    return ret;
}

// From a driver's thread (never with its own lock held): follow the
// host's preferred size, redraw, then count the change.
extern "C" void display_host_changed(struct display_dev *d) {
    uint32_t w = d->pref_width, h = d->pref_height;
    if (d == primary && w && h) {
        kmutex_lock(&lock);                  // mode, redraw and flush as one step
        uint32_t ow = d->width, oh = d->height;
        if (w != ow || h != oh) {
            if (set_mode_locked(d, w, h) == 0) {
                display_surface s = surface_of(d);
                if (owned)                           // G5: the owner redraws (a new generation)
                    display_fill(&s, { 0, 0, s.w, s.h }, TWIN_BLACK);
                else if (!client)                    // a client redrew itself on resume
                    redraw(&s);
                display_flush_locked(nullptr, 0);
                kprintf("c2o: display: host asked for %ux%u, now %ux%u (was %ux%u)\n", w, h, d->width, d->height,
                        ow, oh);
            } else {
                kprintf("c2o: display: host asked for %ux%u, staying at %ux%u\n", w, h, d->width, d->height);
            }
        }
        kmutex_unlock(&lock);
    }
    host_changes = host_changes + 1;
}

extern "C" void display_set_redraw(void (*fn)(const struct display_surface *s)) {
    redraw = fn ? fn : display_boot_frame;
}

extern "C" uint32_t display_host_changes(void) { return host_changes; }

extern "C" int display_panic_surface(struct display_surface *out) {
    display_dev *d = primary;
    if (!d || !out) return -1;
    *out = surface_of(d);
    return 0;
}

extern "C" void display_panic_present(void) {
    display_dev *d = primary;
    if (d && d->ops->panic_present) d->ops->panic_present(d);
}
