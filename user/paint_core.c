/* The paint demo's drawing (G5): see paint_core.h. Our own code. */
#include "paint_core.h"

void *memcpy(void *d, const void *s, size_t n);

const uint32_t paint_palette[PAINT_COLORS] = {
    0xFFF4F6FA,   /* paper white */
    0xFF4FA3FF,   /* sky */
    0xFF00599C,   /* C2O blue */
    0xFFA8B9CC,   /* steel */
    0xFFFFB347,   /* amber */
    0xFFFF5D73,   /* coral */
};

#define PAGE_BG 0xFF0E1726u
#define BAR_BG 0xFF18233Au
#define BAR_EDGE 0xFF2A3A57u
#define RING_HALO 0xFF0E1726u
#define RING 0xFFF4F6FAu
#define SWATCH 32
#define SWATCH_GAP 16
#define SWATCH_X0 16
#define SWATCH_Y0 12
#define RING_R 10
#define RING_BOX 16          /* the ring's pixels lie within this of the pointer */

static gfx_paint solid(uint32_t argb) { return gfx_paint_solid(gfx_color_from_argb(argb)); }

static int32_t clampi(int64_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : (int32_t)v; }

static void damage(struct paint *p, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    x0 = clampi(x0, 0, (int32_t)p->w);
    x1 = clampi(x1, 0, (int32_t)p->w);
    y0 = clampi(y0, 0, (int32_t)p->h);
    y1 = clampi(y1, 0, (int32_t)p->h);
    if (x0 >= x1 || y0 >= y1) return;
    if (p->d_x0 >= p->d_x1) {
        p->d_x0 = x0, p->d_y0 = y0, p->d_x1 = x1, p->d_y1 = y1;
        return;
    }
    if (x0 < p->d_x0) p->d_x0 = x0;
    if (y0 < p->d_y0) p->d_y0 = y0;
    if (x1 > p->d_x1) p->d_x1 = x1;
    if (y1 > p->d_y1) p->d_y1 = y1;
}

static void swatch_box(int i, float *x, float *y) {
    *x = (float)(SWATCH_X0 + i * (SWATCH + SWATCH_GAP));
    *y = (float)SWATCH_Y0;
}

/* The toolbar: its background, a line under it, the swatches, and a ring
 * round the chosen one. */
static void draw_bar(struct paint *p) {
    gfx_canvas *c = &p->cv;
    gfx_paint bg = solid(BAR_BG), edge = solid(BAR_EDGE), ring = solid(RING);
    gfx_fill_rect(c, 0, 0, (float)p->w, PAINT_BAR - 1, &bg, GFX_BLEND_SRC);
    gfx_fill_rect(c, 0, PAINT_BAR - 1, (float)p->w, 1, &edge, GFX_BLEND_SRC);
    gfx_path path;
    gfx_path_init(&path, &c->al);
    for (int i = 0; i < PAINT_COLORS; i++) {
        float x, y;
        swatch_box(i, &x, &y);
        gfx_paint sw = solid(paint_palette[i]);
        gfx_path_reset(&path);
        gfx_path_round_rect(&path, x, y, SWATCH, SWATCH, 8, 0.6f);
        gfx_fill_path(c, &path, GFX_NONZERO, &sw, GFX_BLEND_SRC_OVER);
        if (i == p->color) {
            gfx_stroke s = { 2, GFX_CAP_BUTT, GFX_JOIN_ROUND, 4 };
            gfx_path_reset(&path);
            gfx_path_round_rect(&path, x - 4, y - 4, SWATCH + 8, SWATCH + 8, 11, 0.6f);
            gfx_stroke_path(c, &path, &s, &ring, GFX_BLEND_SRC_OVER);
        }
    }
    gfx_path_free(&path);
    damage(p, 0, 0, (int32_t)p->w, PAINT_BAR);
}

/* A segment of the brush on the page (a dot when both ends meet). */
static void brush(struct paint *p, int x0, int y0, int x1, int y1) {
    gfx_canvas *c = &p->cv;
    gfx_paint ink = solid(paint_palette[p->color]);
    gfx_path path;
    gfx_path_init(&path, &c->al);
    gfx_save(c);
    gfx_clip_rect(c, (gfx_irect){ 0, PAINT_BAR, (int32_t)p->w, (int32_t)p->h - PAINT_BAR });
    if (x0 == x1 && y0 == y1) {
        gfx_path_ellipse(&path, (float)x0 + 0.5f, (float)y0 + 0.5f, PAINT_BRUSH / 2, PAINT_BRUSH / 2);
        gfx_fill_path(c, &path, GFX_NONZERO, &ink, GFX_BLEND_SRC_OVER);
    } else {
        gfx_stroke s = { PAINT_BRUSH, GFX_CAP_ROUND, GFX_JOIN_ROUND, 4 };
        gfx_path_move_to(&path, (float)x0 + 0.5f, (float)y0 + 0.5f);
        gfx_path_line_to(&path, (float)x1 + 0.5f, (float)y1 + 0.5f);
        gfx_stroke_path(c, &path, &s, &ink, GFX_BLEND_SRC_OVER);
    }
    gfx_restore(c);
    gfx_path_free(&path);
    int m = (int)PAINT_BRUSH;
    damage(p, (x0 < x1 ? x0 : x1) - m, (y0 < y1 ? y0 : y1) - m, (x0 > x1 ? x0 : x1) + m + 1,
           (y0 > y1 ? y0 : y1) + m + 1);
    p->strokes++;
}

/* The output inside the damage: the canvas, then the ring on top. */
static void compose(struct paint *p) {
    if (p->d_x0 >= p->d_x1) return;
    for (int32_t y = p->d_y0; y < p->d_y1; y++)
        memcpy(p->out_img.data + (size_t)y * (size_t)p->out_img.stride + (size_t)p->d_x0 * 4,
               p->canvas_img.data + (size_t)y * (size_t)p->canvas_img.stride + (size_t)p->d_x0 * 4,
               (size_t)(p->d_x1 - p->d_x0) * 4);
    if (!p->seen) return;
    gfx_canvas *c = &p->co;
    gfx_save(c);
    gfx_clip_rect(c, (gfx_irect){ p->d_x0, p->d_y0, p->d_x1 - p->d_x0, p->d_y1 - p->d_y0 });
    float cx = (float)p->x + 0.5f, cy = (float)p->y + 0.5f;
    gfx_path path;
    gfx_path_init(&path, &c->al);
    gfx_path_ellipse(&path, cx, cy, RING_R, RING_R);
    gfx_stroke halo = { 4, GFX_CAP_BUTT, GFX_JOIN_ROUND, 4 }, line = { 2, GFX_CAP_BUTT, GFX_JOIN_ROUND, 4 };
    gfx_paint dark = solid(RING_HALO), light = solid(RING), ink = solid(paint_palette[p->color]);
    gfx_stroke_path(c, &path, &halo, &dark, GFX_BLEND_SRC_OVER);
    gfx_stroke_path(c, &path, &line, &light, GFX_BLEND_SRC_OVER);
    gfx_path_reset(&path);
    gfx_path_ellipse(&path, cx, cy, 3, 3);
    gfx_fill_path(c, &path, GFX_NONZERO, &ink, GFX_BLEND_SRC_OVER);
    gfx_path_free(&path);
    gfx_restore(c);
}

static void ring_damage(struct paint *p) {
    if (p->seen) damage(p, p->x - RING_BOX, p->y - RING_BOX, p->x + RING_BOX + 1, p->y + RING_BOX + 1);
}

static int swatch_at(int x, int y) {
    for (int i = 0; i < PAINT_COLORS; i++) {
        float sx, sy;
        swatch_box(i, &sx, &sy);
        if (x >= (int)sx && x < (int)sx + SWATCH && y >= (int)sy && y < (int)sy + SWATCH) return i;
    }
    return -1;
}

static void apply(struct paint *p) {
    int ox = p->x, oy = p->y;
    int nx = ox, ny = oy;
    if (p->moved) {
        nx = p->nx, ny = p->ny;
    }
    if (p->dx || p->dy) {
        nx = clampi((int64_t)nx + p->dx, 0, (int32_t)p->w - 1);
        ny = clampi((int64_t)ny + p->dy, 0, (int32_t)p->h - 1);
    }
    int moved = p->moved || p->dx || p->dy;
    ring_damage(p);                                   /* where the ring was */
    if (moved && p->down && p->seen) brush(p, ox, oy, nx, ny);
    p->x = nx;
    p->y = ny;
    if (moved) p->seen = 1;
    if (p->press && p->seen) {
        int s = swatch_at(p->x, p->y);
        if (s >= 0) {
            p->color = s;
            draw_bar(p);
        } else if (p->y >= PAINT_BAR) {
            p->down = 1;
            brush(p, p->x, p->y, p->x, p->y);
        }
    }
    if (p->release) p->down = 0;
    ring_damage(p);                                   /* where it is now */
    compose(p);
    p->moved = p->press = p->release = 0;
    p->dx = p->dy = 0;
}

int paint_init(struct paint *p, uint32_t w, uint32_t h, uint32_t *canvas, uint32_t *out, uint32_t out_stride,
               const gfx_allocator *al) {
    *p = (struct paint){ 0 };
    p->w = w;
    p->h = h;
    p->x = (int)w / 2;
    p->y = (int)h / 2;
    p->color = 1;
    p->canvas_img = (gfx_image){ (uint8_t *)canvas, (int32_t)w, (int32_t)h, (int32_t)w * 4, GFX_XRGB8888 };
    p->out_img = (gfx_image){ (uint8_t *)out, (int32_t)w, (int32_t)h, (int32_t)out_stride, GFX_XRGB8888 };
    gfx_init();
    int r = gfx_canvas_init(&p->cv, &p->canvas_img, al);
    if (r) return r;
    if ((r = gfx_canvas_init(&p->co, &p->out_img, al))) {
        gfx_canvas_free(&p->cv);
        return r;
    }
    gfx_paint bg = solid(PAGE_BG);
    gfx_fill_rect(&p->cv, 0, 0, (float)w, (float)h, &bg, GFX_BLEND_SRC);
    draw_bar(p);
    damage(p, 0, 0, (int32_t)w, (int32_t)h);
    compose(p);
    return p->cv.error ? p->cv.error : p->co.error;
}

void paint_free(struct paint *p) {
    gfx_canvas_free(&p->cv);
    gfx_canvas_free(&p->co);
}

void paint_event(struct paint *p, const struct c2o_input_event *e, uint32_t kinds) {
    p->events++;
    switch (e->type) {
    case C2O_INPUT_ABS:
        if (!(kinds & C2O_INPUT_TABLET) || e->value < 0 || e->value > C2O_INPUT_ABS_MAX) break;
        if (e->code == 0) {
            p->nx = (int)(((uint64_t)e->value * p->w) >> 16);
            if (!p->moved) p->ny = p->y;
            p->moved = 1;
        } else if (e->code == 1) {
            p->ny = (int)(((uint64_t)e->value * p->h) >> 16);
            if (!p->moved) p->nx = p->x;
            p->moved = 1;
        }
        break;
    case C2O_INPUT_REL:
        if (!(kinds & C2O_INPUT_MOUSE)) break;
        if (e->code == 0) p->dx += e->value;
        if (e->code == 1) p->dy += e->value;
        break;
    case C2O_INPUT_KEY:
        if (e->code == 0x110 || e->code == 0x14a) {   /* BTN_LEFT, BTN_TOUCH */
            if (e->value == 1) p->press = 1;
            if (e->value == 0) p->release = 1;
        }
        break;
    case C2O_INPUT_SYNC:
        apply(p);
        break;
    default:
        break;
    }
}

int paint_take_damage(struct paint *p, struct c2o_rect *r) {
    if (p->d_x0 >= p->d_x1) return 0;
    *r = (struct c2o_rect){ (uint32_t)p->d_x0, (uint32_t)p->d_y0, (uint32_t)(p->d_x1 - p->d_x0),
                            (uint32_t)(p->d_y1 - p->d_y0) };
    p->d_x0 = p->d_x1 = 0;
    return 1;
}
