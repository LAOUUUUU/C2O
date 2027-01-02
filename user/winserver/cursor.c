/* The pointer's picture (seat.h), drawn into the frame on top of everything: one
 * of our own shapes, or a small picture of the program that has the pointer. Our
 * own code and our own shapes.
 *
 * A shape is a few filled outlines and lines on a grid of half units. For each pixel
 * the distance to the nearest of them says how much of it is covered, so one
 * description serves every scale. Light, with a dark rim: seen on anything. */
#include "seat.h"

#define FILL 0xf2f4f7u                         /* Twinlight's text, dark theme */
#define RIM  0x0b0d10u                         /* and its surface-1 */

/* width, how many points, the points; then the next one, up to a width of -1.
 * Width 0: a filled outline; else a line that wide to both sides. */
#define END (-1)
#define DART 0, 4, 3, 3, 3, 34, 12, 26, 25, 25
#define HEADS 1, 3, 12, 16, 6, 22, 12, 28, 1, 3, 32, 16, 38, 22, 32, 28      /* < > */
static const int8_t arrow[] = { DART, END };
static const int8_t text[] = { 1, 2, 16, 8, 16, 36, 1, 3, 10, 5, 16, 8, 22, 5, 1, 3, 10, 39, 16, 36, 22, 39, END };
static const int8_t hand[] = { 4, 2, 18, 8, 18, 26, 3, 2, 25, 18, 25, 26, 3, 2, 31, 21, 31, 30, 3, 2, 8, 25, 14, 33,
                               0, 5, 14, 24, 34, 24, 34, 32, 30, 42, 17, 42, END };
static const int8_t cross[] = { 1, 2, 22, 6, 22, 38, 1, 2, 6, 22, 38, 22, END };
static const int8_t wait[] = { 4, 1, 8, 22, 4, 1, 22, 22, 4, 1, 36, 22, END };
static const int8_t busy[] = { DART, 3, 1, 22, 38, 3, 1, 32, 38, 3, 1, 42, 38, END };
static const int8_t moving[] = { 1, 2, 22, 7, 22, 37, 1, 2, 7, 22, 37, 22, 1, 3, 17, 11, 22, 6, 27, 11,
                                 1, 3, 17, 33, 22, 38, 27, 33, 1, 3, 11, 17, 6, 22, 11, 27, 1, 3, 33, 17, 38, 22, 33, 27, END };
static const int8_t no[] = { 2, 9, 36, 28, 36, 16, 28, 8, 16, 8, 8, 16, 8, 28, 16, 36, 28, 36, 36, 28, 2, 2, 12, 12, 32, 32, END };
static const int8_t grab[] = { 3, 2, 14, 13, 14, 26, 3, 2, 21, 8, 21, 26, 3, 2, 28, 10, 28, 26, 3, 2, 34, 15, 34, 28,
                               3, 2, 6, 24, 13, 33, 0, 5, 11, 24, 37, 24, 36, 32, 32, 42, 17, 42, END };
static const int8_t grabbing[] = { 3, 2, 14, 21, 14, 26, 3, 2, 21, 19, 21, 26, 3, 2, 28, 19, 28, 26, 3, 2, 34, 21, 34, 28,
                                   3, 2, 9, 27, 13, 33, 0, 5, 11, 24, 37, 24, 36, 32, 32, 42, 17, 42, END };
static const int8_t size[] = { 1, 2, 7, 22, 37, 22, HEADS, END };
static const int8_t corner[] = { 1, 2, 10, 10, 34, 34, 1, 3, 10, 18, 10, 10, 18, 10, 1, 3, 34, 26, 34, 34, 26, 34, END };
static const int8_t column[] = { 1, 2, 22, 6, 22, 38, HEADS, END };
static const int8_t copy[] = { DART, 1, 2, 34, 27, 34, 41, 1, 2, 27, 34, 41, 34, END };
static const int8_t link[] = { DART, 1, 2, 27, 43, 40, 30, 1, 3, 31, 30, 40, 30, 40, 39, END };
static const int8_t help[] = { DART, 1, 6, 29, 27, 31, 24, 37, 24, 39, 28, 34, 32, 34, 35, 1, 1, 34, 42, END };

enum { AS_IS, TURNED, MIRRORED };              /* TURNED: across and down change places */
#define MIDDLE 22, 22
static const struct shape { const int8_t *p; uint8_t how, hot_x, hot_y; } shapes[WIN_CUR_COUNT] = {
    [WIN_CUR_ARROW] = { arrow, AS_IS, 3, 3 }, [WIN_CUR_TEXT] = { text, AS_IS, 16, 22 },
    [WIN_CUR_HAND] = { hand, AS_IS, 18, 5 }, [WIN_CUR_CROSS] = { cross, AS_IS, MIDDLE },
    [WIN_CUR_WAIT] = { wait, AS_IS, MIDDLE }, [WIN_CUR_BUSY] = { busy, AS_IS, 3, 3 },
    [WIN_CUR_MOVE] = { moving, AS_IS, MIDDLE }, [WIN_CUR_NO] = { no, AS_IS, MIDDLE },
    [WIN_CUR_GRAB] = { grab, AS_IS, 22, 28 }, [WIN_CUR_GRABBING] = { grabbing, AS_IS, 22, 28 },
    [WIN_CUR_SIZE_H] = { size, AS_IS, MIDDLE }, [WIN_CUR_SIZE_V] = { size, TURNED, MIDDLE },
    [WIN_CUR_SIZE_DOWN] = { corner, AS_IS, MIDDLE }, [WIN_CUR_SIZE_UP] = { corner, MIRRORED, MIDDLE },
    [WIN_CUR_COL] = { column, AS_IS, MIDDLE }, [WIN_CUR_ROW] = { column, TURNED, MIDDLE },
    [WIN_CUR_COPY] = { copy, AS_IS, 3, 3 }, [WIN_CUR_LINK] = { link, AS_IS, 3, 3 },
    [WIN_CUR_HELP] = { help, AS_IS, 3, 3 },
};

/* ---- a shape's pixels ---- */
/* Lengths here are 1/64 units. Everything lies half a unit further: so at scale 1 a line
 * fills whole pixels. */
#define SHIFT 1
struct point { int32_t x, y; };
static struct point point(const int8_t *p, int how) {
    int32_t x = p[0], y = p[1];
    if (how == TURNED) x = p[1], y = p[0];
    if (how == MIRRORED) x = 2 * 22 - x;
    return (struct point){ (x + SHIFT) * 32, (y + SHIFT) * 32 };
}

static int32_t root(uint32_t v) {
    uint32_t r = 0;
    for (uint32_t b = 1u << 12; b; b >>= 1)
        if ((r + b) * (r + b) <= v) r += b;
    return (int32_t)r;
}

static int32_t distance(struct point p, struct point a, struct point b) {
    int32_t x = b.x - a.x, y = b.y - a.y, len = x * x + y * y, along = (p.x - a.x) * x + (p.y - a.y) * y;
    if (along > len) along = len;
    if (along > 0) {
        a.x += (int32_t)((int64_t)x * along / len);
        a.y += (int32_t)((int64_t)y * along / len);
    }
    x = p.x - a.x;
    y = p.y - a.y;
    return root((uint32_t)(x * x + y * y));
}

/* From p to the shape's edge: below 0 inside. */
static int32_t outside(const struct shape *s, struct point p) {
    int32_t best = 1 << 20;
    for (const int8_t *q = s->p; *q != END; q += 2 + 2 * q[1]) {
        int n = q[1], in = 0;
        int32_t d = 1 << 20;
        struct point a = point(q + 2, s->how);
        if (!q[0]) a = point(q + 2 * n, s->how);           /* closed: from the last to the first */
        for (int i = 0; i < n; i++) {
            struct point b = point(q + 2 + 2 * i, s->how);
            int32_t e = distance(p, a, b);
            if (e < d) d = e;
            if ((a.y > p.y) != (b.y > p.y) &&
                p.x < a.x + (int32_t)((int64_t)(b.x - a.x) * (p.y - a.y) / (b.y - a.y))) in = !in;
            a = b;
        }
        d = q[0] ? d - q[0] * 32 : in ? -d : d;
        if (d < best) best = d;
    }
    return best;
}

/* How much of a pixel is covered whose middle is this far outside. */
static uint8_t covered(int32_t d, uint32_t scale) {
    int32_t a = 128 - d * (int32_t)scale / 64;
    return (uint8_t)(a < 0 ? 0 : a > 255 ? 255 : a);
}

#define RIM_WIDTH 80                           /* 1 1/4 units */
static void make(struct cursor *c, uint32_t shape, uint32_t scale) {
    if (c->have == shape && c->scale == scale) return;
    c->have = shape;
    c->scale = scale;
    c->size = (int32_t)(CURSOR_GRID * scale / WIN_FX);
    for (int32_t i = 0; i < c->size * c->size; i++) {
        struct point p = { (2 * (i % c->size) + 1) * 8192 / (int32_t)scale, (2 * (i / c->size) + 1) * 8192 / (int32_t)scale };
        int32_t d = outside(&shapes[shape], p);
        c->fill[i] = covered(d, scale);
        c->all[i] = covered(d - RIM_WIDTH, scale);
    }
}

/* ---- where it is ---- */
/* The size of a program's picture on the screen: 0 if it can't be the pointer's. A
 * larger one would lie over other windows, above everything. */
static int32_t picture_size(const struct ws *w, const struct ws_surface *s, uint32_t px) {
    int64_t u = (int64_t)px * WIN_FX * WIN_FX / s->cursor.scale;
    return s->cursor.buffer->format == WIN_A8 || u > CURSOR_MAX * WIN_FX ? 0 : win_px((int32_t)u, w->scene.scale);
}

static int32_t within(int32_t v, int32_t most) { return v < 0 ? 0 : v > most ? most : v; }

void cursor_set(struct ws *w, struct cursor *c, int32_t x, int32_t y, uint32_t shape, const struct ws_surface *s) {
    struct ws_box at = { 0 };
    if (s) {
        int32_t pw = picture_size(w, s, s->cursor.buffer->w), ph = picture_size(w, s, s->cursor.buffer->h);
        if (pw && ph) {                         /* the pointer is always on it, or at its edge */
            at.x0 = x - within(win_px(s->cursor.hot_x, w->scene.scale), pw);
            at.y0 = y - within(win_px(s->cursor.hot_y, w->scene.scale), ph);
            at.x1 = at.x0 + pw;
            at.y1 = at.y0 + ph;
        } else s = 0;
    }
    if (!s && shape != WIN_CUR_NONE) {
        uint32_t scale = (uint32_t)((uint64_t)w->scene.scale * w->settings.pointer_scale / WIN_FX);
        if (scale > CURSOR_PX * WIN_FX / CURSOR_GRID) scale = CURSOR_PX * WIN_FX / CURSOR_GRID;
        make(c, shape, scale);
        at.x0 = x - (shapes[shape].hot_x + SHIFT) * (int32_t)scale / (2 * WIN_FX);
        at.y0 = y - (shapes[shape].hot_y + SHIFT) * (int32_t)scale / (2 * WIN_FX);
        at.x1 = at.x0 + c->size;
        at.y1 = at.y0 + c->size;
    }
    if (s == c->s && (s || shape == c->shape) && at.x0 == c->at.x0 && at.y0 == c->at.y0 && at.x1 == c->at.x1 && at.y1 == c->at.y1)
        return;
    scene_damage(&w->scene, c->at);
    scene_damage(&w->scene, at);
    c->s = s;
    c->shape = shape;
    c->at = at;
}

void cursor_hide(struct ws *w, struct cursor *c) {
    scene_damage(&w->scene, c->at);
    c->s = 0;
    c->shape = WIN_CUR_NONE;
    c->at = (struct ws_box){ 0 };
}

/* ---- drawing ---- */
/* a of 255 parts of `add` on what is left of d. */
static uint32_t mix(uint32_t d, uint32_t add, uint32_t a) {
    uint32_t v = 0;
    for (int k = 0; k < 24; k += 8) v |= ((d >> k & 0xff) * (255 - a) + (add >> k & 0xff) * a + 127) / 255 << k;
    return v;
}
/* Premultiplied: a channel may say more than its alpha, and ends at 255. */
static uint32_t over(uint32_t d, uint32_t s) {
    uint32_t v = 0;
    for (int k = 0; k < 24; k += 8) {
        uint32_t c = (s >> k & 0xff) + ((d >> k & 0xff) * (255 - (s >> 24)) + 127) / 255;
        v |= (c > 255 ? 255 : c) << k;
    }
    return v;
}

void cursor_draw(void *u, const struct ws_surface *f, int on_top, const struct ws_screen *to, struct ws_box b) {
    const struct cursor *c = u;
    const struct ws_buffer *p = c->s ? c->s->cursor.buffer : 0;
    int32_t w = c->at.x1 - c->at.x0, h = c->at.y1 - c->at.y0;
    (void)f, (void)on_top;
    b = box_and(b, c->at);
    for (int32_t y = b.y0; y < b.y1; y++) {
        uint32_t *row = to->px + (int64_t)y * to->stride;
        for (int32_t x = b.x0; x < b.x1; x++) {
            int32_t i = x - c->at.x0, k = y - c->at.y0;
            if (p) {                            /* the pixel its middle falls on, read once */
                uint64_t sx = (2 * (uint64_t)i + 1) * p->w / (2 * (uint64_t)w), sy = (2 * (uint64_t)k + 1) * p->h / (2 * (uint64_t)h);
                uint32_t v;
                __builtin_memcpy(&v, p->at + sy * p->stride + sx * 4, 4);
                row[x] = p->format == WIN_XRGB8888 ? v & 0xffffff : over(row[x], v);
            } else {
                uint32_t n = (uint32_t)(k * c->size + i);
                row[x] = mix(mix(row[x], RIM, c->all[n]), FILL, c->fill[n]);
            }
        }
    }
}
