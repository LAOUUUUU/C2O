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
/* One client (the G4 console) is told around every mode change: suspend()
 * before the frame may move (stop drawing into it), resume(new surface)
 * after (redraw everything), with the display lock held. Neither may take
 * the display lock or sleep. */
struct display_client {
    void (*suspend)(void);
    void (*resume)(const struct display_surface *s);
};
void display_set_client(const struct display_client *c);
/* G5: one program owns the screen (/dev/display0, devdisplay.cpp). While
 * owned, the client stays suspended, and after a host mode change the
 * frame is cleared to black instead of redrawn (the owner redraws: it sees
 * the new display_generation). display_acquire: 0, or -1 (no display, or
 * already owned). display_release: the client resumes on the current frame
 * (the console redraws itself), or with no client the redraw function's
 * frame is drawn and flushed. Thread context; they take the display lock. */
int display_acquire(void);
void display_release(void);
int display_owned(void);
/* Counts mode changes (also failed attempts: the frame may have moved).
 * Read it with the display lock held to pair it with a surface. */
uint32_t display_generation(void);

/* Boot tests: print "c2o: display: frame done TAG-WxH" and wait for the
 * harness's line (it screendumps in between). */
void display_test_frame_done(const char *tag);
void display_test_answer(void);     /* wait for the harness's line */

/* Panic takeover (for the panic screen, G4): lock-free. Fills *out with the
 * frame (0 if there is no display), then display_panic_present() shows it. */
int display_panic_surface(struct display_surface *out);
void display_panic_present(void);

/* ---- Text console (G4) ----
 * A grid of 8x16 cells (16x32 on screens 2560x1440 and up) with an 8-pixel
 * margin, drawn straight into a surface. display_console_core.cpp is pure
 * (also built on the host, where tests/host/console_replay.c turns a
 * serial log into the frame the screen must show). Bytes: printable ASCII,
 * '\r', '\n' (also back to column 0), '\b', '\t' (every 8 columns);
 * other controls are ignored, escape sequences (ESC [ ... final) skipped,
 * a UTF-8 sequence shows one box. The cursor is a bar under its cell. */
#define CON_MAX_COLS 512
#define CON_MAX_ROWS 256
#define CON_FG 0xE4E8EEu            /* text */
#define CON_BG 0x000000u            /* the canvas */
#define CON_CURSOR 0x418AD1u        /* Twinlight accent-fg */
struct qr_code;
struct display_console {
    uint16_t cols, rows, col, row;
    uint8_t scale;
    uint8_t state;                  /* escape parser */
    uint8_t wrap;                   /* the last column was written: the next character wraps */
    uint8_t stale;                  /* cells changed with no surface: redraw everything */
    uint8_t lazy;                   /* kernel: scrolls, resizes and starts only mark stale */
    uint32_t gen;                   /* counts the times it went stale (con_repaint restarts) */
    int32_t x0, y0;                 /* pixel origin of cell (0, 0) */
    struct display_rect dirty;      /* pixels changed since the last take (w 0: none) */
    uint8_t cell[CON_MAX_ROWS][CON_MAX_COLS];
};
/* Fit the grid to s (s may be 0: cells only), clear and draw the cursor. */
void con_init(struct display_console *c, const struct display_surface *s);
/* A new size: keep the cursor's row and the rows above it that still fit,
 * then redraw everything. */
void con_resize(struct display_console *c, const struct display_surface *s);
/* One byte. s 0 = the frame is away (cells only; the next con_resize or
 * con_redraw draws them). */
void con_putc(struct display_console *c, const struct display_surface *s, char ch);
void con_redraw(struct display_console *c, const struct display_surface *s);
/* Lazy mode (the kernel's sink runs with interrupts off): a scroll, a
 * resize or a start changes only the cells and marks the console stale;
 * nothing is drawn while stale. con_repaint then draws it back in short
 * steps: call with step 0, then with what it returns, until it returns 0
 * (the console is current again, everything dirty). A step returns -1 if
 * the console went stale again meanwhile (start over at 0). Between steps
 * the caller may drop its lock. */
int con_repaint(struct display_console *c, const struct display_surface *s, int step, uint32_t *gen);
/* The pixels changed since the last call: 1 and the rect, or 0. */
int con_take_dirty(struct display_console *c, struct display_rect *r);
/* A string at pixel (x, y), cells scaled by scale; clipped to s. */
void con_text(const struct display_surface *s, int x, int y, const char *t, uint32_t fg, uint32_t bg, int scale);
/* The panic screen: the caption on top, the QR code below it with a light
 * quiet zone of 4 modules, as large as fits (modules at least 2 pixels when
 * the screen allows). Pure drawing; lock-free. */
void display_panic_screen(const struct display_surface *s, const struct qr_code *q, const char *caption);
/* Kernel side (display_console.cpp): the console on the primary display.
 * Started by input_init unless c2o.console=off or a display-* or input-*
 * test owns the screen. */
void display_console_start(const struct fdt *f);
int display_console_active(void);

#ifdef __cplusplus
}
#endif
#endif
