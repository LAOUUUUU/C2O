/* The windows on the desktop, and which pixels have to be drawn again (ws.h).
 * So far (G9.1): windows only, the newest on top, each put in the middle of the
 * screen when it first shows something; any COMMIT draws the whole window
 * again. Our own code. */
#include "ws.h"

/* One box around everything for now; G9.3 keeps up to WS_DAMAGE_MAX. */
void damage_add(struct ws_damage *d, struct ws_box b) {
    if (box_empty(b)) return;
    if (d->n) {
        struct ws_box *a = &d->box[0];
        if (a->x0 < b.x0) b.x0 = a->x0;
        if (a->y0 < b.y0) b.y0 = a->y0;
        if (a->x1 > b.x1) b.x1 = a->x1;
        if (a->y1 > b.y1) b.y1 = a->y1;
    }
    d->box[0] = b;
    d->n = 1;
}

void scene_damage(struct ws_scene *s, struct ws_box b) {
    damage_add(&s->damage, box_and(b, (struct ws_box){ 0, 0, s->w, s->h }));
}

void scene_resize(struct ws_scene *s, int32_t w, int32_t h, uint32_t scale) {
    s->w = w;
    s->h = h;
    s->scale = scale;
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

struct ws_surface *scene_at(const struct ws_scene *s, int32_t x, int32_t y, uint32_t *part) {
    struct ws_box p = { x, y, x + 1, y + 1 };
    for (struct ws_surface *f = s->top; f; f = f->below) {
        if (box_empty(box_and(f->whole, p))) continue;
        if (s->frame.hit) *part = s->frame.hit(s->frame.u, f, x, y);
        else *part = box_empty(box_and(f->at, p)) ? WS_ON_NOTHING : WS_ON_CONTENT;
        if (*part) return f;
    }
    *part = WS_ON_NOTHING;
    return 0;
}

static void put_on_top(struct ws_scene *s, struct ws_surface *f) {
    f->above = 0;
    f->below = s->top;
    if (s->top) s->top->above = f;
    else s->bottom = f;
    s->top = f;
}

static void take_out(struct ws_scene *s, struct ws_surface *f) {
    if (f->above) f->above->below = f->below;
    else s->top = f->below;
    if (f->below) f->below->above = f->above;
    else s->bottom = f->above;
    f->above = f->below = 0;
}

void scene_update(struct ws_scene *s, struct ws_surface *f) {
    int32_t w, h;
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

void scene_change(struct ws_scene *s, const struct ws_change *ch) {
    struct ws_surface *f = ch->s;
    if (!f || f->role != WIN_ROLE_WINDOW) return;   /* popups and the rest: G9.7 */
    switch (ch->kind) {
    case WS_NEW: put_on_top(s, f); break;
    case WS_COMMIT: scene_update(s, f); break;
    case WS_GONE_SURFACE:
        scene_damage(s, f->whole);
        take_out(s, f);
        break;
    case WS_SET:                                /* title, limits, opacity...: their steps */
    case WS_ASK: break;
    }
}
