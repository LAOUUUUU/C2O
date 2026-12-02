/* The kernel display API (G1/G2): one primary display, driven by QEMU's
 * ramfb (fw_cfg) or by virtio-gpu 2D, with a CPU-drawn frame in kernel
 * memory. Drivers fill in struct display_dev; everyone else uses the
 * display_* calls. See docs/modules/display.md. Our own code. */
#ifndef C2O_DISPLAY_H
#define C2O_DISPLAY_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct fdt;

/* Pixels are 32-bit words 0x00RRGGBB (bytes B, G, R, X in memory): the
 * one format every driver scans out. */
#define DISPLAY_FMT_XRGB8888 1
#define DISPLAY_MIN_SIDE 16
#define DISPLAY_MAX_SIDE 4096   /* also bounds every size computation */

struct display_rect { uint32_t x, y, w, h; };

/* A drawing target: px points at row 0, rows are stride bytes apart. */
struct display_surface {
    uint8_t *px;
    uint32_t w, h, stride;
};

/* ---- Drawing (display_draw.cpp: pure, also built on the host) ---- */
static inline uint32_t display_rgb(uint32_t r, uint32_t g, uint32_t b) {
    return (r & 0xff) << 16 | (g & 0xff) << 8 | (b & 0xff);
}
/* Clip r to the surface; returns 0 if nothing is left. */
int display_clip(const struct display_surface *s, struct display_rect *r);
void display_fill(const struct display_surface *s, struct display_rect r, uint32_t rgb);
/* Colour bars, ramps, a 1-pixel border and corner marks: every row, column
 * and channel distinguishable, so stride, format or offset mistakes show. */
void display_test_pattern(const struct display_surface *s);
/* The C2O mark (a C, a 2 and an O across the twin hex: steel hexagon
 * behind, blue in front, their overlap navy as its own region, the letters
 * white, the C navy where it lies on steel), height pixels tall, centred on
 * the pixel corner (cx, cy). Below 96 pixels wide the small mark (one C) is
 * drawn. 4x4 supersampled, integer arithmetic only (the same pixels on the
 * host and in the kernel). */
void display_c2o_mark(const struct display_surface *s, int cx, int cy, int height);
/* The boot frame: black, the mark in the middle, a third of the short side tall. */
void display_boot_frame(const struct display_surface *s);

/* Twinlight brand colours. */
#define TWIN_STEEL   0xA8B9CCu
#define TWIN_BLUE    0x00599Cu
#define TWIN_OVERLAP 0x003F7Au
#define TWIN_WHITE   0xFFFFFFu
#define TWIN_BLACK   0x000000u

/* ---- Drivers ---- */
struct display_dev;
struct display_ops {
    /* Make rects (already clipped, n >= 1) visible. Thread context, the
     * display lock held. 0 or a negative error. */
    int (*flush)(struct display_dev *d, const struct display_rect *r, int n);
    /* Switch to w x h (inside the frame's capacity); 0 or negative. */
    int (*set_mode)(struct display_dev *d, uint32_t w, uint32_t h);
    /* Pointer image: 64x64 0xAARRGGBB, hot spot; img 0 hides it. Optional. */
    int (*cursor_image)(struct display_dev *d, const uint32_t *img, uint32_t hx, uint32_t hy);
    int (*cursor_move)(struct display_dev *d, uint32_t x, uint32_t y);
    /* Panic path: make the whole frame visible again from any state (other
     * CPUs stopped, interrupts off, locks possibly held): no locks, no
     * allocation, no sleeping, bounded polling. Optional (ramfb needs none). */
    void (*panic_present)(struct display_dev *d);
};
struct display_dev {
    const char *name;               /* "ramfb", "virtio-gpu" */
    const struct display_ops *ops;
    uint32_t width, height, stride; /* current mode; stride in bytes */
    uint8_t *frame;                 /* kernel address of row 0 */
    uint64_t frame_phys;            /* physically contiguous */
    uint64_t frame_bytes;           /* capacity of the frame memory */
    /* What the host prefers (virtio-gpu display info), 0 if unknown. */
    uint32_t pref_width, pref_height;
    void *priv;
};

/* A physically contiguous, zeroed region from the page allocator, found
 * at boot while RAM is unfragmented (the buddy allocator stops at 4 MiB
 * blocks): runs of adjacent 4 MiB blocks, the rest given back. 0 or -1. */
int display_carve(uint64_t bytes, uint64_t *phys);
void display_carve_free(uint64_t phys, uint64_t bytes);
/* Pure part, for the host tests: given n block addresses of block bytes
 * each, find k that are physically adjacent; *first = the lowest. 0/-1. */
int display_find_run(const uint64_t *blocks, int n, int k, uint64_t block, uint64_t *first);

/* A driver offers itself; the first one with the highest priority wins
 * (virtio-gpu 20, ramfb 10). Returns 0 if it became primary. */
int display_register(struct display_dev *d, int priority);

/* /chosen/bootargs: the value of the word "key=..." into out: 0 or -1. */
int display_bootarg(const struct fdt *f, const char *key, char *out, size_t n);

/* ---- The API ---- */
/* Boot: probe virtio-gpu, then fall back to ramfb, draw the boot frame.
 * Runs the display boot tests for c2o.test=display-*. */
void display_init(const struct fdt *f);

struct display_info {
    const char *name;
    uint32_t width, height, stride, format;
    uint32_t pref_width, pref_height;
};
int display_get(struct display_info *out);           /* 0, or -1: no display */
/* The frame as a surface. It stays valid only while the display lock is
 * held: a host resize may move the frame. Drawing from another thread:
 * display_lock(), display_surface_get(), draw, display_flush_locked(),
 * display_unlock(). (The boot thread's own tests draw unlocked: nothing
 * else draws then.) */
int display_surface_get(struct display_surface *out);
void display_lock(void);
void display_unlock(void);
int display_flush(const struct display_rect *r, int n);   /* r 0: everything; takes the lock */
int display_flush_locked(const struct display_rect *r, int n);
int display_set_mode(uint32_t w, uint32_t h);
int display_cursor_image(const uint32_t *img, uint32_t hx, uint32_t hy);
int display_cursor_move(uint32_t x, uint32_t y);
/* The driver saw the host change its preferred mode (virtio-gpu event). */
void display_host_changed(struct display_dev *d);
uint32_t display_host_changes(void);
/* What to draw after the display follows a host size change (default:
 * the boot frame; the G4 console sets its own). */
void display_set_redraw(void (*fn)(const struct display_surface *s));
/* Boot tests: print "c2o: display: frame done TAG-WxH" and wait for the
 * harness's line (it screendumps in between). */
void display_test_frame_done(const char *tag);
void display_test_answer(void);     /* wait for the harness's line */

/* Panic takeover (for the panic screen, G4): lock-free. Fills *out with the
 * frame (0 if there is no display), then display_panic_present() shows it. */
int display_panic_surface(struct display_surface *out);
void display_panic_present(void);

#ifdef __cplusplus
}
#endif
#endif
