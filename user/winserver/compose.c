/* Scene to pixels (ws.h): a black desktop, then the windows from the bottom
 * up, without what others hide. Works on one box and shares nothing, so boxes
 * could be drawn side by side. Our own code.
 *
 * The windows in the box are put in a list once, as layers: the boxes in which a
 * window hides what is below, and the rest of it, which may let that through. Then
 * the box is drawn in bands: rows in which the same things lie side by side. For
 * each band the list is read from the top down, with one bit for each pixel of the
 * row that nothing hides yet; that gives the pieces to draw. They are drawn from
 * the bottom up.
 *
 * What that costs at most, whatever windows there are (scene_choose limits the list
 * and the see-through area): for each row one look at every layer; each pixel once
 * from an opaque layer or the desktop, and WS_THROUGH screens' worth from
 * see-through ones; no more than two pieces for each layer, and one. */
#include "ws.h"

/* hides: all of b is opaque. Else what is left of the window: b without the columns
 * from cut0 to cut1 in the rows from top to end, which are its largest opaque box. */
struct layer {
    struct ws_box b;
    const struct ws_surface *f;
    int32_t cut0, cut1, top, end;
    int hides;
    /* 1: all of b is the picture's, one to one: x, y shows the buffer's x + dx, y + dy. */
    int plain;
    int32_t dx, dy;
};
struct layers { int n; struct layer at[WS_LOOK]; };
struct piece { int32_t x0, x1; const struct layer *l; };       /* l NULL: the desktop */
/* The widest a box is drawn in one go, in pixels and words. */
#define WIDE  2048
#define WORDS (WIDE / 64)

/* ---- the pixels of one window ---- */
/* Which of the buffer's pixels are seen where: the one in which the middle of
 * the screen's pixel falls (scene_picture has the same sum). A picture of
 * another size than its window looks coarse so; smoothing is G9.7's. */
struct along { int64_t num, den, step; };      /* pixel i: (num + i * step) / den */
static struct along along(int32_t src, int64_t from, int64_t to) {
    return (struct along){ (int64_t)src * 2 * to + from, 2 * to * WIN_FX, 2 * from };
}

#define PIECE 256
/* n pixels of a row, each read once: a program may change them meanwhile. */
static void fetch(uint32_t *own, const uint32_t *row, struct along a, int32_t i, int32_t n) {
    int64_t at = a.num + i * a.step;
    int64_t x = at / a.den, rest = at % a.den;
    if (a.step == a.den) {                      /* one to one */
        __builtin_memcpy(own, row + x, (size_t)n * 4);
        return;
    }
    int64_t whole = a.step / a.den, more = a.step % a.den;
    for (int32_t k = 0; k < n; k++) {
        own[k] = row[x];
        x += whole;
        rest += more;
        if (rest >= a.den) x++, rest -= a.den;
    }
}

/* Premultiplied ARGB over what is there, each channel in 8 bits as it is
 * encoded. A channel larger than its alpha is wrong but harmless: it ends at
 * 255. */
static void blend(uint32_t *to, const uint32_t *own, int32_t n) {
    for (int32_t k = 0; k < n; k++) {
        uint32_t s = own[k], d = to[k], left = 255 - (s >> 24);
        uint32_t rb = (d & 0xff00ff) * left + 0x800080, g = (d >> 8 & 0xff) * left + 0x80;
        rb = ((rb + (rb >> 8 & 0xff00ff)) >> 8 & 0xff00ff) + (s & 0xff00ff);
        g = ((g + (g >> 8)) >> 8) + (s >> 8 & 0xff);
        rb |= 0x1000100 - (rb >> 8 & 0x10001);  /* over 255: all ones, cut below */
        g |= 0x100 - (g >> 8);
        to[k] = (rb & 0xff00ff) | (g & 0xff) << 8;
    }
}

/* The colours alone: the top byte may be anything. */
static void copy(uint32_t *to, const uint32_t *from, int32_t n) {
    for (int32_t k = 0; k < n; k++) to[k] = from[k] & 0xffffff;
}

static struct along along_x(const struct ws_surface *f) {
    const struct ws_content *c = &f->cur;
    return along(c->src.x, c->src.w ? c->src.w : (int64_t)c->buffer->w * WIN_FX, f->at.x1 - f->at.x0);
}
static struct along along_y(const struct ws_surface *f) {
    const struct ws_content *c = &f->cur;
    return along(c->src.y, c->src.w ? c->src.h : (int64_t)c->buffer->h * WIN_FX, f->at.y1 - f->at.y0);
}

/* b: inside l->b. */
static void content(const struct layer *l, const struct ws_screen *to, struct ws_box b) {
    const struct ws_surface *f = l->f;
    const struct ws_buffer *p = f->cur.buffer;
    int opaque = l->hides || p->format == WIN_XRGB8888;
    if (opaque && l->plain) {                   /* most of what there is to draw: straight there */
        for (int32_t y = b.y0; y < b.y1; y++) {
            const uint8_t *row = p->at + (uint64_t)(uint32_t)(y + l->dy) * p->stride;
            copy(to->px + (int64_t)y * to->stride + b.x0, (const uint32_t *)(const void *)row + (b.x0 + l->dx), b.x1 - b.x0);
        }
        return;
    }
    if (!l->plain) b = box_and(b, scene_picture(f));
    if (box_empty(b)) return;
    struct along ax = along_x(f), ay = along_y(f);
    for (int32_t y = b.y0; y < b.y1; y++) {
        uint64_t sy = (uint64_t)((ay.num + (y - f->at.y0) * ay.step) / ay.den);
        const uint32_t *row = (const uint32_t *)(const void *)(p->at + sy * p->stride);
        uint32_t *out = to->px + (int64_t)y * to->stride;
        uint32_t own[PIECE];
        for (int32_t x = b.x0, n; x < b.x1; x += n) {
            n = b.x1 - x < PIECE ? b.x1 - x : PIECE;
            fetch(own, row, ax, x - f->at.x0, n);
            if (opaque) copy(out + x, own, n);
            else blend(out + x, own, n);
        }
    }
}

/* ---- the pixels of a row that nothing hides yet ---- */
/* The pixels from a to b that are in word w; some are. */
static uint64_t bits(int w, int32_t a, int32_t b) {
    int64_t lo = (int64_t)a - w * 64, hi = (int64_t)b - w * 64;
    return (lo <= 0 ? ~0ull : ~0ull << lo) & (hi >= 64 ? ~0ull : ~(~0ull << hi));
}
/* The next stretch of open pixels in [*a, b): 1, with it in *a and *e, or 0. */
static int stretch(const uint64_t *open, int32_t *a, int32_t b, int32_t *e) {
    int32_t x = *a;
    uint64_t v;
    while (x < b && !(v = open[x / 64] >> x % 64)) x = (x / 64 + 1) * 64;
    if (x >= b || (x += __builtin_ctzll(v)) >= b) return 0;
    *a = x;
    while (x < b && !(v = ~(open[x / 64] >> x % 64) & ~0ull >> x % 64)) x = (x / 64 + 1) * 64;
    if (x < b) x += __builtin_ctzll(v);
    *e = x < b ? x : b;
    return 1;
}

/* ---- one band ---- */
/* From the first to the last open pixel of [a, b): l isn't hidden there, or not
 * wholly, and what it covers besides is drawn over later. */
static int seen(struct piece *p, const uint64_t *open, const struct layer *l, int32_t a, int32_t b) {
    int32_t x = a, e;
    if (!stretch(open, &x, b, &e)) return 0;
    for (a = x; stretch(open, &x, b, &e); x = e) {}
    *p = (struct piece){ a, e, l };
    return 1;
}

/* Draws rows b.y0 to where they stop looking alike, and says where that is. */
static int32_t band(const struct ws_scene *s, const struct ws_screen *to, const struct layers *l, struct ws_box b) {
    uint64_t open[WORDS];
    /* A see-through layer has two at most. A box that hides something ends as many
     * open stretches as it has pieces, and leaves two at most. */
    struct piece p[2 * WS_LOOK + 1];
    int32_t y = b.y0, end = b.y1, x, e;
    int32_t left = b.x1 - b.x0;                 /* open pixels */
    int n = 0;
    for (int w = 0; w * 64 < left; w++) open[w] = bits(w, 0, left);
    for (const struct layer *k = l->at; k < l->at + l->n; k++) {
        if (k->b.y0 > y && k->b.y0 < end) end = k->b.y0;
        if (k->b.y1 > y && k->b.y1 < end) end = k->b.y1;
    }
    for (const struct layer *k = l->at; k < l->at + l->n && left; k++) {
        if (y < k->b.y0 || y >= k->b.y1) continue;
        int32_t x0 = k->b.x0 - b.x0, x1 = k->b.x1 - b.x0;       /* look_at has cut it to the box */
        if (!k->hides) {
            if (y < k->top || y >= k->end) n += seen(&p[n], open, k, x0, x1);
            else {
                int32_t c0 = k->cut0 - b.x0, c1 = k->cut1 - b.x0;
                n += seen(&p[n], open, k, x0, c0 < x1 ? c0 : x1);
                n += seen(&p[n], open, k, c1 > x0 ? c1 : x0, x1);
            }
            continue;
        }
        for (x = x0; stretch(open, &x, x1, &e); x = e) {
            p[n++] = (struct piece){ x, e, k };
            left -= e - x;
        }
        for (int w = x0 / 64; w * 64 < x1; w++) open[w] &= ~bits(w, x0, x1);
    }
    for (x = 0; stretch(open, &x, b.x1 - b.x0, &e); x = e) p[n++] = (struct piece){ x, e, 0 };
    while (n--) {
        const struct layer *k = p[n].l;
        struct ws_box part = { b.x0 + p[n].x0, y, b.x0 + p[n].x1, end };
        if (!k) {
            for (; part.y0 < end; part.y0++) {
                uint32_t *row = to->px + (int64_t)part.y0 * to->stride;
                for (x = part.x0; x < part.x1; x++) row[x] = 0;
            }
            continue;
        }
        if (s->frame.draw) s->frame.draw(s->frame.u, k->f, 0, to, part);
        content(k, to, part);
        if (s->frame.draw) s->frame.draw(s->frame.u, k->f, 1, to, part);
    }
    return end;
}

static int64_t area(struct ws_box b) { return box_empty(b) ? 0 : (int64_t)(b.x1 - b.x0) * (b.y1 - b.y0); }
static void look_at(const struct ws_scene *s, struct ws_box b, struct layers *l) {
    struct ws_box hide[WS_OPAQUE_MAX];
    l->n = 0;
    for (const struct ws_surface *f = s->top; f; f = f->below) {
        if (box_empty(box_and(b, f->whole)) || scene_left_out(f)) continue;
        struct ws_box all = box_and(b, s->frame.draw ? f->whole : scene_picture(f)), most = { 0 };
        if (box_empty(all)) continue;
        int n = scene_opaque(s, f, hide);
        struct layer k = { .f = f };
        if (!box_empty(scene_picture(f))) {
            struct along ax = along_x(f), ay = along_y(f);
            k.plain = ax.step == ax.den && ay.step == ay.den;
            k.dx = (int32_t)(ax.num / ax.den) - f->at.x0;
            k.dy = (int32_t)(ay.num / ay.den) - f->at.y0;
        }
        for (int i = 0; i < n; i++) {
            hide[i] = box_and(hide[i], all);
            if (box_empty(hide[i])) continue;
            if (area(hide[i]) > area(most)) most = hide[i];
            k.b = hide[i];
            k.hides = 1;
            if (l->n == WS_LOOK) return;        /* only without scene_choose */
            l->at[l->n++] = k;
        }
        if (area(most) == area(all)) continue;
        if (l->n == WS_LOOK) return;
        k.b = all;
        k.hides = 0;
        k.plain = k.plain && area(box_and(all, scene_picture(f))) == area(all);
        k.cut0 = most.x0, k.cut1 = most.x1, k.top = most.y0, k.end = most.y1;
        l->at[l->n++] = k;
    }
}

void compose_box(const struct ws_scene *s, const struct ws_screen *to, struct ws_box b) {
    for (int32_t x = b.x0; x < b.x1; x += WIDE) {
        struct ws_box part = box_and(b, (struct ws_box){ x, b.y0, x + WIDE, b.y1 });
        struct layers l;
        look_at(s, part, &l);
        while (part.y0 < part.y1) part.y0 = band(s, to, &l, part);
    }
    if (s->cursor.draw) s->cursor.draw(s->cursor.u, 0, 1, to, b);
}
