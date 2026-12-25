/* Many windows (G9.3): what is drawn again after a change gives the same
 * picture as drawing everything, over random scenes; that picture is what a
 * slow and simple look at each pixel gives; the damage boxes; the windows'
 * order and places as programs ask for them; input areas. Our own code. */
#include <math.h>
#include "ws_prog.h"

static uint32_t seed = 9393;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return n ? seed % n : 0;
}
static int32_t from_to(int32_t a, int32_t b) { return a + (int32_t)any((uint32_t)(b - a + 1)); }

/* ---- the damage boxes ---- */
static int64_t area(struct ws_box b) { return (int64_t)(b.x1 - b.x0) * (b.y1 - b.y0); }
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
static int64_t more(struct ws_box a, struct ws_box b) {     /* what one box around both draws beyond them */
    struct ws_box c = { MIN(a.x0, b.x0), MIN(a.y0, b.y0), MAX(a.x1, b.x1), MAX(a.y1, b.y1) };
    return area(c) - area(a) - area(b);
}
static void test_damage(void) {
    struct ws_damage d = { .n = 0 };
    damage_add(&d, (struct ws_box){ 5, 5, 5, 9 });
    damage_add(&d, (struct ws_box){ 5, 9, 8, 9 });
    CHECK(d.n == 0);
    damage_add(&d, (struct ws_box){ 10, 20, 30, 40 });
    damage_add(&d, (struct ws_box){ 100, 20, 130, 40 });
    CHECK(d.n == 2);                                    /* far from each other: two */
    damage_add(&d, (struct ws_box){ 12, 22, 20, 30 });
    CHECK(d.n == 2);                                    /* inside one */
    damage_add(&d, (struct ws_box){ 30, 20, 100, 40 });
    CHECK(d.n == 1 && d.box[0].x0 == 10 && d.box[0].x1 == 130 && d.box[0].y0 == 20 && d.box[0].y1 == 40);   /* between them */
    damage_add(&d, (struct ws_box){ 0, 0, 200, 200 });
    CHECK(d.n == 1 && area(d.box[0]) == 40000);         /* around it */
    /* The largest there is doesn't wrap. */
    d.n = 0;
    damage_add(&d, (struct ws_box){ 0, 0, 1 << 26, 1 << 26 });
    damage_add(&d, (struct ws_box){ 1 << 26, 1 << 26, 1 << 27, 1 << 27 });
    CHECK(d.n == 2);
    /* Random ones, against every pair: all of what was added is in it, no two could be
     * one for free, and a full list grows by no more than the best pair. */
    int wrong = 0, full = 0;
    for (int i = 0; i < 3000 && !wrong; i++) {
        static uint8_t in[64][64];
        memset(in, 0, sizeof in);
        d.n = 0;
        for (int k = 0; k < 40; k++) {
            int32_t big = any(8) ? 6 : 40;
            struct ws_box b = { from_to(0, 63), from_to(0, 63), from_to(1, big), from_to(1, big) };
            b.x1 = MIN(64, b.x0 + b.x1);
            b.y1 = MIN(64, b.y0 + b.y1);
            int64_t was = area(b), least = INT64_MAX;
            int free_pair = 0, n = d.n;
            struct ws_box all[WS_DAMAGE_MAX + 1];
            for (int m = 0; m < n; m++) all[m] = d.box[m], was += area(all[m]);
            all[n] = b;
            for (int m = 0; m <= n; m++)
                for (int o = 0; o < m; o++) {
                    int64_t g = more(all[m], all[o]);
                    least = MIN(least, g);
                    free_pair |= g <= 0;
                }
            for (int32_t y = b.y0; y < b.y1; y++) memset(&in[y][b.x0], 1, (size_t)(b.x1 - b.x0));
            damage_add(&d, b);
            int64_t is = 0;
            for (int m = 0; m < d.n; m++) {
                is += area(d.box[m]);
                for (int o = 0; o < m; o++) wrong |= more(d.box[m], d.box[o]) <= 0;
            }
            int must = n == WS_DAMAGE_MAX && !free_pair;
            full += must;
            wrong |= d.n > WS_DAMAGE_MAX || is > was + (must ? least : 0) || (!free_pair && !must && d.n != n + 1);
            for (int32_t y = 0; y < 64; y++)
                for (int32_t x = 0; x < 64; x++) {
                    int has = 0;
                    for (int m = 0; m < d.n; m++)
                        has |= x >= d.box[m].x0 && x < d.box[m].x1 && y >= d.box[m].y0 && y < d.box[m].y1;
                    wrong |= in[y][x] && !has;
                }
        }
    }
    CHECK(!wrong && full > 1000);
}

/* ---- random scenes ---- */
#define SW 96
#define SH 64
#define WINDOWS 18
#define PROGRAMS 3
#define PIC 40                                          /* a buffer's longest side */
static struct ws_scene sc;
static struct ws_client *prog[PROGRAMS];
static struct ws_surface win[WINDOWS];
static struct pace_surface own[WINDOWS];
static struct ws_buffer buf[WINDOWS][2];
static uint32_t mem[WINDOWS][2][PIC * PIC];
static struct win_rect list[WINDOWS][3][WIN_MAX_RECTS];
static int here[WINDOWS];

/* ---- a slow and simple look, that takes nothing from the code it checks ----
 * It follows what is told: the windows from the top down, and where they are. */
#define MOST 1024
struct seen {
    const struct ws_surface *f;
    int placed;
    int32_t x, y;
    struct ws_box at, whole;                            /* look_again: where it is now, and whether it is drawn */
    int out;
};
static struct seen pile[MOST];
static int npile;
static int find(const struct ws_surface *f) {
    int i = 0;
    while (i < npile && pile[i].f != f) i++;
    return i;
}
static struct seen pull(int i) {
    struct seen v = pile[i];
    memmove(&pile[i], &pile[i + 1], (size_t)(--npile - i) * sizeof v);
    return v;
}
static void push(int i, struct seen v) {
    CHECK(npile < MOST);
    memmove(&pile[i + 1], &pile[i], (size_t)(npile++ - i) * sizeof v);
    pile[i] = v;
}
static int32_t rounded(double units) { return (int32_t)floor(units * sc.scale / 65536.0 + 0.5); }
static double long_side(const struct ws_content *c, int high) {       /* what it shows of the buffer, in 1/256 pixels */
    if (c->src.w) return high ? c->src.h : c->src.w;
    return 256.0 * (high ? c->buffer->h : c->buffer->w);
}
static void size_of(const struct ws_content *c, int32_t *w, int32_t *h) {
    *w = *h = 0;
    if (!c->buffer) return;
    *w = rounded(c->dst_w ? c->dst_w : floor(long_side(c, 0) * 256 / c->scale));
    *h = rounded(c->dst_w ? c->dst_h : floor(long_side(c, 1) * 256 / c->scale));
}

static void tell(enum ws_change_kind k, struct ws_surface *f, uint16_t op, const struct win_record *r, struct ws_surface *o) {
    int i = find(f);
    if (k == WS_NEW) push(0, (struct seen){ .f = f, .placed = f->placed, .x = f->px, .y = f->py });
    if (k == WS_GONE_SURFACE) pull(i);
    if (k == WS_COMMIT && f->placed && !pile[i].placed)      /* the test itself says where */
        pile[i].placed = 1, pile[i].x = f->px, pile[i].y = f->py;
    if (k == WS_COMMIT && !pile[i].placed) {
        int32_t w, h;
        size_of(&f->cur, &w, &h);
        if (w && h) pile[i].placed = 1, pile[i].x = w < sc.w ? (sc.w - w) / 2 : 0, pile[i].y = h < sc.h ? (sc.h - h) / 2 : 0;
    }
    if (op == WIN_WINDOW_PLACE && (r->f.window_place.what & WIN_PLACE_POS))
        pile[i].placed = 1, pile[i].x = rounded(r->f.window_place.r.x), pile[i].y = rounded(r->f.window_place.r.y);
    if (op == WIN_WINDOW_ORDER && o != f) {
        struct seen v = pull(i);
        int below = r->f.window_order.below != 0;
        push(o ? find(o) + below : below ? npile : 0, v);
    }
    scene_change(&sc, &(struct ws_change){ .kind = k, .op = op, .c = f->client, .s = f, .rec = r, .other = o });
}

/* The buffer's pixel that pixel (x, y) of the screen shows, or -1. */
static int64_t shown_px(const struct seen *v, int32_t x, int32_t y) {
    const struct ws_content *c = &v->f->cur;
    const struct ws_buffer *p = c->buffer;
    if (x < v->at.x0 || x >= v->at.x1 || y < v->at.y0 || y >= v->at.y1 || p->format == WIN_A8) return -1;
    double bx = (c->src.x + (x - v->at.x0 + 0.5) * long_side(c, 0) / (v->at.x1 - v->at.x0)) / 256;
    double by = (c->src.y + (y - v->at.y0 + 0.5) * long_side(c, 1) / (v->at.y1 - v->at.y0)) / 256;
    return bx < p->w && by < p->h ? (int64_t)by * (p->stride / 4) + (int64_t)bx : -1;
}
/* Whether nothing is seen through it there, because of its i-th opaque box. */
static int hides(const struct seen *v, int i, int32_t x, int32_t y) {
    const struct ws_edges *m = &v->f->margin;
    const struct ws_rects *o = &v->f->cur.opaque;
    int64_t k = sc.scale;
    int32_t c = (int32_t)(WS_CORNER * k / 256);
    if (shown_px(v, x, y) < 0) return 0;
    if ((m->left || m->top || m->right || m->bottom) &&
        (x < v->at.x0 + c || y < v->at.y0 + c || x >= v->at.x1 - c || y >= v->at.y1 - c)) return 0;
    if (v->f->cur.buffer->format == WIN_XRGB8888 || o->all) return i == 0;
    if ((uint32_t)i >= o->n) return 0;
    const struct win_rect *r = &o->r[i];
    int64_t ux = (int64_t)(x - v->at.x0) * 65536, uy = (int64_t)(y - v->at.y0) * 65536;
    return ux >= r->x * k && ux + 65536 <= (r->x + (int64_t)r->w) * k && uy >= r->y * k && uy + 65536 <= (r->y + (int64_t)r->h) * k;
}
static int opaque_at(const struct seen *v, int32_t x, int32_t y) {
    int any_box = 0;
    for (int i = 0; i < WS_OPAQUE_MAX; i++) any_box |= hides(v, i, x, y);
    return any_box;
}

/* What it costs, pixel by pixel. */
static void needs(const struct seen *v, int *boxes, int64_t *through) {
    int64_t on = 0, most = 0;
    *boxes = 0;
    *through = 0;
    for (int32_t y = MAX(v->whole.y0, 0); y < MIN(v->whole.y1, sc.h); y++)
        for (int32_t x = MAX(v->whole.x0, 0); x < MIN(v->whole.x1, sc.w); x++) on += sc.frame.draw || shown_px(v, x, y) >= 0;
    if (!on) return;
    for (int i = 0; i < WS_OPAQUE_MAX; i++) {
        int64_t n = 0, any_px = 0;
        for (int32_t y = v->at.y0; y < v->at.y1; y++)
            for (int32_t x = v->at.x0; x < v->at.x1; x++)
                if (hides(v, i, x, y)) any_px = 1, n += x >= 0 && y >= 0 && x < sc.w && y < sc.h;
        *boxes += any_px != 0;
        most = MAX(most, n);
    }
    const struct ws_content *c = &v->f->cur;
    *boxes += on > most;
    *through = (on - most) * (c->scale != sc.scale || c->src.w || c->dst_w ? 2 : 1);
}
/* Where every window is, and which are drawn: first every program's topmost, from
 * the top down as long as there is area; then all others that are in their program's
 * share. */
static void look_again(void) {
    static int boxes[MOST];
    static int64_t through[MOST];
    int32_t pid[WS_MAX_CLIENTS], w, h;
    int n = 0, first[WS_MAX_CLIENTS], whose[MOST], room = WS_LOOK;
    int64_t screen = (int64_t)sc.w * sc.h, area_left = WS_THROUGH * screen;
    for (int i = 0; i < npile; i++) {
        struct seen *v = &pile[i];
        const struct ws_edges *m = &v->f->margin;
        int k = 0;
        size_of(&v->f->cur, &w, &h);
        v->at = v->whole = (struct ws_box){ 0 };
        v->out = 0;
        if (w && h && !v->f->hidden) {
            v->at = (struct ws_box){ v->x, v->y, v->x + w, v->y + h };
            v->whole = (struct ws_box){ v->x - m->left, v->y - m->top, v->x + w + m->right, v->y + h + m->bottom };
        }
        boxes[i] = 0;
        whose[i] = -1;
        if (w && h && !v->f->hidden) needs(v, &boxes[i], &through[i]);
        if (!boxes[i]) continue;
        while (k < n && pid[k] != v->f->client->pid) k++;
        whose[i] = k;
        if (k < n) continue;
        pid[n] = v->f->client->pid;
        first[n++] = i;
        if ((v->out = through[i] > area_left)) continue;
        room -= boxes[i];
        area_left -= through[i];
    }
    int64_t share[2] = { 0 }, most[2] = { WS_LOOK_ONE, area_left }, left[2] = { room, area_left };
    int64_t all[WS_MAX_CLIENTS][2] = { { 0 } }, used[WS_MAX_CLIENTS][2] = { { 0 } };
    for (int i = 0; i < npile; i++)
        if (whose[i] >= 0 && first[whose[i]] != i) all[whose[i]][0] += boxes[i], all[whose[i]][1] += through[i];
    for (int q = 0; q < 2; q++)                         /* the largest with which all have room */
        for (int64_t bit = 1 << 30; bit; bit /= 2) {
            int64_t sum = 0, try = share[q] + bit;
            for (int k = 0; k < n; k++) sum += MIN(all[k][q], try);
            if (try <= most[q] && sum <= left[q]) share[q] = try;
        }
    for (int i = 0; i < npile; i++) {
        int k = whose[i];
        if (k < 0 || first[k] == i) continue;
        used[k][0] += boxes[i];
        used[k][1] += through[i];
        pile[i].out = used[k][0] > share[0] || (through[i] && used[k][1] > share[1]);
    }
}

/* A drawn frame such as G9.6 may have: grey around the content that lets
 * something through, a line on top of the content, and corners put back. */
static uint32_t kept[SW * SH];
static int rounds(const struct ws_surface *f, struct ws_box at, int32_t x, int32_t y) {
    int32_t c = (int32_t)(8 * sc.scale / 256);
    return f->margin.top && (x < at.x0 + c || x >= at.x1 - c) && (y < at.y0 + c || y >= at.y1 - c);
}
/* What it makes of pixel c, with `below` under the window. */
static uint32_t framed_pixel(const struct ws_surface *f, struct ws_box at, int32_t x, int32_t y, uint32_t c, uint32_t below) {
    if (x < at.x0 || x >= at.x1 || y < at.y0 || y >= at.y1) return (c >> 1 & 0x7f7f7f) + 0x202020;
    return rounds(f, at, x, y) ? below : f->margin.top && y == at.y0 ? 0x99aabb : c;
}
static void framed(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b) {
    (void)u;
    for (int32_t y = b.y0; y < b.y1; y++)
        for (int32_t x = b.x0; x < b.x1; x++) {
            uint32_t *p = &to->px[y * to->stride + x];
            if (!over) kept[y * SW + x] = *p;
            else *p = framed_pixel(f, f->at, x, y, *p, kept[y * SW + x]);
        }
}

/* Pixel (x, y) by itself, after look_again: the layers over it from the top down to the
 * first opaque one, then put over each other from below. */
static uint32_t slow_pixel(int32_t x, int32_t y) {
    int n = 0;
    for (; n < npile; n++)
        if (!pile[n].out && opaque_at(&pile[n], x, y)) break;
    uint32_t c = 0;
    for (n = MIN(n, npile - 1); n >= 0; n--) {
        const struct seen *v = &pile[n];
        const struct ws_buffer *p = v->f->cur.buffer;
        if (v->out || x < v->whole.x0 || x >= v->whole.x1 || y < v->whole.y0 || y >= v->whole.y1) continue;
        int64_t i = shown_px(v, x, y);
        uint32_t below = c;
        if (i >= 0) {
            uint32_t q = ((const uint32_t *)(const void *)p->at)[i], a = 255 - (q >> 24);
            if (p->format == WIN_XRGB8888 || opaque_at(v, x, y)) c = q & 0xffffff;
            else {
                c = 0;
                for (int k = 0; k < 24; k += 8) {
                    uint32_t t = (q >> k & 255) + (2 * (below >> k & 255) * a + 255) / 510;
                    c |= MIN(t, 255u) << k;
                }
            }
        }
        if (sc.frame.draw == framed) c = framed_pixel(v->f, v->at, x, y, c, below);
    }
    return c;
}
/* All of the screen is as it should be. */
static int as_slow(const uint32_t *px) {
    int wrong = 0;
    look_again();
    for (int i = 0; i < npile; i++) wrong |= pile[i].out != scene_left_out(pile[i].f);
    for (int32_t y = 0; y < sc.h && !wrong; y++)
        for (int32_t x = 0; x < sc.w; x++)
            if (slow_pixel(x, y) != px[y * sc.w + x]) {
                if (!wrong) fprintf(stderr, "at %d,%d: %06x want %06x\n", x, y, px[y * sc.w + x], slow_pixel(x, y));
                wrong = 1;
            }
    return !wrong;
}

static void change_pixels(struct ws_buffer *p, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    uint32_t c = any(1u << 24), a = any(4) ? 255 : any(256);
    if (p->format == WIN_ARGB8888) {                    /* premultiplied, or now and then wrong */
        uint32_t wrong = any(20) == 0;
        a = any(256);
        for (int k = 0; k < 24 && !wrong; k += 8) c = (c & ~(255u << k)) | ((c >> k & 255) * a / 255) << k;
    }
    c = (c & 0xffffff) | a << 24;
    for (uint32_t y = y0; y < y1; y++)
        for (uint32_t x = x0; x < x1; x++) ((uint32_t *)(uintptr_t)p->at)[y * p->stride / 4 + x] = c + ((x + y) & 1);
}

/* New content for window i: another size or layout, or the same and only a part
 * of it different, as a program says it. */
static void new_content(int i, int all_new) {
    struct ws_surface *f = &win[i];
    struct ws_content *c = &f->cur;
    int other = c->buffer == &buf[i][0];
    struct ws_buffer *p = &buf[i][other];
    const struct ws_buffer *was = c->buffer;
    static struct win_rect d[WIN_MAX_RECTS];
    c->what = WS_HAS_BUFFER;
    c->damage = (struct ws_rects){ .r = d };
    if (all_new || !was) {
        *p = (struct ws_buffer){ .w = 1 + any(PIC), .h = 1 + any(PIC), .format = any(3) ? any(2) ? WIN_XRGB8888 : WIN_ARGB8888 : WIN_ARGB8888,
                                 .at = (const uint8_t *)mem[i][other] };
        if (any(30) == 0) p->format = WIN_A8;
        p->stride = 4 * (p->w + any((uint32_t)PIC - p->w + 1));
        for (uint32_t k = 0; k < PIC * PIC; k++) mem[i][other][k] = 0xffff0000 | k;     /* what is beside it is never seen */
        for (uint32_t y = 0; y < p->h; y += 8)
            for (uint32_t x = 0; x < p->w; x += 8) change_pixels(p, x, y, MIN(x + 8, p->w), MIN(y + 8, p->h));
        c->scale = any(3) ? sc.scale : 128u << any(4);
        c->src = (struct win_rect){ 0, 0, 0, 0 };
        c->dst_w = c->dst_h = 0;
        if (any(5) == 0) c->src = (struct win_rect){ from_to(0, 30 * 256), from_to(0, 30 * 256), from_to(1, 40 * 256), from_to(1, 40 * 256) };
        if (any(5) == 0) c->dst_w = from_to(1, 60 * 256), c->dst_h = from_to(1, 60 * 256);
        c->damage.all = (int)any(2);                    /* a new buffer without any says the same */
    } else {
        /* The other buffer with the same layout, or the same one again. */
        if (any(3) == 0) p = &buf[i][!other], c->what = any(2) ? WS_HAS_BUFFER : 0;
        else {
            *p = *was;
            p->at = (const uint8_t *)mem[i][other];
            memcpy(mem[i][other], mem[i][!other], sizeof mem[i][other]);
        }
        /* DAMAGE is in units of the window: the buffer's pixels, less src, at the size
         * it has there. */
        double part[2], in[2] = { long_side(c, 0), long_side(c, 1) };
        for (int q = 0; q < 2; q++) part[q] = (c->dst_w ? q ? c->dst_h : c->dst_w : floor(in[q] * 256 / c->scale)) / in[q];
        for (uint32_t n = any(4); n--;) {
            uint32_t x0 = any(p->w), y0 = any(p->h), x1 = x0 + 1 + any(p->w - x0), y1 = y0 + 1 + any(p->h - y0);
            if (p->format != WIN_A8) change_pixels(p, x0, y0, x1, y1);
            int32_t ux = (int32_t)floor((x0 * 256.0 - c->src.x) * part[0]), uy = (int32_t)floor((y0 * 256.0 - c->src.y) * part[1]);
            d[c->damage.n++] = (struct win_rect){ ux, uy, (int32_t)ceil((x1 * 256.0 - c->src.x) * part[0]) - ux,
                                                  (int32_t)ceil((y1 * 256.0 - c->src.y) * part[1]) - uy };
        }
        if (!c->damage.n && !c->damage.all && c->what && any(2)) c->what = 0;
    }
    c->buffer = p;
    if (any(6) == 0) {
        c->what |= WS_HAS_OPAQUE;
        c->opaque = (struct ws_rects){ .r = list[i][0], .n = any(4) ? any(5) : any(WIN_MAX_RECTS + 1), .all = 0 };
        for (uint32_t k = 0; k < c->opaque.n; k++)
            list[i][0][k] = (struct win_rect){ from_to(-5 * 256, 60 * 256), from_to(-5 * 256, 60 * 256), from_to(1, 50 * 256), from_to(1, 50 * 256) };
        if (any(8) == 0) c->opaque = (struct ws_rects){ .all = 1 };
    }
    tell(WS_COMMIT, f, WIN_COMMIT, 0, 0);
}

static uint32_t screen[SW * SH], whole[SW * SH], piece[SW * SH];
#define ON(p) (struct ws_screen){ p, SW, SH, SW, 0, "" }
#define ALL (struct ws_box){ 0, 0, SW, SH }

static void scene_up(uint32_t scale) {
    sc = (struct ws_scene){ 0 };
    memset(here, 0, sizeof here);
    memset(win, 0, sizeof win);
    memset(own, 0, sizeof own);
    npile = 0;
    scene_resize(&sc, SW, SH, scale);
}
static void appear(int i, int k) {
    win[i] = (struct ws_surface){ .role = WIN_ROLE_WINDOW, .client = prog[k], .cur.input.all = 1, .pace_own = &own[i] };
    own[i] = (struct pace_surface){ 0 };
    here[i] = 1;
    tell(WS_NEW, &win[i], WIN_SURFACE_CREATE, 0, 0);
}
static struct win_record order(int below) { return (struct win_record){ .f.window_order.below = (uint32_t)below }; }
static struct win_record place(int32_t x, int32_t y) {
    return (struct win_record){ .f.window_place = { .what = WIN_PLACE_POS, .r = { x, y, 0, 0 } } };
}

static int linked(void) {
    const struct ws_surface *b = 0;
    int n = 0;
    for (const struct ws_surface *f = sc.top; f; b = f, f = f->below, n++)
        if (f->above != b || n > WINDOWS) return 0;
    for (int i = 0; i < WINDOWS; i++) n -= here[i];
    return sc.bottom == b && !n;
}

static void test_scenes(int steps) {
    int wrong = 0, small = 0, seen = 0, slow = 0;
    for (int run = 0; run < 100 && !wrong; run++) {
        scene_up((const uint32_t[]){ 256, 256, 128, 320, 512 }[run % 5]);
        if (run % 4 == 3) sc.frame.draw = framed;
        for (int step = 0; step < steps / 100 && !wrong; step++) {
            for (uint32_t n = 1 + any(3); n--;) {
                int i = (int)any(WINDOWS), k = (int)any(WINDOWS);
                struct ws_surface *f = &win[i];
                if (!here[i]) {
                    appear(i, (int)any(any(2) ? PROGRAMS : 1));
                    new_content(i, 1);
                    continue;
                }
                switch (any(12)) {
                case 0: case 1: case 2: case 3: new_content(i, 0); break;
                case 4: if (any(3) == 0) new_content(i, 1); break;
                case 5: case 6: {
                    struct win_record r = place(from_to(-30 * 256, 120 * 256), from_to(-30 * 256, 80 * 256));
                    tell(WS_ASK, f, WIN_WINDOW_PLACE, &r, 0);
                    break;
                }
                case 7: case 8: {
                    struct win_record r = order((int)any(2));
                    tell(WS_ASK, f, WIN_WINDOW_ORDER, &r, here[k] && any(2) ? &win[k] : 0);
                    break;
                }
                case 9:
                    f->hidden = any(4) == 0;
                    scene_update(&sc, f);
                    break;
                case 10:
                    f->margin = any(3) ? (struct ws_edges){ from_to(0, 5), from_to(1, 9), from_to(0, 5), from_to(0, 5) } : (struct ws_edges){ 0 };
                    scene_update(&sc, f);
                    break;
                default:
                    if (any(5) == 0) {
                        tell(WS_GONE_SURFACE, f, WIN_SURFACE_DESTROY, 0, 0);
                        here[i] = 0;
                    } else if (any(6) == 0) {           /* its buffer was destroyed */
                        f->cur.buffer = 0;
                        f->cur.damage = (struct ws_rects){ .all = 1 };
                        tell(WS_COMMIT, f, WIN_BUFFER_DESTROY, 0, 0);
                    }
                }
            }
            /* What is drawn again, into the screen and beside it: nothing else is
             * touched, and the screen is as if all of it had been drawn. */
            struct ws_screen s = ON(screen), a = ON(whole), p = ON(piece);
            int64_t much = 0;
            scene_choose(&sc);
            for (int i = 0; i < SW * SH; i++) piece[i] = FAKE_POISON;
            memset(whole, 0x55, sizeof whole);
            compose_box(&sc, &a, ALL);
            for (int i = 0; i < sc.damage.n; i++) {
                compose_box(&sc, &s, sc.damage.box[i]);
                compose_box(&sc, &p, sc.damage.box[i]);
                much += area(sc.damage.box[i]);
            }
            for (int32_t y = 0; y < SH; y++)
                for (int32_t x = 0; x < SW; x++) {
                    int in = 0, i = y * SW + x;
                    for (int k = 0; k < sc.damage.n; k++) {
                        const struct ws_box *b = &sc.damage.box[k];
                        in |= x >= b->x0 && x < b->x1 && y >= b->y0 && y < b->y1;
                    }
                    if (piece[i] != (in ? whole[i] : FAKE_POISON) || screen[i] != whole[i]) {
                        if (!wrong) fprintf(stderr, "run %d step %d at %d,%d: %08x %08x want %08x\n", run, step, x, y, piece[i], screen[i], whole[i]);
                        wrong = 1;
                    }
                }
            if (!linked()) wrong = 1;
            small += much && much < SW * SH / 2;
            /* And as a simple look at each pixel has it. */
            if (step % 8 == 0) {
                slow++;
                if (!wrong && !as_slow(whole)) {
                    fprintf(stderr, "run %d step %d\n", run, step);
                    wrong = 1;
                }
            }
            for (int i = 0; i < SW * SH; i++)
                if (whole[i]) {
                    seen++;
                    break;
                }
            sc.damage.n = 0;
        }
    }
    CHECK(!wrong);
    CHECK(seen > steps * 9 / 10 && small > steps / 4);
    printf("scenes: %d, %d of them redrawn in part, %d checked pixel by pixel\n", steps, small, slow);
}

/* ---- hidden parts, many layers, much side by side ---- */
static int asks;
static void counts(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b) {
    (void)to;
    if (!over && f == u) asks += (int)area(b);
}
/* Window i: w x h of one colour at x, y; alpha 255: XRGB. */
static void plain(int i, int k, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t argb) {
    static uint32_t one[WINDOWS][SW * SH];
    CHECK(i < WINDOWS && w * h <= SW * SH);
    struct ws_surface *f = &win[i];
    appear(i, k);
    for (uint32_t n = 0; n < w * h; n++) one[i][n] = argb;
    buf[i][0] = (struct ws_buffer){ .w = w, .h = h, .stride = w * 4, .format = argb >> 24 == 255 ? WIN_XRGB8888 : WIN_ARGB8888,
                                    .at = (const uint8_t *)one[i] };
    f->cur.buffer = &buf[i][0];
    f->cur.scale = sc.scale;
    f->placed = 1;
    f->px = x;
    f->py = y;
    tell(WS_COMMIT, f, WIN_COMMIT, 0, 0);
}
/* One thing about the layout is another, and DAMAGE tells of a corner only: still all
 * of the window is drawn. If nothing is, only the corner. */
static void test_layouts(void) {
    static struct ws_buffer was;
    static uint32_t two[2][SW * SH];
    static struct win_rect corner = { 0, 0, 256, 256 };
    for (int k = 0; k < 11; k++) {
        scene_up(256);
        plain(1, 1, 0, 0, SW, SH, 0xff101010);
        appear(0, 0);
        for (int i = 0; i < SW * SH; i++) two[0][i] = 0x80112233 + (uint32_t)i % 5, two[1][i] = 0xff223344 + (uint32_t)i % 3;
        struct ws_content *c = &win[0].cur;
        was = buf[0][0] = (struct ws_buffer){ .w = 40, .h = 30, .stride = 160, .format = WIN_ARGB8888, .at = (const uint8_t *)two[0] };
        c->buffer = &buf[0][0];
        c->scale = 256;
        c->src = (struct win_rect){ 0, 0, 30 * 256, 20 * 256 };
        c->dst_w = c->dst_h = 25 * 256;
        c->what = WS_HAS_BUFFER;
        tell(WS_COMMIT, &win[0], WIN_COMMIT, 0, 0);
        struct ws_screen s = ON(screen), a = ON(whole);
        compose_box(&sc, &s, ALL);
        sc.damage.n = 0;
        struct ws_buffer *n = &buf[0][1];
        *n = was;
        n->at = (const uint8_t *)two[1];
        if (k == 0) n->format = WIN_XRGB8888;
        if (k == 1) n->w = 39;
        if (k == 2) n->h = 29;
        if (k == 3) c->scale = 512;
        if (k == 4) c->dst_w = 50 * 256;
        if (k == 5) c->dst_h = 50 * 256;
        if (k == 6) c->src.x = 256;
        if (k == 7) c->src.y = 256;
        if (k == 8) c->src.w = 15 * 256;
        if (k == 9) c->src.h = 10 * 256;
        c->buffer = n;
        c->damage = (struct ws_rects){ .r = &corner, .n = 1 };
        tell(WS_COMMIT, &win[0], WIN_COMMIT, 0, 0);
        CHECK(k == 10 ? area(sc.damage.box[0]) == 4 : area(sc.damage.box[0]) >= 625);
        for (int i = 0; i < sc.damage.n; i++) compose_box(&sc, &s, sc.damage.box[i]);
        compose_box(&sc, &a, ALL);
        CHECK(k == 10 || !memcmp(screen, whole, sizeof whole));
    }
    /* A rectangle as large as they come. */
    struct win_rect most = { 256, 512, WIN_FX_MAX, WIN_FX_MAX };
    win[0].cur.damage.r = &most;
    sc.damage.n = 0;
    tell(WS_COMMIT, &win[0], WIN_COMMIT, 0, 0);
    CHECK(sc.damage.n == 1 && sc.damage.box[0].x0 == win[0].at.x0 && sc.damage.box[0].y0 == win[0].at.y0 + 1 &&
          sc.damage.box[0].x1 == win[0].at.x1 && sc.damage.box[0].y1 == win[0].at.y1);
}

static void test_hidden(void) {
    struct ws_screen a = ON(whole);
    scene_up(256);
    plain(0, 0, 10, 10, 40, 30, 0xff112233);
    plain(1, 1, 20, 15, 40, 40, 0xff445566);
    sc.frame = (struct ws_paint){ counts, &win[0] };
    asks = 0;
    compose_box(&sc, &a, ALL);
    CHECK(asks == 40 * 30 - 30 * 25);                   /* only where the other isn't over it */
    CHECK(whole[10 * SW + 10] == 0x112233 && whole[15 * SW + 20] == 0x445566 && whole[39 * SW + 19] == 0x112233 &&
          whole[40 * SW + 19] == 0 && whole[54 * SW + 59] == 0x445566);
    /* A change of what nobody sees isn't drawn. A part that sticks out is. */
    sc.damage.n = 0;
    plain(2, 0, 22, 20, 20, 20, 0xff000001);
    struct win_record r = order(1);
    tell(WS_ASK, &win[2], WIN_WINDOW_ORDER, &r, &win[1]);
    sc.damage.n = 0;
    win[2].cur.what = WS_HAS_BUFFER;
    tell(WS_COMMIT, &win[2], WIN_COMMIT, 0, 0);
    CHECK(sc.damage.n == 0);
    r = place(19 * 256, 20 * 256);
    tell(WS_ASK, &win[2], WIN_WINDOW_PLACE, &r, 0);
    sc.damage.n = 0;
    tell(WS_COMMIT, &win[2], WIN_COMMIT, 0, 0);
    CHECK(sc.damage.n == 1);
    /* Raising it draws all of it: which windows it passes isn't looked at. */
    r = order(0);
    sc.damage.n = 0;
    tell(WS_ASK, &win[2], WIN_WINDOW_ORDER, &r, 0);
    CHECK(sc.damage.n == 1 && sc.damage.box[0].x0 == 19 && sc.damage.box[0].x1 == 39 && sc.damage.box[0].y0 == 20 && sc.damage.box[0].y1 == 40);
    sc.damage.n = 0;
    tell(WS_ASK, &win[2], WIN_WINDOW_ORDER, &r, 0);     /* it is there already */
    tell(WS_ASK, &win[2], WIN_WINDOW_ORDER, &r, &win[2]);
    CHECK(sc.damage.n == 0 && sc.top == &win[2]);
    /* Corners of a window with a drawn frame may show what is below. */
    struct ws_box b[WS_OPAQUE_MAX];
    CHECK(scene_opaque(&sc, &win[1], b) == 1 && area(b[0]) == 1600);
    win[1].margin.top = 1;
    CHECK(scene_opaque(&sc, &win[1], b) == 0);
    win[1].margin.top = 0;
    CHECK(scene_opaque(&sc, &win[1], b) == 1);
    win[1].cur.buffer = 0;
    CHECK(scene_opaque(&sc, &win[1], b) == 0);
}

static void test_layers(void) {
    struct ws_screen a = ON(whole);
    scene_up(256);
    /* Any number over each other, all of them count: here only the area has a limit. */
    plain(0, 0, 0, 0, 20, 20, 0xff00ff00);
    plain(1, 1, 0, 0, 20, 20, 0x80000040);
    for (int i = 2; i < 14; i++) plain(i, 0, 0, 0, 20, 20, i < 6 ? 0x80400000 : 0);
    compose_box(&sc, &a, ALL);
    CHECK(whole[0] == 0x780704 && whole[SW * 20] == 0);
    CHECK(as_slow(whole));
}

/* More side by side than one go has room for. */
static void test_crowded(uint32_t each, int small) {
    enum { WIDE = 600, HIGH = 4 };
    static struct win_rect r[WINDOWS][16];
    struct ws_screen a = { whole, WIDE, HIGH, WIDE, 0, "" }, p = { piece, WIDE, HIGH, WIDE, 0, "" };
    scene_up(256);
    scene_resize(&sc, WIDE, HIGH, 256);
    int wrong = 0;
    for (int i = 0; i < WINDOWS; i++) {
        /* Each lets something through, but for so many single pixels of its own.
         * The lowest are small, and another program's, so they count. */
        if (i < small) plain(i, 2, 15 + 35 * i, 0, 3, HIGH, 0x40101010u + (uint32_t)i);
        else plain(i, i % 2, i, 0, 580, HIGH, 0x40101010u + (uint32_t)i);
        for (uint32_t k = 0; k < each; k++) r[i][k] = (struct win_rect){ ((int32_t)k * 35 + i * 2) * 256, 0, 256, HIGH * 256 };
        win[i].cur.opaque = (struct ws_rects){ .r = r[i], .n = i < small ? 0 : each };
        win[i].cur.what = WS_HAS_OPAQUE;
        tell(WS_COMMIT, &win[i], WIN_COMMIT, 0, 0);
    }
    scene_choose(&sc);
    compose_box(&sc, &a, (struct ws_box){ 0, 0, WIDE, HIGH });
    for (int32_t x = 0; x < WIDE; x += 3) compose_box(&sc, &p, (struct ws_box){ x, 0, x + 3, HIGH });
    for (int i = 0; i < WIDE * HIGH; i++) wrong |= whole[i] != piece[i];
    wrong |= !as_slow(whole);
    CHECK(!wrong);
}

/* A screen wider than what is drawn in one go. */
static void test_wide(void) {
    struct ws_screen a = { whole, 3000, 2, 3000, 0, "" };
    scene_up(256);
    scene_resize(&sc, 3000, 2, 256);
    plain(0, 0, 100, 0, 2800, 2, 0xff203040);
    plain(1, 1, 2000, 0, 100, 2, 0x80102030);
    plain(2, 1, 2048, 0, 7, 1, 0xffabcdef);
    plain(3, 0, 2040, 1, 8, 1, 0xff010203);
    scene_choose(&sc);
    compose_box(&sc, &a, (struct ws_box){ 0, 0, 3000, 2 });
    CHECK(as_slow(whole) && whole[2047] != whole[2048]);
    compose_box(&sc, &a, (struct ws_box){ 37, 0, 2999, 1 });
    CHECK(as_slow(whole));
}

/* ---- more windows than are drawn ---- */
#define MANY 700
static struct ws_surface lot[MANY];
static struct pace_surface lot_own[MANY];
static struct ws_buffer lot_buf[MANY];
static struct win_rect lot_rect[MANY][3];
static void lot_new(int i, int k, int kind, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    static uint32_t one[2][SW * SH];
    for (int q = 0; q < SW * SH; q++) one[0][q] = 0xff000000u | (uint32_t)q * 77, one[1][q] = 0x20101010u;
    lot[i] = (struct ws_surface){ .role = WIN_ROLE_WINDOW, .client = prog[k], .cur.input.all = 1, .pace_own = &lot_own[i], .placed = 1, .px = x, .py = y };
    lot_own[i] = (struct pace_surface){ 0 };
    lot_buf[i] = (struct ws_buffer){ .w = w, .h = h, .stride = SW * 4, .format = kind ? WIN_ARGB8888 : WIN_XRGB8888, .at = (const uint8_t *)one[kind != 0] };
    lot[i].cur.buffer = &lot_buf[i];
    lot[i].cur.scale = 256;
    if (kind == 2) {
        for (int q = 0; q < 3; q++) lot_rect[i][q] = (struct win_rect){ from_to(0, 30) * 256, from_to(0, 30) * 256, 2560, 2560 };
        lot[i].cur.opaque = (struct ws_rects){ .r = lot_rect[i], .n = 3 };
    }
    tell(WS_NEW, &lot[i], WIN_SURFACE_CREATE, 0, 0);
    tell(WS_COMMIT, &lot[i], WIN_COMMIT, 0, 0);
}
/* How many of program k's windows on the screen aren't drawn. */
static int left_out(int k) {
    int out = 0;
    for (const struct ws_surface *f = sc.top; f; f = f->below) out += f->client == prog[k] && scene_left_out(f);
    return out;
}
static int64_t asked_area, asked_times;
static void sums(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b) {
    (void)u, (void)f, (void)to;
    if (!over) asked_area += area(b), asked_times++;
}
static uint32_t bar(void *u, const struct ws_surface *f, int32_t x, int32_t y) { (void)u, (void)f, (void)x, (void)y; return WS_ON_BAR; }
static void test_many(void) {
    struct ws_screen s = ON(screen), a = ON(whole);
    uint32_t part;
    /* As many opaque ones as there may be: one is drawn. */
    scene_up(256);
    for (int i = 0; i < MANY; i++) lot_new(i, 0, 0, 0, 0, SW, SH);
    scene_choose(&sc);
    sc.frame.draw = sums;
    asked_area = 0;
    compose_box(&sc, &a, ALL);
    CHECK(asked_area == SW * SH);
    CHECK(left_out(0) == MANY - 1 - WS_LOOK_ONE);       /* one box each */
    /* In one piece, though it is wider than a word of bits; and a see-through one that
     * is hidden isn't asked for at all. */
    scene_up(256);
    lot_new(0, 0, 1, 10, 0, 50, SH);
    lot_new(1, 0, 0, 3, 0, 90, SH);
    sc.frame.draw = sums;
    asked_area = asked_times = 0;
    compose_box(&sc, &a, ALL);
    CHECK(asked_area == 90 * SH && asked_times == 1);
    /* What is around the largest opaque box is drawn, and not what is in it. */
    scene_up(256);
    lot_new(0, 0, 1, 0, 0, 60, 40);
    static struct win_rect two[2] = { { 0, 0, 40 * 256, 30 * 256 }, { 45 * 256, 0, 5 * 256, 5 * 256 } };
    lot[0].cur.opaque = (struct ws_rects){ .r = two, .n = 2 };
    sc.frame.draw = sums;
    asked_area = 0;
    compose_box(&sc, &a, ALL);
    CHECK(asked_area == 60 * 40 + 5 * 5);
    /* See-through ones: 8 screens' worth. */
    scene_up(256);
    for (int i = 0; i < MANY; i++) lot_new(i, i % 3, 1, i % 40, i % 30, SW, SH);
    scene_choose(&sc);
    sc.frame.draw = sums;
    asked_area = 0;
    compose_box(&sc, &a, ALL);
    CHECK(asked_area <= WS_THROUGH * SW * SH && asked_area > WS_THROUGH * SW * SH / 2);
    /* What one program does with very many leaves another's few alone, wherever they
     * are: below all of them an opaque and a see-through one. */
    for (int kind = 0; kind < 3; kind++) {
        scene_up(256);
        lot_new(0, 1, 0, 10, 10, 30, 20);
        lot_new(1, 1, 1, 50, 10, 30, 20);
        for (int i = 2; i < MANY; i++) lot_new(i, 0, kind, from_to(-20, 90), from_to(-20, 60), 30, 30);
        scene_choose(&sc);
        CHECK(left_out(0) > 0 && left_out(1) == 0);
        /* What isn't drawn isn't there for the pointer either. */
        int wrong = 0;
        for (int32_t y = 0; y < SH; y++)
            for (int32_t x = 0; x < SW; x++) {
                struct ws_surface *f = scene_at(&sc, x, y, &part);
                wrong |= f && scene_left_out(f);
            }
        CHECK(!wrong);
        /* The upper one gives room when it goes: then all of its own are looked at anew. */
        int was = left_out(0);
        sc.damage.n = 0;
        for (int i = MANY - 100; i < MANY; i++) tell(WS_GONE_SURFACE, &lot[i], 0, 0, 0);
        scene_choose(&sc);
        CHECK(left_out(0) < was);
    }
    /* The same share for all that want more, and less than that is not touched. */
    for (int kind = 0; kind < 2; kind++) {
        scene_up(256);
        for (int i = 0; i < MANY; i++) lot_new(i, i < 40 ? 2 : i % 2, i < 40 ? kind : 0, i < 40 ? i * 2 : i % 90, i < 40 ? 61 : i % 60, 3, 3);
        for (int i = 0; i < 40; i++) tell(WS_ASK, &lot[i], WIN_WINDOW_ORDER, &(struct win_record){ .f.window_order.below = 1 }, 0);
        scene_choose(&sc);
        CHECK(left_out(2) == 0 && left_out(0) == 329 - (WS_LOOK - 3 - 39) / 2 && left_out(1) == left_out(0));
        compose_box(&sc, &a, ALL);
        CHECK(as_slow(whole));
    }
    /* 300 windows side by side: the lowest is left out, also for the pointer, and
     * comes when it is raised, though it is over nobody. Then the next has no room. */
    scene_up(256);
    for (int i = 0; i < 300; i++) lot_new(i, 0, 0, i % 30 * 3, i / 30 * 3, 3, 3);
    scene_choose(&sc);
    CHECK(scene_left_out(&lot[0]) && scene_left_out(&lot[170]) && !scene_left_out(&lot[171]));
    CHECK(!scene_at(&sc, 1, 1, &part) && scene_at(&sc, 85, 28, &part) == &lot[298]);
    sc.frame.hit = bar;
    CHECK(!scene_at(&sc, 1, 1, &part) && scene_at(&sc, 85, 28, &part) == &lot[298] && part == WS_ON_BAR);     /* nor is its frame */
    sc.frame.hit = 0;
    sc.frame.draw = sums;
    asked_area = 0;
    compose_box(&sc, &s, ALL);
    CHECK(asked_area == 129 * 9);                       /* nobody is asked for the frame of those left out */
    sc.damage.n = 0;
    struct win_record up = order(0), down = order(1);
    tell(WS_ASK, &lot[0], WIN_WINDOW_ORDER, &up, 0);
    CHECK(sc.damage.n == 1);
    scene_choose(&sc);
    CHECK(!scene_left_out(&lot[0]) && scene_left_out(&lot[171]) && sc.damage.n == 2 && scene_at(&sc, 1, 1, &part) == &lot[0]);
    sc.damage.n = 0;
    tell(WS_ASK, &lot[0], WIN_WINDOW_ORDER, &down, 0);  /* it isn't left out itself, but those it passes are */
    CHECK(sc.damage.n == 1);
    scene_choose(&sc);
    CHECK(scene_left_out(&lot[0]) && !scene_left_out(&lot[171]));
    /* One that is left out stays so with another picture, until it is chosen again. */
    lot_buf[0].w = 2;
    lot[0].cur.what = WS_HAS_BUFFER;
    tell(WS_COMMIT, &lot[0], WIN_COMMIT, 0, 0);
    CHECK(scene_left_out(&lot[0]));
    lot_buf[0].w = 3;
    tell(WS_COMMIT, &lot[0], WIN_COMMIT, 0, 0);
    /* What is right under one that is left out can be seen, so it is drawn. */
    lot_new(300, 1, 0, 0, 0, 3, 3);
    tell(WS_ASK, &lot[300], WIN_WINDOW_ORDER, &down, 0);
    scene_choose(&sc);
    sc.damage.n = 0;
    lot[300].cur.what = WS_HAS_BUFFER;
    tell(WS_COMMIT, &lot[300], WIN_COMMIT, 0, 0);
    CHECK(sc.damage.n == 1 && scene_at(&sc, 1, 1, &part) == &lot[300]);
    /* See-through area: 8 screens of one program's, less what is opaque in one box
     * (the largest: the others could lie over it). An opaque window below still is
     * drawn, and always the topmost. */
    static struct win_rect big[2] = { { 0, 0, SW * 256, 48 * 256 }, { 0, 0, SW * 256, 48 * 256 } };
    for (int kind = 0; kind < 3; kind++) {
        scene_up(256);
        lot_new(0, 0, 0, 0, 0, 10, 10);
        for (int i = 1; i <= 40; i++) {
            lot_new(i, 0, 1, 0, 0, SW, SH);
            lot[i].cur.what = WS_HAS_OPAQUE;
            lot[i].cur.opaque = (struct ws_rects){ .r = big, .n = (uint32_t)kind };
            tell(WS_COMMIT, &lot[i], WIN_COMMIT, 0, 0);
        }
        scene_choose(&sc);
        CHECK(left_out(0) == (kind ? 40 - 32 : 40 - 8) && !scene_left_out(&lot[0]));
    }
    /* Boxes that together are more than the screen become all of it. */
    scene_up(256);
    sc.damage.n = 0;
    scene_damage(&sc, (struct ws_box){ 0, 0, SW, 30 });
    scene_damage(&sc, (struct ws_box){ 0, 0, 30, SH });
    scene_choose(&sc);
    CHECK(sc.damage.n == 2);
    scene_damage(&sc, (struct ws_box){ 60, 0, 96, SH });
    scene_choose(&sc);
    CHECK(sc.damage.n == 1 && area(sc.damage.box[0]) == SW * SH);
    /* A picture of another size, or a part of one, counts twice. */
    for (int kind = 0; kind < 2; kind++) {
        scene_up(256);
        for (int i = 0; i < 10; i++) {
            lot_new(i, 0, 1, 0, 0, kind ? SW : SW / 2, kind ? SH : SH / 2);
            if (kind) lot[i].cur.src = (struct win_rect){ 0, 0, SW * 256, SH * 256 };
            else lot[i].cur.dst_w = SW * 256, lot[i].cur.dst_h = SH * 256;
            lot[i].cur.what = WS_HAS_BUFFER;
            tell(WS_COMMIT, &lot[i], WIN_COMMIT, 0, 0);
        }
        scene_choose(&sc);
        CHECK(left_out(0) == 6);
    }
    /* Windows without a colour take no room from the one that has some below them; with
     * drawn frames they do, as the frame is seen. One that is left out damages nothing. */
    for (int kind = 0; kind < 2; kind++) {
        scene_up(256);
        if (kind) sc.frame.draw = sums;
        lot_new(0, 0, 1, 0, 0, SW, SH);
        for (int i = 1; i <= 9; i++) {
            lot_new(i, 1 + i % 2, 1, 0, 0, SW, SH);
            lot_buf[i].format = WIN_A8;
            lot[i].cur.what = WS_HAS_BUFFER;
            tell(WS_COMMIT, &lot[i], WIN_COMMIT, 0, 0);
        }
        scene_choose(&sc);
        CHECK(left_out(1) + left_out(2) == (kind ? 3 : 0) && !scene_left_out(&lot[0]));
    }
    for (int i = 10; i < 30; i++) lot_new(i, 1, 1, 0, 0, SW, SH);
    scene_choose(&sc);
    CHECK(scene_left_out(&lot[10]));
    sc.damage.n = 0;
    lot[10].cur.what = WS_HAS_BUFFER;
    tell(WS_COMMIT, &lot[10], WIN_COMMIT, 0, 0);    /* laid out as before: the first tells how that is */
    sc.damage.n = 0;
    tell(WS_COMMIT, &lot[10], WIN_COMMIT, 0, 0);
    CHECK(!sc.damage.n);
    /* Three have one each, and the same of the 5 screens that are left; two have 3 each. */
    scene_up(256);
    for (int i = 0; i < 30; i++) lot_new(i, i % 3, 1, 0, 0, SW, SH);
    scene_choose(&sc);
    CHECK(left_out(0) == 8 && left_out(1) == 8 && left_out(2) == 8);
    scene_up(256);
    for (int i = 0; i < 16; i++) lot_new(i, i % 2, 1, 0, 0, SW, SH);
    scene_choose(&sc);
    CHECK(left_out(0) == 4 && left_out(1) == 4);
    /* 40 programs with a whole screen each: the upper eight's topmost windows. */
    static struct ws_client *more[WS_MAX_CLIENTS];
    int tops = 0, others = 0;
    scene_up(256);
    for (int i = 0; i < 2 * WS_MAX_CLIENTS; i++) {
        int k = i % WS_MAX_CLIENTS;
        lot_new(i, 0, 1, 0, 0, SW, SH);
        if (!more[k]) more[k] = calloc(1, sizeof *more[k]), more[k]->pid = 200 + k;
        lot[i].client = more[k];
    }
    scene_choose(&sc);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) others += !scene_left_out(&lot[i]), tops += !scene_left_out(&lot[i + WS_MAX_CLIENTS]);
    CHECK(tops == WS_THROUGH && others == 0 && !scene_left_out(sc.top));
    for (int i = 0; i < WS_MAX_CLIENTS; i++) free(more[i]);
    /* Drawn in part, as if drawn whole, also when others come into view or go. */
    int wrong = 0, changes = 0;
    scene_up(256);
    for (int i = 0; i < MANY; i++) lot_new(i, (int)any(PROGRAMS), (int)any(3), from_to(-20, 90), from_to(-20, 60), 1 + any(40), 1 + any(40));
    for (int step = 0; step < 1500 && !wrong; step++) {
        int before = left_out(0), i = (int)any(MANY), k = (int)any(MANY);
        struct win_record o = order((int)any(2)), p = place(from_to(-90, 90) * 256, from_to(-60, 60) * 256);
        if (step) switch (any(5)) {
        case 0: tell(WS_ASK, &lot[i], WIN_WINDOW_ORDER, &o, any(2) ? &lot[k] : 0); break;
        case 1: tell(WS_ASK, &lot[i], WIN_WINDOW_PLACE, &p, 0); break;
        case 2:
            tell(WS_GONE_SURFACE, &lot[i], WIN_SURFACE_DESTROY, 0, 0);
            lot_new(i, (int)any(PROGRAMS), (int)any(3), from_to(-20, 90), from_to(-20, 60), 1 + any(60), 1 + any(60));
            break;
        case 3: {                                       /* another picture, the rest as it was */
            static uint32_t other[2][SW * SH];
            for (int q = 0; q < SW * SH; q++) other[0][q] = (uint32_t)(q * 31), other[1][q] = 0x30201000;
            lot_buf[i].at = (const uint8_t *)other[lot_buf[i].format == WIN_ARGB8888];
            lot[i].cur.what = WS_HAS_BUFFER;
            tell(WS_COMMIT, &lot[i], WIN_COMMIT, 0, 0);
            break;
        }
        default:
            lot[i].hidden = !lot[i].hidden;
            scene_update(&sc, &lot[i]);
        }
        if (sc.damage.n) scene_choose(&sc);
        for (int q = 0; q < sc.damage.n; q++) compose_box(&sc, &s, sc.damage.box[q]);
        sc.damage.n = 0;
        scene_choose(&sc);                              /* a frame without damage has nothing to choose either */
        wrong |= sc.damage.n != 0;
        compose_box(&sc, &a, ALL);
        wrong |= memcmp(screen, whole, sizeof whole) != 0;
        changes += left_out(0) != before;
        if (step % 50 == 0) wrong |= !as_slow(whole);
        if (wrong) fprintf(stderr, "many: step %d\n", step);
    }
    CHECK(!wrong && changes > 100);
}

/* ---- as programs ask for it ---- */
#define DAMAGED(a, b, c, d) CHECK(fake.last_box.x0 == (a) && fake.last_box.y0 == (b) && fake.last_box.x1 == (c) && fake.last_box.y1 == (d))
static void put_at(struct prog *p, uint32_t s, int32_t x, int32_t y) {
    PUT(p, WIN_WINDOW_PLACE, window_place, .surface = s, .what = WIN_PLACE_POS, .r = { x * 256, y * 256, 0, 0 });
}
static void stack(struct prog *p, uint32_t s, uint32_t other, uint32_t below) {
    PUT(p, WIN_WINDOW_ORDER, window_order, .surface = s, .other = other, .below = below);
}
static void step(struct prog *p) { go(p); CHECK(turn()); }

static void test_asked(void) {
    up();
    in(&A, 100);
    in(&B, 101);
    for (uint32_t i = 1; i <= 3; i++) {
        struct prog *p = i == 2 ? &B : &A;
        window(p, i);
        picture(p, i, 60, 40);
        put_at(p, i, (int32_t)i * 20, (int32_t)i * 10);     /* before it shows anything: it comes there */
        attach(p, i, i);
        commit(p, i);
        step(p);
    }
#define W1 { 1, 20, 10, 60, 40 }
#define W2 { 2, 40, 20, 60, 40 }
#define W3 { 3, 60, 30, 60, 40 }
    SHOWS(W1, W2, W3);
    stack(&A, 1, 0, 0);
    step(&A);
    SHOWS(W2, W3, W1);
    DAMAGED(20, 10, 80, 50);
    stack(&A, 1, 0, 1);
    step(&A);
    SHOWS(W1, W2, W3);
    stack(&A, 1, 3, 0);                                 /* over 3, which is on top */
    step(&A);
    SHOWS(W2, W3, W1);
    stack(&A, 1, 3, 1);
    step(&A);
    SHOWS(W2, W1, W3);
    stack(&A, 3, 1, 1);
    step(&A);
    SHOWS(W2, W3, W1);
    unsigned n = fake.flushes;
    stack(&A, 1, 0, 0);
    stack(&A, 1, 3, 0);
    stack(&A, 3, 1, 1);
    stack(&A, 1, 1, 0);
    step(&A);
    CHECK(fake.flushes == n);                           /* all as it was */
    /* Moved: the rest stays. Another request about its size changes nothing yet. */
    put_at(&A, 1, 200, 100);
    step(&A);
    SHOWS(W2, W3, { 1, 200, 100, 60, 40 });
    n = fake.flushes;
    PUT(&A, WIN_WINDOW_PLACE, window_place, .surface = 1, .what = WIN_PLACE_SIZE, .r = { 0, 0, 256, 256 });
    step(&A);
    CHECK(fake.flushes == n);
    /* A part of it is new: that and a pixel around it. */
    attach(&A, 1, 1);
    CHECK(!win_put(&A.w, WIN_DAMAGE, &(struct win_rects){ .surface = 1, .count = 1 },
                   &(struct win_piece){ &(struct win_rect){ 10 * 256, 5 * 256 + 128, 256, 512 }, sizeof(struct win_rect) }, 1, 0, 0));
    commit(&A, 1);
    step(&A);
    DAMAGED(209, 104, 212, 109);
    /* The farthest place: nothing wraps. */
    put_at(&A, 1, 32768, -32768);
    step(&A);
    SHOWS(W2, W3);
    CHECK(ws.nclients == 2);
    end(&A);
    end(&B);
    down();
}

/* Each edge of an area rounds as win_px says. */
static void test_input_areas(void) {
    uint32_t part;
    up();
    in(&A, 100);
    window(&A, 1);
    window(&A, 2);
    picture(&A, 1, 100, 60);
    picture(&A, 2, 50, 50);
    put_at(&A, 1, 0, 0);
    put_at(&A, 2, 20, 3);
    attach(&A, 1, 1);
    commit(&A, 1);
    attach(&A, 2, 2);
    const struct win_rect r[] = { { 0, 0, 10 * 256, 10 * 256 }, { 20 * 256 + 128, 20 * 256 + 127, 5 * 256, WIN_FX_MAX } };
    CHECK(!win_put(&A.w, WIN_INPUT_AREA, &(struct win_rects){ .surface = 2, .count = 2 },
                   &(struct win_piece){ r, sizeof r }, 1, 0, 0));
    commit(&A, 2);
    step(&A);
    struct ws_surface *one = session_surface(ws.client[0], 1), *two = session_surface(ws.client[0], 2);
    int wrong = 0;
    for (int32_t y = 0; y < 70; y++)
        for (int32_t x = 0; x < 110; x++) {
            int32_t u = x - 20;
            int v = y - 3, in2 = (u >= 0 && u < 10 && v >= 0 && v < 10) || (u >= 21 && u < 26 && v >= 20 && v < 50), in1 = x < 100 && y < 60;
            struct ws_surface *f = scene_at(&ws.scene, x, y, &part);
            wrong |= f != (in2 ? two : in1 ? one : 0) || part != (f ? WS_ON_CONTENT : WS_ON_NOTHING);
        }
    CHECK(!wrong);
    PUT(&A, WIN_INPUT_AREA, rects, .surface = 1);           /* none: the pointer goes through all of it */
    commit(&A, 1);
    step(&A);
    CHECK(!scene_at(&ws.scene, 5, 5, &part) && scene_at(&ws.scene, 25, 5, &part) == two);
    end(&A);
    down();
}

int main(int argc, char **argv) {
    for (int i = 0; i < PROGRAMS; i++) prog[i] = calloc(1, sizeof *prog[i]), prog[i]->pid = 100 + i;
    test_damage();
    test_hidden();
    test_layouts();
    test_layers();
    for (uint32_t each = 4; each <= 16; each++) test_crowded(each, 0), test_crowded(each, 6), test_crowded(each, 7);
    test_wide();
    test_many();
    test_asked();
    test_input_areas();
    test_scenes(argc > 1 ? atoi(argv[1]) : 100000);
    for (int i = 0; i < PROGRAMS; i++) free(prog[i]);
    CHECK_DONE("test_ws_scene");
}
