/* The windows on the desktop, and which pixels have to be drawn again (ws.h).
 * So far windows only, the newest on top, each put in the middle of the screen
 * when it first shows something. WINDOW_ORDER and the position of WINDOW_PLACE
 * are done here until the window rules do them (G9.5). Our own code. */
#include "pace.h"

void scene_damage(struct ws_scene *s, struct ws_box b) {
    damage_add(&s->damage, box_and(b, (struct ws_box){ 0, 0, s->w, s->h }));
}

void scene_resize(struct ws_scene *s, int32_t w, int32_t h, uint32_t scale) {
    s->w = w;
    s->h = h;
    s->scale = scale;
    s->changed = 1;
    s->damage.n = 0;                            /* boxes of the old size */
    scene_damage(s, (struct ws_box){ 0, 0, w, h });
}

/* The buffer's length in units, from 1/256 pixels at the buffer's scale. Below
 * 2^31 as win_proto.h limits both. */
static int32_t units(int64_t px_fx, uint32_t scale) { return (int32_t)(px_fx * WIN_FX / scale); }

void scene_size(const struct ws_content *c, uint32_t scale, int32_t *w, int32_t *h) {
    *w = *h = 0;
    if (!c->buffer) return;
    int32_t uw = c->dst_w, uh = c->dst_h;
    if (!uw) {
        uw = units(c->src.w ? c->src.w : (int64_t)c->buffer->w * WIN_FX, c->scale);
        uh = units(c->src.w ? c->src.h : (int64_t)c->buffer->h * WIN_FX, c->scale);
    }
    *w = win_px(uw, scale);
    *h = win_px(uh, scale);
}

/* ---- a surface's content on the screen ---- */
static struct ws_box picture(const struct ws_surface *f) {
    const struct ws_content *c = &f->cur;
    const struct ws_buffer *p = c->buffer;
    struct ws_box b = f->at;
    if (!p || p->format == WIN_A8 || box_empty(b)) return (struct ws_box){ 0 };   /* a mask has no colour of its own */
    /* Pixel i shows the buffer's where its middle falls (compose.c), counted from
     * src: (2 i + 1) * from / (2 * to), in 1/256. The first i that is past the
     * buffer's last pixel: */
    int64_t from[2] = { c->src.w ? c->src.w : (int64_t)p->w * WIN_FX, c->src.w ? c->src.h : (int64_t)p->h * WIN_FX };
    int64_t left[2] = { (int64_t)p->w * WIN_FX - c->src.x, (int64_t)p->h * WIN_FX - c->src.y };
    int64_t to[2] = { b.x1 - b.x0, b.y1 - b.y0 }, n[2];
    for (int i = 0; i < 2; i++) {
        if (left[i] <= 0) return (struct ws_box){ 0 };
        n[i] = (left[i] * 2 * to[i] + from[i] - 1) / from[i] / 2;
        if (n[i] > to[i]) n[i] = to[i];
    }
    b.x1 = b.x0 + (int32_t)n[0];
    b.y1 = b.y0 + (int32_t)n[1];
    return b;
}

struct ws_box scene_picture(const struct ws_surface *f) { return scene_left_out(f) ? (struct ws_box){ 0 } : picture(f); }
int scene_shown(const struct ws_scene *s, const struct ws_surface *f) {
    return !box_empty(box_and(scene_picture(f), (struct ws_box){ 0, 0, s->w, s->h }));
}

int scene_there(const struct ws_scene *s, const struct ws_surface *f) {
    return !box_empty(box_and(picture(f), (struct ws_box){ 0, 0, s->w, s->h }));
}

/* A rectangle of f's in units, as pixels of the screen: only those that are
 * wholly in it (whole), or all it touches. Left of f or above it that is only
 * roughly so: nothing there is f's. */
static struct ws_box pixels(const struct ws_scene *s, const struct ws_surface *f, const struct win_rect *r, int whole) {
    int64_t k = s->scale, first = whole ? 65535 : 0, last = whole ? 0 : 65535;
    return (struct ws_box){ f->at.x0 + (int32_t)((r->x * k + first) / 65536), f->at.y0 + (int32_t)((r->y * k + first) / 65536),
                            f->at.x0 + (int32_t)(((r->x + (int64_t)r->w) * k + last) / 65536),
                            f->at.y0 + (int32_t)(((r->y + (int64_t)r->h) * k + last) / 65536) };
}

static int opaque(const struct ws_scene *s, const struct ws_surface *f, struct ws_box b[WS_OPAQUE_MAX]) {
    struct ws_box in = picture(f);
    if (box_empty(in)) return 0;
    const struct ws_edges *m = &f->margin;
    if (m->left | m->top | m->right | m->bottom) {
        int32_t c = win_px(WS_CORNER * WIN_FX, s->scale);
        in = box_and(in, (struct ws_box){ f->at.x0 + c, f->at.y0 + c, f->at.x1 - c, f->at.y1 - c });
        if (box_empty(in)) return 0;
    }
    const struct ws_rects *o = &f->cur.opaque;
    b[0] = in;
    if (f->cur.buffer->format == WIN_XRGB8888 || o->all) return 1;
    int n = 0;
    for (uint32_t i = 0; i < o->n && i < WS_OPAQUE_MAX; i++) {
        b[n] = box_and(in, pixels(s, f, &o->r[i], 1));
        n += !box_empty(b[n]);
    }
    return n;
}

int scene_opaque(const struct ws_scene *s, const struct ws_surface *f, struct ws_box b[WS_OPAQUE_MAX]) {
    return scene_left_out(f) ? 0 : opaque(s, f, b);
}

/* Each edge rounds as win_px does, so areas side by side leave no gap. */
static int takes_input(const struct ws_scene *s, const struct ws_surface *f, int32_t x, int32_t y) {
    const struct ws_rects *a = &f->cur.input;
    x -= f->at.x0;
    y -= f->at.y0;
    for (uint32_t i = 0; i < a->n; i++) {
        const struct win_rect *r = &a->r[i];
        if (x >= win_px(r->x, s->scale) && x < win_px(r->x + r->w, s->scale) && y >= win_px(r->y, s->scale) &&
            y < win_px(r->y + r->h, s->scale)) return 1;
    }
    return a->all;
}

struct ws_surface *scene_at(const struct ws_scene *s, int32_t x, int32_t y, uint32_t *part) {
    struct ws_box p = { x, y, x + 1, y + 1 };
    for (struct ws_surface *f = s->top; f; f = f->below) {
        if (box_empty(box_and(f->whole, p)) || scene_left_out(f)) continue;
        if (s->frame.hit) *part = s->frame.hit(s->frame.u, f, x, y);
        else *part = box_empty(box_and(f->at, p)) ? WS_ON_NOTHING : WS_ON_CONTENT;
        if (*part == WS_ON_CONTENT && (!takes_input(s, f, x, y) || box_empty(box_and(scene_picture(f), p)))) *part = WS_ON_NOTHING;
        if (*part) return f;
    }
    *part = WS_ON_NOTHING;
    return 0;
}

/* ---- order ---- */
/* f, which is in no list, right under g; NULL: on top. */
static void put_in(struct ws_scene *s, struct ws_surface *f, struct ws_surface *g) {
    f->above = g;
    f->below = g ? g->below : s->top;
    if (g) g->below = f;
    else s->top = f;
    if (f->below) f->below->above = f;
    else s->bottom = f;
}

static void take_out(struct ws_scene *s, struct ws_surface *f) {
    s->changed = 1;
    if (f->above) f->above->below = f->below;
    else s->top = f->below;
    if (f->below) f->below->above = f->above;
    else s->bottom = f->above;
    f->above = f->below = 0;
}

/* Which windows it passes isn't looked at: a program may ask a thousand times in
 * one packet. */
void scene_order(struct ws_scene *s, struct ws_surface *f, struct ws_surface *under) {
    if (under == f || under == f->above) return;    /* it is there */
    scene_damage(s, f->whole);
    take_out(s, f);
    put_in(s, f, under);
}

void scene_update(struct ws_scene *s, struct ws_surface *f) {
    int32_t w, h;
    s->changed = 1;
    scene_damage(s, f->whole);                  /* where it was */
    scene_size(&f->cur, s->scale, &w, &h);
    if (!f->placed && w && h) {                 /* until the window rules say where (G9.5) */
        f->placed = 1;
        f->px = w < s->w ? (s->w - w) / 2 : 0;  /* a top left corner is always on the screen */
        f->py = h < s->h ? (s->h - h) / 2 : 0;
    }
    f->at = f->whole = (struct ws_box){ 0 };
    if (!w || !h || f->hidden) return;
    const struct ws_edges *m = &f->margin;
    f->at = (struct ws_box){ f->px, f->py, f->px + w, f->py + h };
    f->whole = (struct ws_box){ f->at.x0 - m->left, f->at.y0 - m->top, f->at.x1 + m->right, f->at.y1 + m->bottom };
    scene_damage(s, f->whole);
}

/* Whether one of the next few windows above f hides all of b. If that ever
 * changes, what it hid is drawn again. */
static int hidden(const struct ws_scene *s, const struct ws_surface *f, struct ws_box b) {
    struct ws_box o[WS_OPAQUE_MAX];
    int left = 16;
    for (const struct ws_surface *g = f->above; g && left--; g = g->above)
        for (int i = scene_opaque(s, g, o); i--;)
            if (b.x0 >= o[i].x0 && b.y0 >= o[i].y0 && b.x1 <= o[i].x1 && b.y1 <= o[i].y1) return 1;
    return 0;
}

/* A COMMIT. If the buffer is laid out as before, only what the program says is
 * different is drawn. It is believed: a wrong DAMAGE is seen in its own window
 * only. A new buffer without any DAMAGE is all new. */
static void committed(struct ws_scene *s, struct ws_surface *f) {
    const struct ws_content *c = &f->cur;
    const struct ws_buffer *p = c->buffer;
    struct pace_surface *o = f->pace_own;       /* NULL: we know nothing (tests) */
    struct pace_surface now = { .src = c->src, .dst_w = c->dst_w, .dst_h = c->dst_h, .scale = c->scale,
                                .format = p ? p->format : 0, .w = p ? p->w : 0, .h = p ? p->h : 0 };
    int same = o && !(c->what & WS_HAS_OPAQUE) && o->format == now.format &&
               o->w == now.w && o->h == now.h && o->scale == now.scale && o->dst_w == now.dst_w && o->dst_h == now.dst_h &&
               o->src.x == now.src.x && o->src.y == now.src.y && o->src.w == now.src.w && o->src.h == now.src.h;
    if (!same) {
        if (o) {
            now.next = o->next, now.prev = o->prev, now.waits = o->waits, now.due = o->due, now.told = o->told, now.left_out = o->left_out;
            *o = now;
        }
        scene_update(s, f);
        return;
    }
    if (scene_left_out(f)) return;              /* all of it is drawn when it comes back */
    const struct ws_rects *d = &c->damage;
    struct ws_box in = box_and(f->at, (struct ws_box){ 0, 0, s->w, s->h });
    if (!d->all && !d->n && !(c->what & WS_HAS_BUFFER)) return;
    if (hidden(s, f, in)) return;
    if (!d->n) damage_add(&s->damage, in);
    for (uint32_t i = 0; i < d->n; i++) {
        struct ws_box b = pixels(s, f, &d->r[i], 0);
        /* Scaled, a pixel's middle may fall into the buffer's pixel next to it. */
        b = (struct ws_box){ b.x0 - 1, b.y0 - 1, b.x1 + 1, b.y1 + 1 };
        damage_add(&s->damage, box_and(b, in));
    }
}

/* ---- which windows are drawn ---- */
int scene_left_out(const struct ws_surface *f) { return f->pace_own && f->pace_own->left_out; }

static int64_t area(struct ws_box b) { return (int64_t)(b.x1 - b.x0) * (b.y1 - b.y0); }

/* What a window needs, or a program. */
struct cost { int64_t boxes, through; };
/* first: its topmost window's place is sure. all: what its others want; used: those
 * down to the one being looked at. */
struct share { int32_t pid; int windows, first; struct cost all, used; };
static struct share *share_of(struct share *p, int *n, int32_t pid) {
    int i = 0;
    while (i < *n && p[i].pid != pid) i++;
    if (i == WS_MAX_CLIENTS) return p;          /* there are no more programs than that */
    if (i == *n) p[(*n)++] = (struct share){ .pid = pid };
    return &p[i];
}
/* Boxes 0: nothing of it is on the screen. Without drawn frames that is so too
 * where there is no picture: compose.c looks at the same part. */
static struct cost cost_of(const struct ws_scene *s, const struct ws_surface *f) {
    struct ws_box screen = { 0, 0, s->w, s->h }, in = box_and(s->frame.draw ? f->whole : picture(f), screen), b[WS_OPAQUE_MAX];
    if (box_empty(in)) return (struct cost){ 0, 0 };
    const struct ws_content *c = &f->cur;
    int n = opaque(s, f, b);
    int64_t most = 0;
    for (int i = 0; i < n; i++) {
        b[i] = box_and(b[i], screen);
        if (!box_empty(b[i]) && area(b[i]) > most) most = area(b[i]);
    }
    int64_t rest = area(in) - most;
    int plain = c->scale == s->scale && !c->src.w && !c->dst_w;
    return (struct cost){ n + (rest > 0), plain ? rest : 2 * rest };
}

/* The largest share, `most` at most, with which all have room: who wants less than
 * the same for all leaves more to the others. Every round but the last settles one. */
static int64_t share(const struct share *p, int n, int through, int64_t most, int64_t room) {
    uint8_t has[WS_MAX_CLIENTS] = { 0 };
    int64_t one = most;
    for (int left = n, more = 1; left && more;) {
        one = room / left < most ? room / left : most;
        more = 0;
        for (int i = 0; i < n; i++) {
            int64_t a = through ? p[i].all.through : p[i].all.boxes;
            if (has[i] || a > one) continue;
            has[i] = more = 1;
            room -= a;
            left--;
        }
    }
    return one;
}

void scene_limit(struct ws_scene *s) {
    int64_t sum = 0;
    for (int i = 0; i < s->damage.n; i++) sum += area(s->damage.box[i]);
    if (sum > (int64_t)s->w * s->h) scene_damage(s, (struct ws_box){ 0, 0, s->w, s->h });
}

void scene_choose(struct ws_scene *s) {
    struct share p[WS_MAX_CLIENTS];
    int64_t screen = (int64_t)s->w * s->h;
    struct cost room = { WS_LOOK, WS_THROUGH * screen };
    int n = 0;
    for (struct ws_surface *f = s->top; f; f = f->below) {
        struct cost c = cost_of(s, f);
        if (!c.boxes) continue;
        struct share *o = share_of(p, &n, f->client->pid);
        if (o->windows++) {
            o->all.boxes += c.boxes;
            o->all.through += c.through;
        } else if ((o->first = c.through <= room.through)) {
            room.boxes -= c.boxes;
            room.through -= c.through;
        }
    }
    struct cost one = { share(p, n, 0, WS_LOOK_ONE, room.boxes), share(p, n, 1, room.through, room.through) };
    for (int i = 0; i < n; i++) p[i].windows = 0;
    for (struct ws_surface *f = s->top; f; f = f->below) {
        struct cost c = cost_of(s, f);
        int out = 0;
        if (!f->pace_own) continue;
        if (c.boxes) {
            struct share *o = share_of(p, &n, f->client->pid);
            if (!o->windows++) out = !o->first;
            else {
                o->used.boxes += c.boxes;
                o->used.through += c.through;
                out = o->used.boxes > one.boxes || (c.through && o->used.through > one.through);
            }
        }
        if (out == f->pace_own->left_out) continue;
        f->pace_own->left_out = out;
        scene_damage(s, f->whole);
    }
    s->changed = 0;
    scene_limit(s);
}

/* What is the window rules' from G9.5 on: they do more than this. */
static void asked(struct ws_scene *s, struct ws_surface *f, const struct ws_change *ch) {
    if (ch->op == WIN_WINDOW_ORDER) {
        int below = ch->rec->f.window_order.below != 0;
        struct ws_surface *o = ch->other;
        scene_order(s, f, o ? below ? o : o->above : below ? s->bottom : 0);
    } else if (ch->op == WIN_WINDOW_PLACE && (ch->rec->f.window_place.what & WIN_PLACE_POS)) {
        f->placed = 1;
        f->px = win_px(ch->rec->f.window_place.r.x, s->scale);
        f->py = win_px(ch->rec->f.window_place.r.y, s->scale);
        scene_update(s, f);
    }
}

void scene_change(struct ws_scene *s, const struct ws_change *ch) {
    struct ws_surface *f = ch->s;
    if (!f || f->role != WIN_ROLE_WINDOW) return;   /* popups and the rest: G9.7 */
    switch (ch->kind) {
    case WS_NEW: put_in(s, f, 0); break;
    case WS_COMMIT: committed(s, f); break;
    case WS_GONE_SURFACE:
        scene_damage(s, f->whole);
        take_out(s, f);
        break;
    case WS_SET: break;                         /* title, limits, opacity...: their steps */
    case WS_ASK: asked(s, f, ch); break;
    }
}
