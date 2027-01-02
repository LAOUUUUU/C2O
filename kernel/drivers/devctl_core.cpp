// The device-control calls of /dev/display0 and /dev/input/N (G5,
// decision 025): length and field checks, clipping, the buffer layout and
// the copy from the program's buffer to the frame. Pure code: every effect
// goes through struct devdisp_env, so the host tests run it against a fake
// and fuzz it (tests/host/test_devctl.c). See docs/modules/devices.md.
// Our own code.
#include "devctl.h"

namespace {

static_assert(sizeof(c2o_input_event) == sizeof(input_event), "the read() format is the kernel event");
static_assert(sizeof(c2o_input_event) == 24, "24-byte events");
static_assert(INPUT_KIND_KEYBOARD == C2O_INPUT_KEYBOARD && INPUT_KIND_MOUSE == C2O_INPUT_MOUSE &&
                  INPUT_KIND_TABLET == C2O_INPUT_TABLET,
              "kinds keep their bits");
static_assert(INPUT_LED_NUM == C2O_INPUT_LED_NUM && INPUT_LED_CAPS == C2O_INPUT_LED_CAPS &&
                  INPUT_LED_SCROLL == C2O_INPUT_LED_SCROLL, "the same lights");
static_assert(INPUT_ABS_MAX == C2O_INPUT_ABS_MAX && INPUT_F_DROPPED == C2O_INPUT_F_DROPPED, "the same scale");
static_assert(sizeof(c2o_display_info) == 40 && sizeof(c2o_display_map) == 32 && sizeof(c2o_display_flush) == 8 &&
                  sizeof(c2o_rect) == 16 && sizeof(c2o_display_wait) == 24 && sizeof(c2o_input_info) == 84,
              "the ABI's sizes");

void zero(void *p, size_t n) {
    auto *b = static_cast<uint8_t *>(p);
    for (size_t i = 0; i < n; i++) b[i] = 0;
}

void copy(void *d, const void *s, size_t n) {
    auto *o = static_cast<uint8_t *>(d);
    auto *i = static_cast<const uint8_t *>(s);
    for (size_t k = 0; k < n; k++) o[k] = i[k];
}

// A program's pixels to the frame, whole words at a time (K3): FLUSH copies
// millions of bytes. d and s have to be aligned alike for words. If both are on a
// multiple of 4 only (the rows of one lie 4 bytes off the other's), it goes pixel
// by pixel, else byte by byte. What is read may change meanwhile: each byte is
// read once and only stored.
using word [[gnu::may_alias]] = uint64_t;
using pixel [[gnu::may_alias]] = uint32_t;
void copy_px(uint8_t *d, const uint8_t *s, size_t n) {
    uintptr_t both = reinterpret_cast<uintptr_t>(d) | reinterpret_cast<uintptr_t>(s);
    uintptr_t off = reinterpret_cast<uintptr_t>(d) ^ reinterpret_cast<uintptr_t>(s);
    if (both % 4 == 0) {
        auto one = [&] {
            *reinterpret_cast<pixel *>(d) = *reinterpret_cast<const pixel *>(s);
            d += 4, s += 4, n -= 4;
        };
        if (off % 8 == 0) {
            if (reinterpret_cast<uintptr_t>(d) % 8 && n >= 4) one();
            for (; n >= 64; d += 64, s += 64, n -= 64) {
                auto *o = reinterpret_cast<word *>(d);
                auto *i = reinterpret_cast<const word *>(s);
                word a = i[0], b = i[1], c = i[2], e = i[3], f = i[4], g = i[5], h = i[6], j = i[7];
                o[0] = a, o[1] = b, o[2] = c, o[3] = e, o[4] = f, o[5] = g, o[6] = h, o[7] = j;
            }
            for (; n >= 8; d += 8, s += 8, n -= 8) *reinterpret_cast<word *>(d) = *reinterpret_cast<const word *>(s);
        }
        while (n >= 4) one();
    }
    copy(d, s, n);
}

uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }

long info(const devdisp_env *e, void *arg, size_t len, size_t *out_len) {
    if (len != sizeof(c2o_display_info)) return C2O_EINVAL;
    c2o_display_info i;
    zero(&i, sizeof i);
    if (e->mode(e->ctx, &i) != 0) return C2O_ENOENT;
    i.name[sizeof i.name - 1] = 0;
    copy(arg, &i, sizeof i);
    *out_len = sizeof i;
    return 0;
}

long map(devdisp *d, const devdisp_env *e, void *arg, size_t len, size_t *out_len) {
    if (len != sizeof(c2o_display_map)) return C2O_EINVAL;
    c2o_display_info i;
    zero(&i, sizeof i);
    if (e->mode(e->ctx, &i) != 0) return C2O_ENOENT;
    if (!d->buf || d->gen != i.generation) {
        uint32_t stride;
        uint64_t npages;
        if (devctl_buffer_layout(i.width, i.height, &stride, &npages) != 0) return C2O_EINVAL;
        int err = C2O_ENOMEM;
        void *b = e->buf_new(e->ctx, npages, &err);
        if (!b) return err < 0 ? err : C2O_ENOMEM;
        if (d->buf) e->buf_put(e->ctx, d->buf);
        *d = { b, npages, i.width, i.height, stride, i.generation };
    }
    int fd = e->buf_fd(e->ctx, d->buf);
    if (fd < 0) return fd;
    c2o_display_map m;
    zero(&m, sizeof m);
    m.fd = fd;
    m.generation = d->gen;
    m.width = d->bw;
    m.height = d->bh;
    m.stride = d->bstride;
    m.bytes = d->npages * DEVCTL_PAGE;
    copy(arg, &m, sizeof m);
    *out_len = sizeof m;
    return fd;
}

long flush(devdisp *d, const devdisp_env *e, const void *arg, size_t len) {
    if (len < sizeof(c2o_display_flush)) return C2O_EINVAL;
    c2o_display_flush h;
    copy(&h, arg, sizeof h);
    // count first, so 8 + 16 * count can't wrap.
    if (h.count > C2O_DISPLAY_FLUSH_MAX || len != sizeof h + static_cast<size_t>(h.count) * sizeof(c2o_rect))
        return C2O_EINVAL;
    if (!d->buf) return C2O_EINVAL;               // nothing mapped yet
    if (h.generation != d->gen) return C2O_ESTALE;
    display_surface s;
    int r = e->frame_lock(e->ctx, d->gen, &s);
    if (r) return r == C2O_ESTALE ? C2O_ESTALE : C2O_EINVAL;
    // What both the buffer and the frame have (equal within a generation;
    // checked anyway).
    uint32_t cw = min32(d->bw, s.w), ch = min32(d->bh, s.h);
    display_rect shown[C2O_DISPLAY_FLUSH_MAX];
    int n = 0;
    const auto *in = static_cast<const uint8_t *>(arg) + sizeof h;
    for (uint32_t k = 0; k < (h.count ? h.count : 1); k++) {
        display_rect c = { 0, 0, d->bw, d->bh };
        if (h.count) copy(&c, in + k * sizeof(c2o_rect), sizeof c);
        if (!devctl_clip(&c, cw, ch)) continue;
        devctl_copy(e->buf_page, e->ctx, d->buf, d->npages, d->bstride, &s, c);
        shown[n++] = c;
    }
    return e->frame_unlock(e->ctx, shown, n);
}

}  // namespace

extern "C" int devctl_buffer_layout(uint32_t w, uint32_t h, uint32_t *stride, uint64_t *npages) {
    if (!w || !h || w > DISPLAY_MAX_SIDE || h > DISPLAY_MAX_SIDE) return C2O_EINVAL;
    *stride = w * 4;
    *npages = (static_cast<uint64_t>(*stride) * h + DEVCTL_PAGE - 1) / DEVCTL_PAGE;
    return 0;
}

extern "C" int devctl_clip(struct display_rect *r, uint32_t w, uint32_t h) {
    if (r->x >= w || r->y >= h || !r->w || !r->h) return 0;
    r->w = min32(r->w, w - r->x);
    r->h = min32(r->h, h - r->y);
    return 1;
}

extern "C" void devctl_copy(uint8_t *(*page)(void *, void *, uint64_t), void *ctx, void *buf, uint64_t npages,
                            uint32_t stride, const struct display_surface *s, struct display_rect r) {
    if (r.x >= s->w || r.y >= s->h || r.w > s->w - r.x || r.h > s->h - r.y) return;
    const uint64_t end = npages * DEVCTL_PAGE;
    for (uint32_t y = r.y; y < r.y + r.h; y++) {
        uint64_t off = static_cast<uint64_t>(y) * stride + static_cast<uint64_t>(r.x) * 4;
        uint64_t left = static_cast<uint64_t>(r.w) * 4;
        uint8_t *dst = s->px + static_cast<uint64_t>(y) * s->stride + static_cast<uint64_t>(r.x) * 4;
        if (off >= end) return;                   // rows below are further on
        if (left > end - off) left = end - off;
        // A row may cross pages: copy it piece by piece.
        while (left) {
            uint64_t in_page = DEVCTL_PAGE - off % DEVCTL_PAGE;
            uint64_t k = left < in_page ? left : in_page;
            copy_px(dst, page(ctx, buf, off / DEVCTL_PAGE) + off % DEVCTL_PAGE, k);
            dst += k;
            off += k;
            left -= k;
        }
    }
}

extern "C" int devctl_op_writes(uint32_t op) {
    return op == C2O_DEVCTL_DISPLAY_INFO || op == C2O_DEVCTL_DISPLAY_MAP || op == C2O_DEVCTL_DISPLAY_WAIT ||
           op == C2O_DEVCTL_INPUT_INFO;
}

extern "C" long devdisp_call(struct devdisp *d, const struct devdisp_env *e, uint32_t op, void *arg, size_t len,
                             size_t *out_len) {
    *out_len = 0;
    switch (op) {
    case C2O_DEVCTL_DISPLAY_INFO:
        return info(e, arg, len, out_len);
    case C2O_DEVCTL_DISPLAY_MAP:
        return map(d, e, arg, len, out_len);
    case C2O_DEVCTL_DISPLAY_FLUSH:
        return flush(d, e, arg, len);
    case C2O_DEVCTL_DISPLAY_WAIT: {
        if (len != sizeof(c2o_display_wait)) return C2O_EINVAL;
        c2o_display_wait w = { 0, 0, 0, 0 };
        int r = e->wait(e->ctx, &w);
        if (r) return r;
        copy(arg, &w, sizeof w);
        *out_len = sizeof w;
        return 0;
    }
    case C2O_DEVCTL_DISPLAY_TEST_PANIC:
        if (!e->test_panic) return C2O_ENOSYS;
        if (len) return C2O_EINVAL;
        e->test_panic(e->ctx);
        return 0;
    default:
        return C2O_ENOSYS;
    }
}

extern "C" void devdisp_close(struct devdisp *d, const struct devdisp_env *e) {
    if (d->buf) e->buf_put(e->ctx, d->buf);
    *d = { nullptr, 0, 0, 0, 0, 0 };
}

extern "C" long devinput_call(struct devinput *d, const struct input_device_info *info, uint32_t op, void *arg,
                              size_t len, size_t *out_len) {
    *out_len = 0;
    switch (op) {
    case C2O_DEVCTL_INPUT_INFO: {
        if (len != sizeof(c2o_input_info)) return C2O_EINVAL;
        c2o_input_info o;
        zero(&o, sizeof o);
        copy(o.name, info->name, sizeof o.name - 1);
        o.kinds = info->kinds & (C2O_INPUT_KEYBOARD | C2O_INPUT_MOUSE | C2O_INPUT_TABLET);
        o.bus = info->bus;
        o.vendor = info->vendor;
        o.product = info->product;
        o.version = info->version;
        o.flags = d->flags;
        o.leds = d->leds;
        copy(arg, &o, sizeof o);
        *out_len = sizeof o;
        return 0;
    }
    case C2O_DEVCTL_INPUT_SET_FLAGS: {
        if (len != sizeof(uint32_t)) return C2O_EINVAL;
        uint32_t f;
        copy(&f, arg, sizeof f);
        if (f & ~C2O_INPUT_NONBLOCK) return C2O_EINVAL;
        d->flags = f;
        return 0;
    }
    default:
        return C2O_ENOSYS;
    }
}

extern "C" long devinput_read_count(size_t len, long max) {
    size_t n = len / sizeof(c2o_input_event);
    if (!n) return C2O_EINVAL;
    return n < static_cast<size_t>(max) ? static_cast<long>(n) : max;
}
