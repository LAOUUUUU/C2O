/* Scene to pixels (ws.h): a black desktop, then the windows from the bottom
 * up. Works on one box and shares nothing, so boxes could be drawn side by
 * side. Our own code.
 *
 * So far (G9.1) a window's pixels are copied as they are, one to one from
 * its source's top left corner. ARGB pixels are premultiplied, so that is how
 * they look on black; blending and scaling come with G9.7. */
#include "ws.h"

/* One row of a program's pixels. Each is read once, as it may change
 * meanwhile, and its top byte (alpha, or anything at all) is dropped. */
static void copy_row(uint32_t *to, const uint32_t *from, int32_t n) {
    for (int32_t i = 0; i < n; i++) to[i] = from[i] & 0xffffff;
}

static void draw(const struct ws_surface *f, const struct ws_screen *to, struct ws_box b) {
    const struct ws_buffer *p = f->cur.buffer;
    if (!p || p->format == WIN_A8) return;      /* a mask has no colour of its own */
    b = box_and(b, f->at);
    /* Where its pixels start in the buffer, and no further than they go. */
    int32_t sx = f->cur.src.x / WIN_FX, sy = f->cur.src.y / WIN_FX;
    b = box_and(b, (struct ws_box){ f->at.x0, f->at.y0, f->at.x0 + (int32_t)p->w - sx, f->at.y0 + (int32_t)p->h - sy });
    if (box_empty(b)) return;
    for (int32_t y = b.y0; y < b.y1; y++) {
        const uint8_t *row = p->at + (uint64_t)(uint32_t)(y - f->at.y0 + sy) * p->stride;
        copy_row(to->px + (int64_t)y * to->stride + b.x0, (const uint32_t *)(const void *)row + (b.x0 - f->at.x0 + sx),
                 b.x1 - b.x0);
    }
}

void compose_box(const struct ws_scene *s, const struct ws_screen *to, struct ws_box b) {
    for (int32_t y = b.y0; y < b.y1; y++) {
        uint32_t *row = to->px + (int64_t)y * to->stride;
        for (int32_t x = b.x0; x < b.x1; x++) row[x] = 0;
    }
    for (const struct ws_surface *f = s->bottom; f; f = f->above) {
        struct ws_box part = box_and(b, f->whole);
        int framed = s->frame.draw && !box_empty(part);
        if (framed) s->frame.draw(s->frame.u, f, 0, to, part);
        draw(f, to, b);
        if (framed) s->frame.draw(s->frame.u, f, 1, to, part);
    }
    if (s->cursor.draw) s->cursor.draw(s->cursor.u, 0, 1, to, b);
}
