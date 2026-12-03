/* The paint demo's drawing (G5): pure code over c2o-gfx, shared by
 * /bin/paint (user/paint.c) and the host replay that makes its golden
 * frames (tests/host/g5/paint_replay.c), so the screen in QEMU and the
 * host's frame are the same pixels. A canvas (the picture: a toolbar of
 * colour swatches and the page) is kept apart from the output (the
 * program's display buffer), which is the canvas with the pointer's ring
 * drawn on top; every change is tracked as one damage rectangle.
 * Our own code. */
#ifndef C2O_PAINT_CORE_H
#define C2O_PAINT_CORE_H
#include <stdint.h>
#include "c2o_abi.h"
#include "gfx.h"

#define PAINT_COLORS 6
#define PAINT_BAR 56          /* toolbar height (pixels) */
#define PAINT_BRUSH 8.0f      /* stroke width */

struct paint {
    uint32_t w, h;
    gfx_image canvas_img, out_img;
    gfx_canvas cv, co;        /* drawing on the canvas; the ring on the output */
    int x, y;                 /* the pointer (pixels) */
    int seen;                 /* it has been placed (the ring shows) */
    int down;                 /* drawing: the left button is held on the page */
    int color;                /* palette index */
    /* What arrived since the last SYNC. */
    int nx, ny, moved, press, release;
    int64_t dx, dy;
    /* Changed pixels not yet taken (x0 < x1 when some). */
    int32_t d_x0, d_y0, d_x1, d_y1;
    uint32_t events, strokes;
};

/* The palette (non-premultiplied 0xAARRGGBB). */
extern const uint32_t paint_palette[PAINT_COLORS];

/* canvas: w*h words (the picture); out: rows of out_stride bytes (the
 * display buffer). Draws the empty picture into both and marks everything
 * damaged. 0 or a GFX error (allocation). */
int paint_init(struct paint *p, uint32_t w, uint32_t h, uint32_t *canvas, uint32_t *out, uint32_t out_stride,
               const gfx_allocator *al);
void paint_free(struct paint *p);
/* One input event from a device of these kinds (C2O_INPUT_*): pointer
 * motion and the left button are gathered and applied on its SYNC. */
void paint_event(struct paint *p, const struct c2o_input_event *e, uint32_t kinds);
/* The rectangle changed since the last call: 1 and *r, or 0. */
int paint_take_damage(struct paint *p, struct c2o_rect *r);
#endif
