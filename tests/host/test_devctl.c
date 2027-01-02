/* Host tests for kernel/drivers/devctl_core.cpp (G5, decision 025): the
 * device-control calls of /dev/display0 and /dev/input/N against a fake
 * environment. Every length and field check, clipping at the edges and
 * past 2^32, the buffer layout, MAP reuse within a generation, ESTALE
 * after a mode change, the copy to the frame (only the flushed rectangles
 * change, row padding never), and a fuzz of 300,000 random calls (random
 * ops, lengths and bytes, mode changes, failing allocations) under
 * ASan/UBSan, checked against a model of the frame and of every buffer
 * reference. Each buffer page is its own allocation and every argument
 * exactly len bytes, so a read or write one byte out of bounds stops ASan.
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "devctl.h"

/* ---- The fake environment ---- */
struct fbuf {
    uint64_t npages;
    uint8_t **pages;
    int refs;
};

#define MAX_BUFS 4096
static struct fake {
    int have_display;
    uint32_t w, h, gen, pad;          /* pad: bytes after each frame row */
    uint8_t *frame;
    int locked;
    struct fbuf *bufs[MAX_BUFS];
    int nbufs, live_bufs, news;
    int fail_new, fail_fd;
    int fds;                          /* fds handed out (each holds a reference) */
    struct fbuf *fd_buf[1 << 16];
    int unlocks, last_n;
    struct display_rect last[C2O_DISPLAY_FLUSH_MAX];
    int panics;
    uint64_t frame_no;
} F;

static uint32_t fstride(void) { return F.w * 4 + F.pad; }

static void fake_set_mode(uint32_t w, uint32_t h, uint32_t pad) {
    free(F.frame);
    F.w = w;
    F.h = h;
    F.pad = pad;
    F.gen++;
    F.frame = malloc((size_t)fstride() * h);
    for (size_t i = 0; i < (size_t)fstride() * h; i++) F.frame[i] = (uint8_t)rand();
}

static int fk_mode(void *ctx, struct c2o_display_info *o) {
    (void)ctx;
    if (!F.have_display) return -1;
    memset(o, 0, sizeof *o);
    o->width = F.w;
    o->height = F.h;
    o->format = C2O_DISPLAY_XRGB8888;
    o->generation = F.gen;
    o->pref_width = 640;
    o->pref_height = 480;
    memcpy(o->name, "fake-gpu", 9);
    return 0;
}

static void *fk_buf_new(void *ctx, uint64_t npages, int *err) {
    (void)ctx;
    if (F.fail_new) {
        *err = C2O_EAGAIN;
        return 0;
    }
    struct fbuf *b = calloc(1, sizeof *b);
    b->npages = npages;
    b->pages = calloc(npages, sizeof *b->pages);
    for (uint64_t i = 0; i < npages; i++) b->pages[i] = calloc(1, DEVCTL_PAGE);
    b->refs = 1;
    F.bufs[F.nbufs++ % MAX_BUFS] = b;
    F.live_bufs++;
    F.news++;
    return b;
}

static void fbuf_put(struct fbuf *b) {
    if (--b->refs) return;
    for (uint64_t i = 0; i < b->npages; i++) free(b->pages[i]);
    free(b->pages);
    free(b);
    F.live_bufs--;
}

static void fk_buf_put(void *ctx, void *buf) {
    (void)ctx;
    fbuf_put(buf);
}

static uint8_t *fk_buf_page(void *ctx, void *buf, uint64_t i) {
    (void)ctx;
    struct fbuf *b = buf;
    if (i >= b->npages) abort();      /* the core must never ask past the end */
    return b->pages[i];
}

static int fk_buf_fd(void *ctx, void *buf) {
    (void)ctx;
    if (F.fail_fd) return C2O_EMFILE;
    struct fbuf *b = buf;
    b->refs++;
    F.fd_buf[F.fds] = b;
    return 3 + F.fds++;
}

static int fk_frame_lock(void *ctx, uint32_t gen, struct display_surface *s) {
    (void)ctx;
    if (F.locked) abort();
    if (gen != F.gen) return C2O_ESTALE;
    F.locked = 1;
    s->px = F.frame;
    s->w = F.w;
    s->h = F.h;
    s->stride = fstride();
    return 0;
}

static int fk_frame_unlock(void *ctx, const struct display_rect *r, int n) {
    (void)ctx;
    if (!F.locked || n < 0 || n > C2O_DISPLAY_FLUSH_MAX) abort();
    for (int i = 0; i < n; i++)
        if (!r[i].w || !r[i].h || r[i].x >= F.w || r[i].y >= F.h || r[i].w > F.w - r[i].x || r[i].h > F.h - r[i].y)
            abort();                   /* the core passes only clipped, non-empty rectangles */
    memcpy(F.last, r, (size_t)n * sizeof *r);
    F.last_n = n;
    F.locked = 0;
    F.unlocks++;
    return 0;
}

static int fk_wait(void *ctx, struct c2o_display_wait *w) {
    (void)ctx;
    w->frame = ++F.frame_no;
    w->time_ns = F.frame_no * 16666667ull;
    w->generation = F.gen;
    return 0;
}

static void fk_panic(void *ctx) {
    (void)ctx;
    F.panics++;
}

static struct devdisp_env ENV = { 0, fk_mode, fk_buf_new, fk_buf_put, fk_buf_page, fk_buf_fd,
                                  fk_frame_lock, fk_frame_unlock, fk_wait, 0 };

static void fake_reset(void) {
    free(F.frame);
    for (int i = 0; i < F.fds; i++) fbuf_put(F.fd_buf[i]);
    memset(&F, 0, sizeof F);
    F.have_display = 1;
    fake_set_mode(64, 48, 12);
    ENV.test_panic = 0;
}

/* Close every fd the core handed out (their references). */
static void fake_close_fds(void) {
    for (int i = 0; i < F.fds; i++) fbuf_put(F.fd_buf[i]);
    F.fds = 0;
}

static long call(struct devdisp *d, uint32_t op, void *arg, size_t len, size_t *out_len) {
    /* Exactly len bytes, so ASan sees any access past them. */
    void *a = malloc(len);
    if (len) memcpy(a, arg, len);
    long r = devdisp_call(d, &ENV, op, a, len, out_len);
    if (*out_len > len) abort();
    if (*out_len && arg) memcpy(arg, a, *out_len);
    free(a);
    if (F.locked) abort();             /* every path gives the display lock back */
    return r;
}

static uint32_t buf_px(struct fbuf *b, uint32_t stride, uint32_t x, uint32_t y) {
    uint64_t off = (uint64_t)y * stride + (uint64_t)x * 4;
    uint32_t v;
    memcpy(&v, b->pages[off / DEVCTL_PAGE] + off % DEVCTL_PAGE, 4);
    return v;
}

static void buf_fill(struct fbuf *b) {
    for (uint64_t i = 0; i < b->npages; i++)
        for (uint32_t j = 0; j < DEVCTL_PAGE; j++) b->pages[i][j] = (uint8_t)rand();
}

/* ---- Unit tests ---- */
static void test_layout_clip(void) {
    uint32_t st;
    uint64_t np;
    CHECK(devctl_buffer_layout(1, 1, &st, &np) == 0 && st == 4 && np == 1);
    CHECK(devctl_buffer_layout(1280, 800, &st, &np) == 0 && st == 5120 && np == 1000);
    CHECK(devctl_buffer_layout(1024, 1, &st, &np) == 0 && st == 4096 && np == 1);
    CHECK(devctl_buffer_layout(1025, 1, &st, &np) == 0 && st == 4100 && np == 2);
    CHECK(devctl_buffer_layout(4096, 4096, &st, &np) == 0 && st == 16384 && np == 16384);
    CHECK(devctl_buffer_layout(0, 1, &st, &np) == C2O_EINVAL);
    CHECK(devctl_buffer_layout(1, 0, &st, &np) == C2O_EINVAL);
    CHECK(devctl_buffer_layout(4097, 1, &st, &np) == C2O_EINVAL);
    CHECK(devctl_buffer_layout(1, 4097, &st, &np) == C2O_EINVAL);

    struct display_rect r = { 10, 10, 20, 20 };
    CHECK(devctl_clip(&r, 100, 100) && r.x == 10 && r.w == 20);
    r = (struct display_rect){ 90, 95, 20, 20 };
    CHECK(devctl_clip(&r, 100, 100) && r.w == 10 && r.h == 5);
    r = (struct display_rect){ 100, 0, 1, 1 };
    CHECK(!devctl_clip(&r, 100, 100));
    r = (struct display_rect){ 0, 0, 0, 5 };
    CHECK(!devctl_clip(&r, 100, 100));
    r = (struct display_rect){ 0xffffffffu, 0, 2, 2 };
    CHECK(!devctl_clip(&r, 100, 100));
    r = (struct display_rect){ 5, 7, 0xffffffffu, 0xfffffff0u };
    CHECK(devctl_clip(&r, 100, 100) && r.x == 5 && r.w == 95 && r.y == 7 && r.h == 93);
    r = (struct display_rect){ 0, 0, 5, 5 };
    CHECK(!devctl_clip(&r, 0, 100));

    CHECK(devctl_op_writes(C2O_DEVCTL_DISPLAY_INFO) && devctl_op_writes(C2O_DEVCTL_DISPLAY_MAP) &&
          devctl_op_writes(C2O_DEVCTL_DISPLAY_WAIT) && devctl_op_writes(C2O_DEVCTL_INPUT_INFO));
    CHECK(!devctl_op_writes(C2O_DEVCTL_DISPLAY_FLUSH) && !devctl_op_writes(C2O_DEVCTL_INPUT_SET_FLAGS) &&
          !devctl_op_writes(C2O_DEVCTL_DISPLAY_TEST_PANIC) && !devctl_op_writes(0x9999));
}

static void test_info_wait_ops(void) {
    fake_reset();
    struct devdisp d = { 0 };
    struct c2o_display_info info;
    uint8_t big[256] = { 0 };
    size_t ol;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info, &ol) == 0 && ol == sizeof info);
    CHECK(info.width == 64 && info.height == 48 && info.format == C2O_DISPLAY_XRGB8888 && info.generation == F.gen);
    CHECK(info.pref_width == 640 && !strcmp(info.name, "fake-gpu"));
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info - 1, &ol) == C2O_EINVAL && ol == 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_INFO, big, sizeof info + 1, &ol) == C2O_EINVAL && ol == 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_INFO, 0, 0, &ol) == C2O_EINVAL);
    F.have_display = 0;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info, &ol) == C2O_ENOENT && ol == 0);
    struct c2o_display_map m;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol) == C2O_ENOENT && ol == 0 && !d.buf);
    F.have_display = 1;

    struct c2o_display_wait w;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_WAIT, &w, sizeof w, &ol) == 0 && ol == sizeof w && w.frame == 1);
    CHECK(w.generation == F.gen && w.reserved == 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_WAIT, big, sizeof w + 8, &ol) == C2O_EINVAL);

    /* The deliberate panic only where the kernel allows it, with no argument. */
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_TEST_PANIC, 0, 0, &ol) == C2O_ENOSYS && F.panics == 0);
    ENV.test_panic = fk_panic;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_TEST_PANIC, &w, 4, &ol) == C2O_EINVAL && F.panics == 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_TEST_PANIC, 0, 0, &ol) == 0 && F.panics == 1);
    ENV.test_panic = 0;

    CHECK(call(&d, 0x0105, &w, sizeof w, &ol) == C2O_ENOSYS);
    CHECK(call(&d, C2O_DEVCTL_INPUT_INFO, &w, sizeof w, &ol) == C2O_ENOSYS);
    CHECK(call(&d, 0, 0, 0, &ol) == C2O_ENOSYS);
    devdisp_close(&d, &ENV);
    CHECK(F.live_bufs == 0);
}

static void test_map(void) {
    fake_reset();
    struct devdisp d = { 0 };
    struct c2o_display_map m;
    size_t ol;
    long fd = call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol);
    CHECK(fd == 3 && m.fd == 3 && ol == sizeof m);
    CHECK(m.generation == F.gen && m.width == 64 && m.height == 48 && m.stride == 256 && m.bytes == 3 * 4096);
    CHECK(F.news == 1 && F.live_bufs == 1 && d.buf && d.gen == F.gen);
    void *first = d.buf;
    /* Same generation: another fd on the same buffer. */
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol) == 4 && F.news == 1 && d.buf == first);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m - 1, &ol) == C2O_EINVAL && ol == 0);
    /* A failed fd: an error, no answer. */
    F.fail_fd = 1;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol) == C2O_EMFILE && ol == 0);
    F.fail_fd = 0;
    /* A new mode: a new buffer; the old one lives on through its fds. */
    fake_set_mode(100, 30, 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol) == 5 && F.news == 2 && d.buf != first);
    CHECK(m.width == 100 && m.height == 30 && m.stride == 400 && m.bytes == 3 * 4096 && F.live_bufs == 2);
    /* A refused allocation keeps what was there. */
    void *second = d.buf;
    fake_set_mode(20, 20, 4);
    F.fail_new = 1;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol) == C2O_EAGAIN && d.buf == second && ol == 0);
    F.fail_new = 0;
    fake_close_fds();
    CHECK(F.live_bufs == 1);
    devdisp_close(&d, &ENV);
    CHECK(F.live_bufs == 0 && !d.buf);
    devdisp_close(&d, &ENV);           /* twice: nothing */
}

static void test_flush(void) {
    fake_reset();
    struct devdisp d = { 0 };
    size_t ol;
    struct { struct c2o_display_flush h; struct c2o_rect r[C2O_DISPLAY_FLUSH_MAX + 1]; } fl;
    memset(&fl, 0, sizeof fl);
    /* Nothing mapped yet. */
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8, &ol) == C2O_EINVAL && F.unlocks == 0);
    struct c2o_display_map m;
    call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol);
    struct fbuf *b = d.buf;
    buf_fill(b);
    fl.h.generation = m.generation;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 7, &ol) == C2O_EINVAL);
    fl.h.count = 2;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8 + 16, &ol) == C2O_EINVAL);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8 + 48, &ol) == C2O_EINVAL);
    fl.h.count = C2O_DISPLAY_FLUSH_MAX + 1;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl, &ol) == C2O_EINVAL);
    fl.h.count = 0x40000001u;           /* 8 + 16 * count wraps in 32 bits */
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 24, &ol) == C2O_EINVAL);
    CHECK(F.unlocks == 0);

    /* count 0: the whole buffer; row padding untouched. */
    uint8_t *before = malloc((size_t)fstride() * F.h);
    memcpy(before, F.frame, (size_t)fstride() * F.h);
    fl.h.count = 0;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8, &ol) == 0 && ol == 0);
    CHECK(F.unlocks == 1 && F.last_n == 1 && F.last[0].w == 64 && F.last[0].h == 48);
    int bad = 0;
    for (uint32_t y = 0; y < F.h; y++) {
        for (uint32_t x = 0; x < F.w; x++) {
            uint32_t v;
            memcpy(&v, F.frame + (size_t)y * fstride() + x * 4, 4);
            bad += v != buf_px(b, m.stride, x, y);
        }
        bad += memcmp(F.frame + (size_t)y * fstride() + F.w * 4, before + (size_t)y * fstride() + F.w * 4, F.pad) != 0;
    }
    CHECK(bad == 0);

    /* Rectangles: clipped, the empty ones dropped; only they change. */
    buf_fill(b);
    memcpy(before, F.frame, (size_t)fstride() * F.h);
    fl.h.count = 4;
    fl.r[0] = (struct c2o_rect){ 2, 3, 5, 4 };
    fl.r[1] = (struct c2o_rect){ 60, 40, 100, 100 };          /* clipped to 4 x 8 */
    fl.r[2] = (struct c2o_rect){ 64, 0, 1, 1 };               /* outside: dropped */
    fl.r[3] = (struct c2o_rect){ 10, 10, 0xffffffffu, 1 };     /* to the edge */
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8 + 4 * 16, &ol) == 0);
    CHECK(F.last_n == 3 && F.last[1].w == 4 && F.last[1].h == 8 && F.last[2].w == 54);
    bad = 0;
    for (uint32_t y = 0; y < F.h; y++)
        for (uint32_t x = 0; x < F.w; x++) {
            int in = (x >= 2 && x < 7 && y >= 3 && y < 7) || (x >= 60 && y >= 40) || (y == 10 && x >= 10);
            uint32_t v, was;
            memcpy(&v, F.frame + (size_t)y * fstride() + x * 4, 4);
            memcpy(&was, before + (size_t)y * fstride() + x * 4, 4);
            bad += v != (in ? buf_px(b, m.stride, x, y) : was);
        }
    CHECK(bad == 0);
    /* Every rectangle outside: the lock is still given back, nothing shown. */
    fl.h.count = 1;
    fl.r[0] = (struct c2o_rect){ 0, 48, 10, 10 };
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 24, &ol) == 0 && F.last_n == 0);

    /* The caller's generation must be the buffer's... */
    fl.h.generation = m.generation + 1;
    int u = F.unlocks;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 24, &ol) == C2O_ESTALE && F.unlocks == u);
    /* ...and the display's: after a mode change, ESTALE until a new MAP. */
    fl.h.generation = m.generation;
    fake_set_mode(32, 32, 0);
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 24, &ol) == C2O_ESTALE && F.unlocks == u);
    call(&d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m, &ol);
    fl.h.generation = m.generation;
    fl.h.count = 0;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8, &ol) == 0 && F.last[0].w == 32);
    /* The frame shrank without a new generation (cannot happen through the
     * kernel; checked anyway): the copy stays inside the frame. */
    uint32_t keep_w = F.w;
    F.w = 16;
    fl.h.count = 0;
    CHECK(call(&d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8, &ol) == 0 && F.last_n == 1 && F.last[0].w == 16);
    F.w = keep_w;
    free(before);
    fake_close_fds();
    devdisp_close(&d, &ENV);
    CHECK(F.live_bufs == 0);
}

/* A buffer smaller than its rectangle claims (cannot happen through MAP,
 * which sizes it): the copy stays inside the pages it has. */
static void test_copy_defence(void) {
    fake_reset();
    int err;
    struct fbuf *b = fk_buf_new(0, 2, &err);
    buf_fill(b);
    struct display_surface s = { F.frame, F.w, F.h, fstride() };
    /* 64 x 48 at stride 256 needs 3 pages; only 2 exist. */
    devctl_copy(fk_buf_page, 0, b, b->npages, 256, &s, (struct display_rect){ 0, 0, 64, 48 });
    uint32_t v;
    memcpy(&v, F.frame + (size_t)10 * fstride(), 4);
    CHECK(v == buf_px(b, 256, 0, 10));
    /* A rectangle outside the surface: skipped. */
    devctl_copy(fk_buf_page, 0, b, b->npages, 256, &s, (struct display_rect){ 60, 0, 10, 1 });
    devctl_copy(fk_buf_page, 0, b, b->npages, 256, &s, (struct display_rect){ 0, 47, 1, 5 });
    /* A row that ends in the middle of a page boundary crossing (stride 4100). */
    struct fbuf *c = fk_buf_new(0, 3, &err);
    buf_fill(c);
    devctl_copy(fk_buf_page, 0, c, c->npages, 4100, &s, (struct display_rect){ 0, 0, 64, 2 });
    memcpy(&v, F.frame + fstride() + 63 * 4, 4);
    CHECK(v == buf_px(c, 4100, 63, 1));
    /* A row that starts in the last page and runs past it: cut at the end. */
    struct fbuf *e2 = fk_buf_new(0, 2, &err);
    buf_fill(e2);
    devctl_copy(fk_buf_page, 0, e2, e2->npages, 8000, &s, (struct display_rect){ 0, 0, 64, 2 });
    memcpy(&v, F.frame + fstride() + 47 * 4, 4);
    CHECK(v == buf_px(e2, 8000, 47, 1));             /* 8000 + 188 < 8192: copied */
    /* Rectangles past the surface's edges, with a buffer big enough to
     * supply them: nothing outside the surface is written (ASan) and the
     * row padding stays. */
    struct fbuf *big = fk_buf_new(0, 8, &err);
    buf_fill(big);
    uint8_t *was = malloc((size_t)fstride() * F.h);
    memcpy(was, F.frame, (size_t)fstride() * F.h);
    devctl_copy(fk_buf_page, 0, big, big->npages, 512, &s, (struct display_rect){ 60, 0, 10, 1 });
    devctl_copy(fk_buf_page, 0, big, big->npages, 512, &s, (struct display_rect){ 0, 46, 1, 5 });
    CHECK(memcmp(was, F.frame, (size_t)fstride() * F.h) == 0);
    free(was);
    fbuf_put(big);
    fbuf_put(e2);
    fbuf_put(b);
    fbuf_put(c);
    CHECK(F.live_bufs == 0);
}

/* K3: the copy goes in whole words, with a pixel before and after them. Every
 * start and width, with rows that lie 0 to 7 bytes off the buffer's words, over
 * pages and against a copy byte by byte: the same bytes, and none beside them. */
static void test_copy_words(void) {
    enum { WIDE = 48, HIGH = 3 };
    fake_reset();
    int err;
    struct fbuf *b = fk_buf_new(0, 4, &err);
    for (uint64_t i = 0; i < 4 * DEVCTL_PAGE; i++) b->pages[i / DEVCTL_PAGE][i % DEVCTL_PAGE] = (uint8_t)(i * 7 + i / 251);
    unsigned wrong = 0;
    /* The middle row crosses a page wherever it starts: 4,000 + 48 pixels and 4,096. */
    static const uint32_t strides[] = { 192, 196, 4000, 4004, 4094 };
    for (unsigned k = 0; k < sizeof strides / sizeof strides[0]; k++)
        for (uint32_t skew = 0; skew < 8; skew++)
            for (uint32_t pad = 0; pad < 8; pad += pad < 4 ? 1 : 4)
                for (uint32_t x = 0; x < 12; x++)
                    for (uint32_t w = 1; w <= WIDE - x; w += w < 20 ? 1 : 7) {
                        uint32_t fs = WIDE * 4 + pad;
                        size_t n = (size_t)fs * HIGH + 16;
                        uint8_t *got = aligned_alloc(16, (n + 31) & ~(size_t)15), *want = malloc(n);
                        memset(got, 0xee, n);
                        memset(want, 0xee, n);
                        struct display_surface s = { got + skew, WIDE, HIGH, fs };
                        devctl_copy(fk_buf_page, 0, b, b->npages, strides[k], &s, (struct display_rect){ x, 0, w, HIGH });
                        for (uint32_t y = 0; y < HIGH; y++)
                            for (uint32_t i = 0; i < w * 4; i++) {
                                uint64_t at = (uint64_t)y * strides[k] + x * 4 + i;
                                want[skew + (size_t)y * fs + x * 4 + i] = b->pages[at / DEVCTL_PAGE][at % DEVCTL_PAGE];
                            }
                        wrong += memcmp(got, want, n) != 0;
                        free(got);
                        free(want);
                    }
    CHECK(wrong == 0);
    fbuf_put(b);
    CHECK(F.live_bufs == 0);
}

static void test_input(void) {
    struct input_device_info info;
    memset(&info, 'x', sizeof info);
    memcpy(info.name, "QEMU Virtio Tablet", 19);
    info.kinds = INPUT_KIND_TABLET | INPUT_KIND_KEYBOARD;
    info.bus = 6;
    info.vendor = 0x627;
    info.product = 1;
    info.version = 2;
    struct devinput d = { 2, 0, INPUT_LED_CAPS };
    struct c2o_input_info o;
    size_t ol;
    void *a = malloc(sizeof o);
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_INFO, a, sizeof o, &ol) == 0 && ol == sizeof o);
    memcpy(&o, a, sizeof o);
    CHECK(!strcmp(o.name, "QEMU Virtio Tablet") && o.kinds == (C2O_INPUT_TABLET | C2O_INPUT_KEYBOARD));
    CHECK(o.bus == 6 && o.vendor == 0x627 && o.product == 1 && o.version == 2 && o.flags == 0 && o.leds == C2O_INPUT_LED_CAPS);
    d.leds = 0;
    /* A name with no NUL in it still ends with one. */
    memset(info.name, 'n', sizeof info.name);
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_INFO, a, sizeof o, &ol) == 0);
    memcpy(&o, a, sizeof o);
    CHECK(o.name[63] == 0 && o.name[62] == 'n' && o.leds == 0);
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_INFO, a, sizeof o - 1, &ol) == C2O_EINVAL && ol == 0);
    free(a);
    uint32_t *fl = malloc(4);
    *fl = C2O_INPUT_NONBLOCK;
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_SET_FLAGS, fl, 4, &ol) == 0 && ol == 0 && d.flags == 1);
    *fl = 2;
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_SET_FLAGS, fl, 4, &ol) == C2O_EINVAL && d.flags == 1);
    *fl = 0;
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_SET_FLAGS, fl, 4, &ol) == 0 && d.flags == 0);
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_INPUT_SET_FLAGS, fl, 3, &ol) == C2O_EINVAL);
    free(fl);
    CHECK(devinput_call(&d, &info, C2O_DEVCTL_DISPLAY_INFO, 0, 0, &ol) == C2O_ENOSYS);
    CHECK(devinput_call(&d, &info, 0x0203, 0, 0, &ol) == C2O_ENOSYS);

    CHECK(sizeof(struct c2o_input_event) == 24 && sizeof(struct c2o_input_event) == sizeof(struct input_event));
    CHECK(devinput_read_count(0, 64) == C2O_EINVAL && devinput_read_count(23, 64) == C2O_EINVAL);
    CHECK(devinput_read_count(24, 64) == 1 && devinput_read_count(47, 64) == 1 && devinput_read_count(48, 64) == 2);
    CHECK(devinput_read_count(24 * 1000, 64) == 64 && devinput_read_count((size_t)-1, 64) == 64);
}

/* ---- Fuzz: random calls against a model ---- */
static uint32_t rnd(void) { return (uint32_t)rand() << 16 ^ (uint32_t)rand(); }

static uint32_t edgy(uint32_t lim) {
    switch (rand() % 6) {
    case 0: return 0;
    case 1: return lim;
    case 2: return lim ? lim - 1 : 0;
    case 3: return 0xffffffffu - (uint32_t)(rand() % 3);
    default: return lim ? (uint32_t)rand() % (lim + 4) : (uint32_t)rand() % 4;
    }
}

static void test_fuzz(void) {
    fake_reset();
    struct devdisp d = { 0 };
    uint8_t *model = malloc((size_t)fstride() * F.h);
    memcpy(model, F.frame, (size_t)fstride() * F.h);
    int ok_flush = 0, ok_map = 0, stale = 0, inval = 0;
    uint8_t arg[DEVCTL_ARG_MAX + 32];
    for (int it = 0; it < 300000; it++) {
        int what = rand() % 100;
        if (what < 2) {                                 /* the host changes the mode */
            fake_set_mode(1 + rand() % 80, 1 + rand() % 60, (uint32_t)(rand() % 3) * 4);
            free(model);
            model = malloc((size_t)fstride() * F.h);
            memcpy(model, F.frame, (size_t)fstride() * F.h);
            continue;
        }
        if (what < 3) {                                 /* the program closes some fds */
            fake_close_fds();
            continue;
        }
        if (what < 5 && d.buf) {                        /* the program draws */
            buf_fill(d.buf);
            continue;
        }
        F.fail_new = rand() % 50 == 0;
        F.fail_fd = rand() % 50 == 0;
        if (F.fds > 60000) fake_close_fds();
        static const uint32_t ops[] = { C2O_DEVCTL_DISPLAY_INFO, C2O_DEVCTL_DISPLAY_MAP, C2O_DEVCTL_DISPLAY_FLUSH,
                                        C2O_DEVCTL_DISPLAY_FLUSH, C2O_DEVCTL_DISPLAY_FLUSH, C2O_DEVCTL_DISPLAY_WAIT,
                                        C2O_DEVCTL_DISPLAY_TEST_PANIC, C2O_DEVCTL_INPUT_INFO, 0 };
        uint32_t op = ops[rand() % 9];
        if (!op) op = rnd();
        size_t len;
        for (size_t i = 0; i < sizeof arg; i++) arg[i] = (uint8_t)rand();
        uint32_t count = 0;
        if (op == C2O_DEVCTL_DISPLAY_FLUSH) {
            count = rand() % 4 ? (uint32_t)rand() % 8 : edgy(C2O_DISPLAY_FLUSH_MAX);
            uint32_t gen = rand() % 8 ? d.gen : rnd();
            memcpy(arg, &gen, 4);
            memcpy(arg + 4, &count, 4);
            uint32_t bw = d.bw, bh = d.bh;
            for (uint32_t i = 0; i < count && i < C2O_DISPLAY_FLUSH_MAX; i++) {
                struct c2o_rect r = { edgy(bw), edgy(bh), edgy(bw), edgy(bh) };
                memcpy(arg + 8 + 16 * i, &r, 16);
            }
            len = rand() % 10 ? 8 + 16 * (size_t)(count <= C2O_DISPLAY_FLUSH_MAX ? count : 1) : (size_t)rand() % (sizeof arg);
        } else if (op == C2O_DEVCTL_DISPLAY_INFO) {
            len = rand() % 10 ? sizeof(struct c2o_display_info) : (size_t)rand() % 64;
        } else if (op == C2O_DEVCTL_DISPLAY_MAP) {
            len = rand() % 10 ? sizeof(struct c2o_display_map) : (size_t)rand() % 64;
        } else if (op == C2O_DEVCTL_DISPLAY_WAIT) {
            len = rand() % 10 ? sizeof(struct c2o_display_wait) : (size_t)rand() % 64;
        } else {
            len = rand() % 3 ? 0 : (size_t)rand() % (sizeof arg);
        }
        ENV.test_panic = rand() % 2 ? fk_panic : 0;
        /* What the model says a successful flush does, worked out before the call. */
        struct devdisp before = d;
        size_t ol;
        int news = F.news;
        int u = F.unlocks;
        long r = call(&d, op, arg, len, &ol);
        if (r == C2O_ESTALE) stale++;
        if (r == C2O_EINVAL) inval++;
        if (op == C2O_DEVCTL_DISPLAY_FLUSH && r == 0) {
            ok_flush++;
            CHECK(F.unlocks == u + 1);
            struct fbuf *b = before.buf;
            uint32_t cw = before.bw < F.w ? before.bw : F.w, ch = before.bh < F.h ? before.bh : F.h;
            struct c2o_rect whole = { 0, 0, before.bw, before.bh };
            for (uint32_t i = 0; i < (count ? count : 1); i++) {
                struct c2o_rect rr = whole;
                if (count) memcpy(&rr, arg + 8 + 16 * i, 16);
                uint64_t x1 = (uint64_t)rr.x + rr.w, y1 = (uint64_t)rr.y + rr.h;
                if (x1 > cw) x1 = cw;
                if (y1 > ch) y1 = ch;
                for (uint64_t y = rr.y; y < y1; y++)
                    for (uint64_t x = rr.x; x < x1; x++) {
                        uint32_t v = buf_px(b, before.bstride, (uint32_t)x, (uint32_t)y);
                        memcpy(model + y * fstride() + x * 4, &v, 4);
                    }
            }
            if (memcmp(model, F.frame, (size_t)fstride() * F.h)) {
                CHECK(!"frame differs from the model");
                memcpy(model, F.frame, (size_t)fstride() * F.h);
            }
        } else {
            CHECK(F.unlocks == u || (op == C2O_DEVCTL_DISPLAY_FLUSH && r == 0));
        }
        if (op == C2O_DEVCTL_DISPLAY_MAP && r >= 0) {
            ok_map++;
            CHECK(d.gen == F.gen && d.bw == F.w && d.bh == F.h && d.bstride == F.w * 4);
            CHECK(F.news == news + (before.buf && before.gen == F.gen ? 0 : 1));
        }
        if (r >= 0 && op != C2O_DEVCTL_DISPLAY_MAP) CHECK(r == 0);
        if (r < 0) CHECK(ol == 0);
    }
    printf("test_devctl: fuzz: %d flushes, %d maps, %d stale, %d refused as invalid\n", ok_flush, ok_map, stale,
           inval);
    CHECK(ok_flush > 10000 && ok_map > 1000 && stale > 100 && inval > 10000);
    fake_close_fds();
    devdisp_close(&d, &ENV);
    CHECK(F.live_bufs == 0);
    free(model);
}

int main(void) {
    srand(25);
    test_layout_clip();
    test_info_wait_ops();
    test_map();
    test_flush();
    test_copy_defence();
    test_copy_words();
    test_input();
    test_fuzz();
    fake_reset();
    free(F.frame);
    CHECK_DONE("test_devctl");
}
