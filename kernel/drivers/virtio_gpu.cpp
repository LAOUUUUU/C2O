// virtio-gpu 2D driver (G2), from the virtio specification's section 5.7:
// GET_DISPLAY_INFO for the host's preferred mode, a 2D resource backed by
// the display carve-out (one contiguous entry), SET_SCANOUT, and per frame
// TRANSFER_TO_HOST_2D + RESOURCE_FLUSH for each damaged rectangle, batched
// (one notification per batch, completion by interrupt). The cursor is a
// 64x64 resource on the cursor queue. VIRTIO_GPU_EVENT_DISPLAY (a config
// change) wakes a worker thread that re-reads the display info and lets
// the display layer follow the new size. The panic path resets the device
// and redraws by polling, with no locks. Our own code.
#include "display.h"
#include "kernel.h"
#include "pmm.h"
#include "thread.h"
#include "timer.h"
#include "virtio.h"
#include "virtio_gpu.h"
#include "vm.h"
extern "C" {
#include "kmutex.h"
}

namespace {

constexpr int SLOTS = 16;                 // requests per batch
constexpr size_t REQ = 512, RESP = 512;
constexpr unsigned CMD_ORDER = 2;         // 16 KiB: SLOTS * (REQ + RESP)
constexpr uint32_t CURSOR_ID = 0x100;
constexpr uint32_t PANIC_ID = 0x200;
constexpr unsigned PANIC_QUEUE = 16;
constexpr uint64_t TIMEOUT_MS = 3000;     // a request not answered by then: the device is given up
constexpr uint64_t WATCH_MS = 50;         // the worker's period (display events, the watchdog)

struct Gpu {
    virtio_dev *v;
    display_dev disp;
    uint8_t *cmd;
    uint64_t cmd_phys;
    kmutex mx;                            // one batch at a time on each queue
    waitq wq;                             // completions
    volatile uint32_t done, cur_done;
    volatile uint32_t len[SLOTS + 1];
    volatile int broken;
    volatile uint64_t deadline;           // counter value a waiting batch must finish by, 0 = none
    uint32_t res, next_id;
    // cursor
    uint8_t *cur_img;
    uint64_t cur_phys;
    bool cur_created, cur_attached;
    // display-change events
    volatile uint32_t events;
    thread *worker;
    // panic path (set aside at start)
    uint8_t *pq_mem, *pcmd;
    uint64_t pq_phys, pcmd_phys;
    virtq pq;
} g;

uint8_t *req(int i) { return g.cmd + static_cast<size_t>(i) * REQ; }
uint8_t *resp(int i) { return g.cmd + SLOTS * REQ + static_cast<size_t>(i) * RESP; }
uint64_t req_phys(int i) { return g.cmd_phys + static_cast<uint64_t>(i) * REQ; }
uint64_t resp_phys(int i) { return g.cmd_phys + SLOTS * REQ + static_cast<uint64_t>(i) * RESP; }

void on_used(virtio_dev *v) {
    void *ck;
    uint32_t l;
    int r;
    while ((r = virtio_get_used(v, 0, &ck, &l)) == 1) {
        uintptr_t slot = reinterpret_cast<uintptr_t>(ck);
        if (slot < SLOTS) g.len[slot] = l;
        __atomic_store_n(&g.done, g.done + 1, __ATOMIC_RELEASE);   // len before done
    }
    if (r < 0) g.broken = 1;
    if (v->nq > 1) {
        while ((r = virtio_get_used(v, 1, &ck, &l)) == 1) {
            g.len[SLOTS] = l;
            __atomic_store_n(&g.cur_done, g.cur_done + 1, __ATOMIC_RELEASE);
        }
        if (r < 0) g.broken = 1;
    }
    waitq_wake_all(&g.wq);
}

void on_config(virtio_dev *v) {
    uint32_t ev = virtio_cfg32(v, GPU_CFG_EVENTS_READ);
    if (ev & GPU_EVENT_DISPLAY) {
        virtio_cfg_write32(v, GPU_CFG_EVENTS_CLEAR, GPU_EVENT_DISPLAY);
        g.events = g.events + 1;          // the worker picks it up
    }
}

// Wait for counter to reach target. Interrupts wake us; the worker thread
// is the watchdog: past the deadline it marks the device broken and wakes
// us, so a device that stops answering can't hang a caller.
void wait_for(volatile uint32_t *counter, uint32_t target) {
    g.deadline = counter_now() + counter_freq() * TIMEOUT_MS / 1000;
    for (;;) {
        uint32_t seq = waitq_seq(&g.wq);
        if (static_cast<int32_t>(__atomic_load_n(counter, __ATOMIC_ACQUIRE) - target) >= 0 || g.broken) break;
        waitq_wait(&g.wq, seq);
    }
    g.deadline = 0;
}

// Send requests 0..n-1 (lengths in rl) on the control queue as one batch
// and wait for all of them. want[i]: the expected response type. g.mx held.
// 0, or -1 (and why printed).
int batch(int n, const size_t *rl, const uint32_t *want, const uint32_t *flags = nullptr,
          const uint64_t *fence = nullptr) {
    if (g.broken) return -1;
    uint32_t base = g.done;
    for (int i = 0; i < n; i++) {
        for (int b = 0; b < GPU_HDR; b++) resp(i)[b] = 0;
        g.len[i] = 0;
        size_t rlen = want[i] == GPU_RESP_OK_DISPLAY_INFO ? GPU_DISPLAY_INFO_BYTES : GPU_HDR;
        vbuf bufs[2] = { { req_phys(i), static_cast<uint32_t>(rl[i]), 0 },
                         { resp_phys(i), static_cast<uint32_t>(rlen), 1 } };
        if (virtio_add(g.v, 0, bufs, 2, reinterpret_cast<void *>(static_cast<uintptr_t>(i)), 0) < 0) {
            // Queue full can't happen (SLOTS * 2 <= queue size); a broken one can.
            kprintf("c2o: virtio-gpu: control queue refused a request\n");
            g.broken = 1;
            return -1;
        }
    }
    virtio_kick(g.v, 0);
    wait_for(&g.done, base + static_cast<uint32_t>(n));
    if (g.broken) {
        kprintf("c2o: virtio-gpu: the device broke the queue rules or stopped answering; display stopped\n");
        return -1;
    }
    int ret = 0;
    for (int i = 0; i < n; i++) {
        long r = gpu_resp_check(resp(i), g.len[i], want[i], flags ? flags[i] : 0, fence ? fence[i] : 0);
        if (r != 0) {
            uint8_t *q = req(i);
            uint32_t type = q[0] | q[1] << 8;
            kprintf("c2o: virtio-gpu: request 0x%x: %s (0x%lx)\n", type, gpu_resp_name(r), (unsigned long)r);
            ret = -1;
        }
    }
    return ret;
}

int get_modes(gpu_mode *modes) {
    size_t rl = gpu_req_hdr(req(0), GPU_CMD_GET_DISPLAY_INFO, 0, 0);
    uint32_t want = GPU_RESP_OK_DISPLAY_INFO;
    if (batch(1, &rl, &want) != 0) return -1;
    return gpu_parse_display_info(resp(0), g.len[0], modes);
}

// A new resource of w x h on the frame memory, shown on scanout 0, then the
// old one dropped. g.mx held.
int show(uint32_t w, uint32_t h) {
    uint64_t need = static_cast<uint64_t>(w) * h * 4;
    uint64_t phys = g.disp.frame_phys, cap = g.disp.frame_bytes;
    bool fresh = false;
    if (need > cap) {
        cap = (need + (4ull << 20) - 1) & ~((4ull << 20) - 1);
        if (display_carve(cap, &phys) != 0) {
            kprintf("c2o: virtio-gpu: no %lu KiB for a %ux%u frame\n", (unsigned long)(cap >> 10), w, h);
            return -1;
        }
        fresh = true;
    }
    uint32_t id = g.next_id++;
    size_t rl[3];
    uint32_t want[3] = { GPU_RESP_OK_NODATA, GPU_RESP_OK_NODATA, GPU_RESP_OK_NODATA };
    uint32_t len32 = static_cast<uint32_t>(need);
    rl[0] = gpu_req_create_2d(req(0), id, GPU_FORMAT_B8G8R8X8, w, h);
    rl[1] = gpu_req_attach(req(1), id, &phys, &len32, 1);
    rl[2] = gpu_req_set_scanout(req(2), 0, id, { 0, 0, w, h });
    if (batch(3, rl, want) != 0) {
        // Drop whatever part of the new resource exists (best effort); the
        // old one is still on the screen. A fresh frame is kept if the
        // device may still hold it.
        rl[0] = gpu_req_unref(req(0), id);
        bool dropped = !g.broken && batch(1, rl, want) == 0;
        if (fresh && dropped) display_carve_free(phys, cap);
        return -1;
    }
    uint32_t old = g.res;
    uint64_t old_phys = g.disp.frame_phys, old_bytes = g.disp.frame_bytes;
    bool had_frame = g.disp.frame != nullptr;
    // Publish the new frame before anything is freed (the panic path reads
    // these without a lock).
    g.res = id;
    g.disp.frame_phys = phys;
    g.disp.frame_bytes = cap;
    g.disp.frame = reinterpret_cast<uint8_t *>(phys_to_virt(phys));
    g.disp.width = w;
    g.disp.height = h;
    g.disp.stride = w * 4;
    __asm__ volatile("dmb ish" ::: "memory");
    bool detached = true;
    if (old) {
        rl[0] = gpu_req_detach(req(0), old);
        rl[1] = gpu_req_unref(req(1), old);
        detached = batch(2, rl, want) == 0;
    }
    if (fresh && had_frame) {
        if (detached) display_carve_free(old_phys, old_bytes);
        else kprintf("c2o: virtio-gpu: old frame kept (%lu KiB): the device didn't let it go\n",
                     (unsigned long)(old_bytes >> 10));
    }
    return 0;
}

int op_flush(display_dev *d, const display_rect *r, int n) {
    kmutex_lock(&g.mx);
    int ret = 0;
    for (int at = 0; at < n && ret == 0; at += SLOTS / 2) {
        int m = n - at < SLOTS / 2 ? n - at : SLOTS / 2;
        size_t rl[SLOTS];
        uint32_t want[SLOTS];
        for (int i = 0; i < m; i++) {
            const display_rect &c = r[at + i];
            gpu_rect gr = { c.x, c.y, c.w, c.h };
            uint64_t off = static_cast<uint64_t>(c.y) * d->stride + static_cast<uint64_t>(c.x) * 4;
            rl[2 * i] = gpu_req_transfer(req(2 * i), g.res, gr, off, 0, 0);
            rl[2 * i + 1] = gpu_req_flush(req(2 * i + 1), g.res, gr);
            want[2 * i] = want[2 * i + 1] = GPU_RESP_OK_NODATA;
        }
        ret = batch(2 * m, rl, want);
    }
    kmutex_unlock(&g.mx);
    return ret;
}

int op_set_mode(display_dev *, uint32_t w, uint32_t h) {
    kmutex_lock(&g.mx);
    int r = show(w, h);
    kmutex_unlock(&g.mx);
    return r;
}

// One request on the cursor queue. g.mx held.
int cursor_cmd(uint32_t type, uint32_t x, uint32_t y, uint32_t id, uint32_t hx, uint32_t hy) {
    if (g.broken || g.v->nq < 2) return -1;
    uint8_t *rq = req(SLOTS - 1), *rs = resp(SLOTS - 1);
    size_t rl = gpu_req_cursor(rq, type, 0, x, y, id, hx, hy);
    for (int b = 0; b < GPU_HDR; b++) rs[b] = 0;
    uint32_t base = g.cur_done;
    vbuf bufs[2] = { { req_phys(SLOTS - 1), static_cast<uint32_t>(rl), 0 }, { resp_phys(SLOTS - 1), GPU_HDR, 1 } };
    if (virtio_add(g.v, 1, bufs, 2, nullptr, 1) < 0) return -1;
    wait_for(&g.cur_done, base + 1);
    // QEMU answers cursor commands without writing a response; only a
    // written error counts.
    if (g.len[SLOTS] >= GPU_HDR && gpu_resp_check(rs, g.len[SLOTS], GPU_RESP_OK_NODATA, 0, 0) != 0) return -1;
    return g.broken ? -1 : 0;
}

uint32_t cur_x, cur_y;

int op_cursor_image(display_dev *, const uint32_t *img, uint32_t hx, uint32_t hy) {
    kmutex_lock(&g.mx);
    int ret = -1;
    if (!img) {
        ret = cursor_cmd(GPU_CMD_UPDATE_CURSOR, cur_x, cur_y, 0, 0, 0);   // resource 0: hidden
    } else {
        uint32_t *dst = reinterpret_cast<uint32_t *>(g.cur_img);
        for (int i = 0; i < GPU_CURSOR_SIDE * GPU_CURSOR_SIDE; i++) dst[i] = img[i];
        size_t rl[3];
        uint32_t want[3] = { GPU_RESP_OK_NODATA, GPU_RESP_OK_NODATA, GPU_RESP_OK_NODATA };
        int n = 0;
        // Create and attach once each, remembering what succeeded, so a
        // failure part-way can be retried.
        uint32_t len = GPU_CURSOR_SIDE * GPU_CURSOR_SIDE * 4;
        if (!g.cur_created) {
            rl[0] = gpu_req_create_2d(req(0), CURSOR_ID, GPU_FORMAT_B8G8R8A8, GPU_CURSOR_SIDE, GPU_CURSOR_SIDE);
            if (batch(1, rl, want) == 0) g.cur_created = true;
        }
        if (g.cur_created && !g.cur_attached) {
            rl[0] = gpu_req_attach(req(0), CURSOR_ID, &g.cur_phys, &len, 1);
            if (batch(1, rl, want) == 0) g.cur_attached = true;
        }
        if (!g.cur_attached) {
            kmutex_unlock(&g.mx);
            return -1;
        }
        // The spec: the image must be in the resource (fenced) before
        // UPDATE_CURSOR.
        uint32_t flags[3] = { 0, 0, GPU_FLAG_FENCE };
        uint64_t fence[3] = { 0, 0, 1 };
        flags[n] = GPU_FLAG_FENCE;
        fence[n] = 1;
        rl[n] = gpu_req_transfer(req(n), CURSOR_ID, { 0, 0, GPU_CURSOR_SIDE, GPU_CURSOR_SIDE }, 0, GPU_FLAG_FENCE, 1);
        n++;
        if (batch(n, rl, want, flags, fence) == 0) {
            ret = cursor_cmd(GPU_CMD_UPDATE_CURSOR, cur_x, cur_y, CURSOR_ID, hx, hy);
        }
    }
    kmutex_unlock(&g.mx);
    return ret;
}

int op_cursor_move(display_dev *, uint32_t x, uint32_t y) {
    kmutex_lock(&g.mx);
    cur_x = x;
    cur_y = y;
    int r = cursor_cmd(GPU_CMD_MOVE_CURSOR, x, y, 0, 0, 0);
    kmutex_unlock(&g.mx);
    return r;
}

// Panic: bring the device back from any state and show the whole frame.
// Polls with a time limit; touches only memory set aside at start.
bool panic_one(size_t rl) {
    vbuf bufs[2] = { { g.pcmd_phys, static_cast<uint32_t>(rl), 0 }, { g.pcmd_phys + REQ, GPU_HDR, 1 } };
    if (virtq_add(&g.pq, bufs, 2, nullptr) < 0) return false;
    virtio_panic_kick(g.v, 0);
    uint64_t until = counter_now() + counter_freq();      // a second
    void *ck;
    uint32_t l;
    for (;;) {
        int r = virtq_get_used(&g.pq, &ck, &l);
        if (r == 1) return gpu_resp_check(g.pcmd + REQ, l, GPU_RESP_OK_NODATA, 0, 0) == 0;
        if (r < 0 || counter_now() > until) return false;
    }
}

void op_panic_present(display_dev *d) {
    if (!g.pq_mem || virtio_panic_restart(g.v, &g.pq, PANIC_QUEUE, g.pq_mem, g.pq_phys) != 0) return;
    uint32_t w = d->width, h = d->height, len = static_cast<uint32_t>(static_cast<uint64_t>(w) * h * 4);
    uint64_t phys = d->frame_phys;
    gpu_rect all = { 0, 0, w, h };
    panic_one(gpu_req_create_2d(g.pcmd, PANIC_ID, GPU_FORMAT_B8G8R8X8, w, h)) &&
        panic_one(gpu_req_attach(g.pcmd, PANIC_ID, &phys, &len, 1)) &&
        panic_one(gpu_req_set_scanout(g.pcmd, 0, PANIC_ID, all)) &&
        panic_one(gpu_req_transfer(g.pcmd, PANIC_ID, all, 0, 0, 0)) &&
        panic_one(gpu_req_flush(g.pcmd, PANIC_ID, all));
}

const display_ops ops = { op_flush, op_set_mode, op_cursor_image, op_cursor_move, op_panic_present };

// The worker: every WATCH_MS it checks the watchdog (a batch past its
// deadline marks the device broken and wakes the waiter) and, once the
// display is registered, follows display-change events: re-read the modes
// and let the display follow. A failed read is retried next period.
volatile bool registered;

int worker(void *) {
    uint32_t seen = 0;
    for (;;) {
        thread_sleep_ms(WATCH_MS);
        uint64_t dl = g.deadline;
        if (dl && !g.broken && counter_now() > dl) {
            kprintf("c2o: virtio-gpu: no answer in %lu ms; display stopped\n", (unsigned long)TIMEOUT_MS);
            g.broken = 1;
            waitq_wake_all(&g.wq);
        }
        uint32_t now = g.events;
        if (!registered || g.broken || now == seen) continue;
        gpu_mode modes[GPU_MAX_SCANOUTS];
        kmutex_lock(&g.mx);
        int n = get_modes(modes);
        kmutex_unlock(&g.mx);
        if (n < 0) continue;
        seen = now;
        g.disp.pref_width = modes[0].enabled ? modes[0].r.w : 0;
        g.disp.pref_height = modes[0].enabled ? modes[0].r.h : 0;
        display_host_changed(&g.disp);
    }
    return 0;
}

void release_pages() {
    if (g.cmd_phys) pmm_free(g.cmd_phys, CMD_ORDER);
    if (g.cur_phys) pmm_free(g.cur_phys, 2);
    if (g.pq_phys) pmm_free(g.pq_phys, 1);
    if (g.pcmd_phys) pmm_free(g.pcmd_phys, 0);
    g.cmd_phys = g.cur_phys = g.pq_phys = g.pcmd_phys = 0;
    g.pq_mem = nullptr;
}

// A start that failed after the device was claimed: stop the worker's
// work, give the device and the memory up, so ramfb can take over.
int give_up(const char *why) {
    kprintf("c2o: virtio-gpu: %s; falling back\n", why);
    g.broken = 1;
    virtio_abandon(g.v);
    release_pages();
    return -1;
}

}  // namespace

extern "C" int virtio_gpu_start(const struct fdt *, uint32_t w, uint32_t h) {
    virtio_dev *v = virtio_find(VIRTIO_ID_GPU, 0);
    if (!v || v->claimed) return -1;
    g.v = v;
    g.mx = KMUTEX_INIT("virtio-gpu");
    g.wq = WAITQ_INIT;
    g.next_id = 1;
    g.cmd_phys = pmm_alloc(CMD_ORDER);
    g.cur_phys = pmm_alloc(2);                       // 64 x 64 x 4 = 16 KiB
    g.pq_phys = pmm_alloc(1);
    g.pcmd_phys = pmm_alloc(0);
    if (!g.cmd_phys || !g.cur_phys || !g.pq_phys || !g.pcmd_phys || virtq_bytes(PANIC_QUEUE) > 2 * PAGE_SIZE) {
        kprintf("c2o: virtio-gpu: out of memory\n");
        release_pages();
        return -1;
    }
    g.cmd = reinterpret_cast<uint8_t *>(phys_to_virt(g.cmd_phys));
    g.cur_img = reinterpret_cast<uint8_t *>(phys_to_virt(g.cur_phys));
    g.pq_mem = reinterpret_cast<uint8_t *>(phys_to_virt(g.pq_phys));
    g.pcmd = reinterpret_cast<uint8_t *>(phys_to_virt(g.pcmd_phys));
    memset(g.cur_img, 0, 4 * PAGE_SIZE);
    if (virtio_begin(v, 0) != 0 || virtio_queue_setup(v, 0, 64) != 0 || virtio_queue_setup(v, 1, 16) != 0)
        return give_up("device setup failed");
    if (v->q[0].size < 2 * SLOTS) return give_up("control queue too small for a batch");
    if (virtio_ready(v, on_used, on_config) != 0) return give_up("device setup failed");
    // The watchdog runs before the first request.
    g.worker = thread_create("gpu-display", worker, nullptr, THREAD_ANY_CPU);
    if (!g.worker) return give_up("no thread for its worker");
    uint32_t scanouts = virtio_cfg32(v, GPU_CFG_NUM_SCANOUTS);
    kprintf("c2o: virtio-gpu at %p: %s transport, %u scanout%s, irq %u\n", (void *)v->phys,
            v->version == 1 ? "legacy" : "modern", scanouts, scanouts == 1 ? "" : "s", v->intid);
    gpu_mode modes[GPU_MAX_SCANOUTS];
    kmutex_lock(&g.mx);
    int n = get_modes(modes);
    if (n > 0 && modes[0].enabled) {
        g.disp.pref_width = modes[0].r.w;
        g.disp.pref_height = modes[0].r.h;
    }
    if (!w || !h) {
        w = g.disp.pref_width ? g.disp.pref_width : 1280;   // the spec allows a fallback
        h = g.disp.pref_height ? g.disp.pref_height : 800;
    }
    g.disp.name = "virtio-gpu";
    g.disp.ops = &ops;
    int r = show(w, h);
    kmutex_unlock(&g.mx);
    if (r != 0) return give_up("can't show the first frame");
    if (display_register(&g.disp, 20) != 0) return give_up("display not taken");
    registered = true;
    return 0;
}

// Boot tests that need virtio-gpu (display.cpp runs them).
extern "C" int display_test_virtio(const char *name) {
    if (!g.v || !g.res) {
        if (!strncmp(name, "display-", 8)) panic("%s: needs virtio-gpu", name);
        return -1;
    }
    display_surface s;
    display_surface_get(&s);
    if (!strcmp(name, "display-damage")) {
        // Boot frame everywhere, then the test pattern drawn over the whole
        // frame but only three rectangles flushed (one batch): the screen
        // must show the pattern only there.
        display_boot_frame(&s);
        if (display_flush(nullptr, 0) != 0) panic("damage: flush");
        display_test_frame_done("boot");
        display_test_pattern(&s);
        static const display_rect rects[3] = { { 40, 30, 100, 80 }, { 600, 400, 200, 100 }, { 1200, 700, 80, 100 } };
        if (display_flush(rects, 3) != 0) panic("damage: flush of three rectangles");
        display_test_frame_done("damage");
        return 0;
    }
    if (!strcmp(name, "display-resize")) {
        // The host changes the size (the harness asks QEMU's VNC server, as
        // a window resize would); the display follows and redraws. Another
        // thread draws and flushes under the display lock all the while.
        static const uint32_t sizes[2][2] = { { 1024, 768 }, { 1920, 1080 } };
        static volatile int stop;
        static volatile uint32_t draws;
        auto drawer = [](void *) -> int {
            while (!stop) {
                display_lock();
                display_surface ds;
                if (display_surface_get(&ds) == 0) {
                    display_boot_frame(&ds);
                    if (display_flush_locked(nullptr, 0) != 0) panic("resize: drawer's flush failed");
                    draws = draws + 1;
                }
                display_unlock();
                thread_sleep_ms(10);
            }
            return 0;
        };
        thread *t = thread_create("drawer", drawer, nullptr, THREAD_ANY_CPU);
        if (!t) panic("resize: no drawer thread");
        for (auto &sz : sizes) {
            uint32_t before = display_host_changes();
            kprintf("c2o: display: resize %ux%u\n", sz[0], sz[1]);
            display_test_answer();
            for (int i = 0; i < 500 && display_host_changes() == before; i++) thread_sleep_ms(10);
            if (display_host_changes() == before) panic("resize: no display event from the host");
            for (int i = 0; i < 500 && g.disp.width != sz[0]; i++) thread_sleep_ms(10);
            uint32_t before_draws = draws;
            for (int i = 0; i < 500 && draws < before_draws + 2; i++) thread_sleep_ms(10);   // drawn at the new size
            display_test_frame_done("boot");
        }
        stop = 1;
        int code;
        thread_join(t, &code);
        kprintf("c2o: display: drawer thread drew %u frames across the resizes\n", draws);
        return 0;
    }
    if (!strcmp(name, "display-panic")) {
        // The panic path with the driver's lock held and interrupts off.
        display_test_pattern(&s);
        kmutex_lock(&g.mx);
        uint64_t daif;
        __asm__ volatile("mrs %0, daif; msr daifset, #3" : "=r"(daif) :: "memory");
        display_surface ps;
        if (display_panic_surface(&ps) != 0 || ps.px != s.px) panic("panic surface");
        display_panic_present();
        __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
        kmutex_unlock(&g.mx);
        display_test_frame_done("pattern");
        return 0;
    }
    if (!strcmp(name, "display-cursor")) {
        static uint32_t img[GPU_CURSOR_SIDE * GPU_CURSOR_SIDE];
        for (int y = 0; y < GPU_CURSOR_SIDE; y++)
            for (int x = 0; x < GPU_CURSOR_SIDE; x++)
                img[y * GPU_CURSOR_SIDE + x] = x + y < 40 ? 0xFF000000u | TWIN_STEEL : 0;
        if (display_cursor_image(img, 0, 0) != 0) panic("cursor: image refused");
        for (uint32_t i = 0; i < 20; i++)
            if (display_cursor_move(100 + i * 10, 100 + i * 5) != 0) panic("cursor: move refused");
        if (display_cursor_image(nullptr, 0, 0) != 0) panic("cursor: hide refused");
        kprintf("c2o: display: cursor set, moved 20 times, hidden\n");
        return 0;
    }
    return -1;
}
