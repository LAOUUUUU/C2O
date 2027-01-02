/* Devices one program drives itself (G5, decision 025): /dev/display0 and
 * /dev/input/N, opened exclusively, controlled with devctl(fd, op, arg,
 * len) (c2o_abi.h). The checks and the copy to the screen are pure code
 * (devctl_core.cpp, also built on the host and fuzzed there under ASan):
 * every effect goes through an environment of calls, which the kernel
 * (devdisplay.cpp) or a host test's fake provides. See
 * docs/modules/devices.md. Our own code. */
#ifndef C2O_DEVCTL_H
#define C2O_DEVCTL_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "display.h"
#include "input.h"
#ifdef __cplusplus
extern "C" {
#endif

/* The largest argument any op takes (a FLUSH with every rectangle). */
#define DEVCTL_ARG_MAX (8 + 16 * C2O_DISPLAY_FLUSH_MAX)
#define DEVCTL_PAGE 4096u

/* ---- The display ---- */
struct devdisp_env {
    void *ctx;
    /* The current mode, its generation and the driver's name: 0, or -1
     * when there is no display. */
    int (*mode)(void *ctx, struct c2o_display_info *out);
    /* A new zeroed buffer of npages pages: a handle, or 0 with *err set
     * (C2O_ENOMEM, C2O_EAGAIN). */
    void *(*buf_new)(void *ctx, uint64_t npages, int *err);
    void (*buf_put)(void *ctx, void *buf);
    /* The kernel address of page i (< npages) of buf. */
    uint8_t *(*buf_page)(void *ctx, void *buf, uint64_t i);
    /* A new fd on buf (read and write) in the calling process: the fd, or
     * a negative error. */
    int (*buf_fd)(void *ctx, void *buf);
    /* Take the display lock; if the mode's generation is still gen, the
     * frame in *s and 0 (the lock stays held), else C2O_ESTALE (released). */
    int (*frame_lock)(void *ctx, uint32_t gen, struct display_surface *s);
    /* Show n (0..C2O_DISPLAY_FLUSH_MAX) clipped rectangles of the frame
     * and release the lock: 0 or a negative error. */
    int (*frame_unlock)(void *ctx, const struct display_rect *r, int n);
    /* WAIT: 0 and *w, or C2O_EINTR. */
    int (*wait)(void *ctx, struct c2o_display_wait *w);
    /* The deliberate panic (booted with c2o.g5=panic), or 0 when not allowed. */
    void (*test_panic)(void *ctx);
};

/* One open /dev/display0 (the owner's state). Zeroed = nothing mapped. */
struct devdisp {
    void *buf;           /* the buffer of generation gen, or 0 */
    uint64_t npages;
    uint32_t bw, bh, bstride, gen;
};

/* One devctl call. arg holds len bytes in kernel memory (copied in from
 * the caller); an op with an answer writes it there and sets *out_len to
 * the bytes to copy back (0 otherwise). The op's result (>= 0: the new fd
 * for MAP, else 0) or a negative error. Never touches anything outside
 * arg[0..len), the buffer's pages and the frame. */
long devdisp_call(struct devdisp *d, const struct devdisp_env *e, uint32_t op, void *arg, size_t len,
                  size_t *out_len);
/* The last file closed: the buffer reference goes (mappings keep it alive). */
void devdisp_close(struct devdisp *d, const struct devdisp_env *e);

/* A buffer for w x h (1..DISPLAY_MAX_SIDE): rows of w words, whole pages.
 * 0, or C2O_EINVAL for a size out of range. */
int devctl_buffer_layout(uint32_t w, uint32_t h, uint32_t *stride, uint64_t *npages);
/* Clip r to [0, w) x [0, h) without overflow: 1 and the clipped r, or 0
 * when nothing is left. */
int devctl_clip(struct display_rect *r, uint32_t w, uint32_t h);
/* Copy r of a paged buffer (pages from page(), rows stride bytes apart)
 * into s at the same place. r must lie inside the buffer's w x h and s;
 * anything past npages pages or outside s is skipped (defence). */
void devctl_copy(uint8_t *(*page)(void *ctx, void *buf, uint64_t i), void *ctx, void *buf, uint64_t npages,
                 uint32_t stride, const struct display_surface *s, struct display_rect r);
/* 1 if the op answers through arg (the caller checks it is writable
 * before the call, so a MAP never leaves an fd behind on a bad pointer). */
int devctl_op_writes(uint32_t op);

/* ---- Input ---- */
struct devinput {
    int device;          /* the kernel's input device index */
    uint32_t flags;      /* C2O_INPUT_NONBLOCK */
    uint32_t leds;       /* the lock keys' lights: set before each call */
};
/* INFO and SET_FLAGS, as devdisp_call. */
long devinput_call(struct devinput *d, const struct input_device_info *info, uint32_t op, void *arg, size_t len,
                   size_t *out_len);
/* How many whole events a read of len bytes takes (at most max), or
 * C2O_EINVAL when not even one fits. */
long devinput_read_count(size_t len, long max);

/* ---- The kernel side (devdisplay.cpp) ---- */
#ifndef C2O_HOST_TEST
struct fdt;
/* Boot, after display_init and the input devices: /dev/display0 (if a
 * display exists) and /dev/input/N for each input device. */
void devices_init(const struct fdt *f);
#endif

#ifdef __cplusplus
}
#endif
#endif
