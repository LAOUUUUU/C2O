/* c2o-text T6: the glyph cache and drawing a layout through c2o-gfx. Our own
 * code; see layout.h.
 *
 * A mask is one glyph's coverage for a font, instance, size and quarter
 * pixel. (A glyph too big for one is drawn anew each time, in pieces.) It is drawn by c2o-gfx's own rasteriser into a fixed scratch image
 * and copied into an entry of exactly its size. Entries are dropped least
 * recently used first, but never one that the current draw has used: a draw
 * whose glyphs don't all fit draws the rest without keeping them, instead of
 * dropping and drawing the same ones again and again. */
#include "layout.h"
#include "internal.h"

#define BUCKETS TXT_CACHE_BUCKETS
#define FAR_AWAY 32768.0f   /* outline coordinates past this aren't placed in a mask */

struct txt_cache_entry {
    struct txt_cache_entry *next, *newer, *older;
    uint64_t draw;
    uint64_t font;      /* its id */
    txt_instance in;
    uint32_t size, glyph;
    int32_t left, top, width, height;
    int8_t error;       /* the glyph can't be drawn: the error, kept */
    uint8_t quarter;
    uint8_t data[];
};
typedef struct txt_cache_entry entry;

size_t txt_cache_cost(int32_t width, int32_t height) { return sizeof(entry) + (size_t)width * (size_t)height; }

/* ---- the table and the list ---- */

static uint32_t hash(uint64_t font, const txt_instance *in, uint32_t size, uint32_t glyph, uint32_t quarter) {
    uint64_t h = font ^ 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < TXT_MAX_AXES; i++) h = (h ^ (uint16_t)in->coord[i]) * 0x100000001b3ull;
    h = (h ^ size) * 0x100000001b3ull;
    h = (h ^ (glyph * 4 + quarter)) * 0x100000001b3ull;
    return (uint32_t)(h >> 32) & (BUCKETS - 1);
}

static int same(const entry *e, const txt_face *f, uint32_t glyph, uint32_t quarter) {
    if (e->font != f->font->id || e->size != f->size || e->glyph != glyph || e->quarter != quarter) return 0;
    for (uint32_t i = 0; i < TXT_MAX_AXES; i++)
        if (e->in.coord[i] != f->in.coord[i]) return 0;
    return 1;
}

static void unlink_lru(txt_cache *c, entry *e) {
    if (e->newer) e->newer->older = e->older;
    else c->newest = e->older;
    if (e->older) e->older->newer = e->newer;
    else c->oldest = e->newer;
}

static void push_newest(txt_cache *c, entry *e) {
    e->newer = NULL;
    e->older = c->newest;
    if (c->newest) c->newest->newer = e;
    else c->oldest = e;
    c->newest = e;
}

static void drop(txt_cache *c, entry *e) {
    unlink_lru(c, e);
    entry **p = &c->buckets[hash(e->font, &e->in, e->size, e->glyph, e->quarter)];
    while (*p != e) p = &(*p)->next;
    *p = e->next;
    c->bytes -= txt_cache_cost(e->width, e->height);
    c->count--;
    c->al.free(e, c->al.user);
}

static entry *find(txt_cache *c, const txt_face *f, uint32_t glyph, uint32_t quarter) {
    for (entry *e = c->buckets[hash(f->font->id, &f->in, f->size, glyph, quarter)]; e; e = e->next)
        if (same(e, f, glyph, quarter)) {
            c->hits++;
            e->draw = c->draw;
            unlink_lru(c, e);
            push_newest(c, e);
            return e;
        }
    return NULL;
}

/* A new entry with room made for it, or NULL: not kept. */
static entry *keep(txt_cache *c, const txt_face *f, uint32_t glyph, uint32_t quarter, int32_t width, int32_t height) {
    size_t cost = txt_cache_cost(width, height);
    if (cost > c->limit) return NULL;
    while (c->bytes + cost > c->limit && c->oldest && c->oldest->draw != c->draw) {
        drop(c, c->oldest);
        c->evictions++;
    }
    if (c->bytes + cost > c->limit) return NULL;
    entry *e = c->al.alloc(cost, c->al.user);
    if (!e) return NULL;
    e->draw = c->draw;
    e->font = f->font->id;
    e->in = f->in;
    e->size = f->size;
    e->glyph = glyph;
    e->quarter = (uint8_t)quarter;
    e->width = width;
    e->height = height;
    e->left = e->top = 0;
    e->error = 0;
    entry **slot = &c->buckets[hash(f->font->id, &f->in, f->size, glyph, quarter)];
    e->next = *slot;
    *slot = e;
    push_newest(c, e);
    c->bytes += cost;
    c->count++;
    return e;
}

/* ---- making a mask ---- */

/* The outline of the glyph at the origin moved right by quarter/4 px, in
 * c->path. */
static int outline(txt_cache *c, const txt_face *f, uint32_t glyph, uint32_t quarter) {
    gfx_path_reset(&c->path);
    float scale = (float)f->size / 64.0f / (float)f->font->units_per_em;
    uint32_t decoded;
    int e = txt_outline_budget(f->font, &f->in, glyph, scale, (float)quarter / 4.0f, 0.0f, &c->path, &c->var_steps,
                               &decoded);
    /* reading can cost far more than what comes out: 30,000 contours of one
     * point draw nothing */
    c->points = !e && c->path.npts > decoded ? c->path.npts : decoded;
    return e;
}

/* The whole pixels the path's points span. 0: too far out for a mask. */
static int bounds(const gfx_path *p, gfx_irect *r) {
    if (!p->npts) {
        *r = (gfx_irect){ 0, 0, 0, 0 };
        return 1;
    }
    float x0 = p->pts[0].x, y0 = p->pts[0].y, x1 = x0, y1 = y0;
    for (uint32_t i = 1; i < p->npts; i++) {
        gfx_point q = p->pts[i];
        if (q.x < x0) x0 = q.x;
        if (q.x > x1) x1 = q.x;
        if (q.y < y0) y0 = q.y;
        if (q.y > y1) y1 = q.y;
    }
    if (x0 < -FAR_AWAY || y0 < -FAR_AWAY || x1 > FAR_AWAY || y1 > FAR_AWAY) return 0;
    r->x = (int32_t)gfx_floorf(x0);
    r->y = (int32_t)gfx_floorf(y0);
    r->w = (int32_t)gfx_ceilf(x1) - r->x;
    r->h = (int32_t)gfx_ceilf(y1) - r->y;
    return 1;
}

/* Fills c->path into the scratch mask, its (r.x, r.y) at the top left. */
static int rasterise(txt_cache *c, gfx_irect r) {
    for (int32_t y = 0; y < r.h; y++) __builtin_memset(c->scratch + (size_t)y * TXT_CACHE_SIDE, 0, (size_t)r.w);
    gfx_paint white = gfx_paint_solid((gfx_color16){ 0xffff, 0xffff, 0xffff, 0xffff });
    gfx_save(&c->canvas);
    gfx_clip_rect(&c->canvas, (gfx_irect){ 0, 0, r.w, r.h });
    gfx_set_matrix(&c->canvas, gfx_matrix_translate((float)-r.x, (float)-r.y));
    gfx_fill_path(&c->canvas, &c->path, GFX_NONZERO, &white, GFX_BLEND_SRC_OVER);
    gfx_restore(&c->canvas);
    int e = c->canvas.error;
    c->canvas.error = 0;
    return e == GFX_OK ? TXT_OK : e == GFX_ENOMEM ? TXT_ENOMEM : TXT_ELIMIT;
}

static void from_entry(const entry *e, txt_mask *m) {
    *m = (txt_mask){ e->data, e->left, e->top, e->width, e->height, e->width };
}

/* A glyph that isn't in the cache. */
static int make(txt_cache *c, const txt_face *f, uint32_t glyph, uint32_t quarter, txt_mask *m) {
    c->misses++;
    uint64_t before = c->var_steps;
    int e = outline(c, f, glyph, quarter);
    if (e == TXT_ELIMIT && before < TXT_MAX_VAR_WORK && !c->var_steps)
        return e; /* the draw's steps ran out: the glyph isn't remembered as broken */
    if (e == TXT_ENOMEM) {
        gfx_path_reset(&c->path);
        return e;
    }
    gfx_irect r = { 0, 0, 0, 0 };
    if (!e && (!bounds(&c->path, &r) || r.w > TXT_CACHE_SIDE || r.h > TXT_CACHE_SIDE)) {
        c->bypasses++;
        return 0;
    }
    if (!e && r.w && r.h && (e = rasterise(c, r)) == TXT_ENOMEM) return e;
    if (e) r = (gfx_irect){ 0, 0, 0, 0 };
    entry *n = keep(c, f, glyph, quarter, r.w, r.h);
    if (!n) {
        c->uncached++;
        *m = (txt_mask){ c->scratch, r.x, r.y, r.w, r.h, TXT_CACHE_SIDE };
        return e ? e : 1;
    }
    n->left = r.x;
    n->top = r.y;
    n->error = (int8_t)e;
    for (int32_t y = 0; y < r.h; y++)
        __builtin_memcpy(n->data + (size_t)y * (size_t)r.w, c->scratch + (size_t)y * TXT_CACHE_SIDE, (size_t)r.w);
    from_entry(n, m);
    return e ? e : 1;
}

/* ---- the cache's calls ---- */

int txt_cache_init(txt_cache *c, const gfx_allocator *al, size_t limit) {
    if (!c) return TXT_EINVAL;
    __builtin_memset(c, 0, sizeof *c);
    if (!al || !al->alloc || !al->free) return TXT_EINVAL;
    c->al = *al;
    c->limit = limit;
    gfx_path_init(&c->path, al);
    c->buckets = al->alloc(BUCKETS * sizeof *c->buckets, al->user);
    c->scratch = al->alloc((size_t)TXT_CACHE_SIDE * TXT_CACHE_SIDE, al->user);
    gfx_image img = { c->scratch, TXT_CACHE_SIDE, TXT_CACHE_SIDE, TXT_CACHE_SIDE, GFX_A8 };
    if (!c->buckets || !c->scratch || gfx_canvas_init(&c->canvas, &img, al)) {
        if (c->buckets) al->free(c->buckets, al->user);
        if (c->scratch) al->free(c->scratch, al->user);
        __builtin_memset(c, 0, sizeof *c);
        return TXT_ENOMEM;
    }
    __builtin_memset(c->buckets, 0, BUCKETS * sizeof *c->buckets);
    return TXT_OK;
}

void txt_cache_clear(txt_cache *c) {
    if (!c) return;
    while (c->oldest) drop(c, c->oldest);
}

void txt_cache_drop_font(txt_cache *c, const txt_font *f) {
    if (!c || !f) return;
    for (entry *e = c->oldest, *newer; e; e = newer) {
        newer = e->newer;
        if (e->font == f->id) drop(c, e);
    }
}

void txt_cache_free(txt_cache *c) {
    if (!c || !c->buckets) return;
    txt_cache_clear(c);
    gfx_canvas_free(&c->canvas);
    gfx_path_free(&c->path);
    c->al.free(c->buckets, c->al.user);
    c->al.free(c->scratch, c->al.user);
    __builtin_memset(c, 0, sizeof *c);
}

void txt_cache_begin(txt_cache *c) {
    if (c) c->draw++;
}

int txt_cache_glyph(txt_cache *c, const txt_face *face, uint32_t glyph, uint32_t quarter, txt_mask *m) {
    if (!c || !c->buckets || !face || !face->font || !m || quarter > 3 || glyph >= face->font->num_glyphs)
        return TXT_EINVAL;
    entry *e = find(c, face, glyph, quarter);
    if (!e) {
        c->var_steps = UINT64_MAX;
        return make(c, face, glyph, quarter, m);
    }
    from_entry(e, m);
    return e->error ? e->error : 1;
}

/* ---- drawing ---- */

static int64_t floor_div(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

typedef struct {
    uint32_t rasters, points;
    uint64_t area;
    int error;
} spent;

static void fail(spent *s, int e) {
    if (!s->error) s->error = e;
}

/* Counts `area` pixels against the draw; 0 when that is too many. */
static int afford(spent *s, uint64_t area) {
    s->area += area;
    if (s->area <= TXT_DRAW_MAX_AREA) return 1;
    fail(s, TXT_ELIMIT);
    return 0;
}

static void fill_mask(gfx_canvas *canvas, const txt_mask *m, int32_t x, int32_t y, const gfx_paint *paint) {
    gfx_image img = { (uint8_t *)(uintptr_t)m->data, m->width, m->height, m->stride, GFX_A8 };
    gfx_fill_mask(canvas, &img, x + m->left, y + m->top, paint, GFX_BLEND_SRC_OVER);
}

/* The pixels of the box at (x, y) from r that are on the clip. */
static uint64_t shown(gfx_irect clip, int64_t x, int64_t y, gfx_irect r) {
    int64_t x0 = x + r.x, y0 = y + r.y, x1 = x0 + r.w, y1 = y0 + r.h;
    if (x0 < clip.x) x0 = clip.x;
    if (y0 < clip.y) y0 = clip.y;
    if (x1 > (int64_t)clip.x + clip.w) x1 = (int64_t)clip.x + clip.w;
    if (y1 > (int64_t)clip.y + clip.h) y1 = (int64_t)clip.y + clip.h;
    return x0 < x1 && y0 < y1 ? (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0) : 0;
}

/* A glyph too big for a mask, its outline in c->path: drawn in pieces of
 * TXT_CACHE_SIDE, cut from the glyph's own box whatever the clip is, so that
 * a clipped draw gives the same pixels as a whole one. One that reaches too
 * far for that is filled straight into the canvas. */
static void fill_outline(txt_cache *c, gfx_canvas *canvas, int32_t x, int32_t y, const gfx_paint *paint, spent *s) {
    gfx_irect r, clip = canvas->st.clip;
    if (!bounds(&c->path, &r)) {
        if (!afford(s, (uint64_t)clip.w * (uint64_t)clip.h)) return;
        gfx_set_matrix(canvas, gfx_matrix_translate((float)x, (float)y));
        int before = canvas->error;
        gfx_fill_path(canvas, &c->path, GFX_NONZERO, paint, GFX_BLEND_SRC_OVER);
        if (!before && canvas->error) fail(s, canvas->error == GFX_ENOMEM ? TXT_ENOMEM : TXT_ELIMIT);
        gfx_set_matrix(canvas, gfx_matrix_identity());
        return;
    }
    /* the pieces that may be on the clip */
    int64_t side = TXT_CACHE_SIDE;
    int64_t from_x = (int64_t)clip.x - x - r.x, from_y = (int64_t)clip.y - y - r.y;
    int64_t to_x = from_x + clip.w, to_y = from_y + clip.h;
    if (to_x > r.w) to_x = r.w;
    if (to_y > r.h) to_y = r.h;
    from_x = from_x > 0 ? from_x / side * side : 0;
    from_y = from_y > 0 ? from_y / side * side : 0;
    for (int64_t ty = from_y; ty < to_y; ty += side)
        for (int64_t tx = from_x; tx < to_x; tx += side) {
            gfx_irect t = { r.x + (int32_t)tx, r.y + (int32_t)ty, (int32_t)(r.w - tx < side ? r.w - tx : side),
                            (int32_t)(r.h - ty < side ? r.h - ty : side) };
            uint64_t area = shown(clip, x, y, t);
            if (!area) continue;
            s->points += c->path.npts; /* each piece reads the whole outline */
            if (s->points > TXT_DRAW_MAX_POINTS) {
                fail(s, TXT_ELIMIT);
                return;
            }
            if (!afford(s, area)) return;
            int e = rasterise(c, t);
            if (e) {
                fail(s, e);
                return;
            }
            txt_mask m = { c->scratch, t.x, t.y, t.w, t.h, TXT_CACHE_SIDE };
            fill_mask(canvas, &m, x, y, paint);
        }
}

static void draw_glyph(txt_cache *c, gfx_canvas *canvas, const txt_face *f, uint32_t glyph, int64_t px,
                       int64_t py, const gfx_paint *paint, spent *s) {
    int64_t quarters = floor_div(px + 8, 16), x = floor_div(quarters, 4), y = floor_div(py + 32, 64);
    uint32_t quarter = (uint32_t)(quarters - x * 4);
    if (glyph >= f->font->num_glyphs) glyph = 0;
    txt_mask m;
    int r;
    entry *e = find(c, f, glyph, quarter);
    if (e) {
        from_entry(e, &m);
        r = e->error ? e->error : 1;
    } else {
        if (s->rasters >= TXT_DRAW_MAX_RASTERS || s->points >= TXT_DRAW_MAX_POINTS || !c->var_steps) {
            fail(s, TXT_ELIMIT);
            return;
        }
        s->rasters++;
        r = make(c, f, glyph, quarter, &m);
        s->points += c->points;
    }
    if (r < 0) {
        fail(s, r);
    } else if (!r) {
        fill_outline(c, canvas, (int32_t)x, (int32_t)y, paint, s);
    } else if (m.width && m.height) {
        uint64_t area = shown(canvas->st.clip, x, y, (gfx_irect){ m.left, m.top, m.width, m.height });
        if (area && afford(s, area)) fill_mask(canvas, &m, (int32_t)x, (int32_t)y, paint);
    }
}

int txt_layout_draw(const txt_layout *l, txt_cache *cache, gfx_canvas *canvas, int32_t x, int32_t y,
                    const uint32_t *palette, uint32_t ncolours) {
    if (!l || !cache || !cache->buckets || !canvas || !palette) return TXT_EINVAL;
    for (uint32_t i = 0; i < l->nruns; i++)
        if (l->faces[l->runs[i].face].colour >= ncolours) return TXT_EINVAL;
    txt_cache_begin(cache);
    cache->var_steps = TXT_DRAW_MAX_VAR_STEPS;
    gfx_matrix matrix = canvas->st.matrix;
    gfx_set_matrix(canvas, gfx_matrix_identity());
    spent s = { 0, 0, 0, 0 };
    /* the clip in 1/64 px; a glyph lands within a pixel of its place */
    gfx_irect clip = canvas->st.clip;
    int64_t left = (int64_t)clip.x * 64 - 64, right = ((int64_t)clip.x + clip.w) * 64 + 64;
    int64_t top = (int64_t)clip.y * 64 - 64, bottom = ((int64_t)clip.y + clip.h) * 64 + 64;
    for (uint32_t k = 0; k < l->nruns; k++) {
        const txt_run *r = &l->runs[k];
        if (r->ink_x0 > r->ink_x1 || (int64_t)x + r->ink_x1 <= left || (int64_t)x + r->ink_x0 >= right ||
            (int64_t)y + r->ink_y1 <= top || (int64_t)y + r->ink_y0 >= bottom)
            continue;
        const txt_face *f = &l->faces[r->face];
        gfx_paint paint = gfx_paint_solid(gfx_color_from_argb(palette[f->colour]));
        for (uint32_t g = r->first_glyph; g < r->first_glyph + r->nglyphs; g++) {
            int64_t at = (int64_t)x + l->glyphs[g].x;
            if (at + r->reach_right <= left || at - r->reach_left >= right) continue;
            draw_glyph(cache, canvas, f, l->glyphs[g].glyph, at, (int64_t)y + l->glyphs[g].y, &paint, &s);
        }
    }
    gfx_set_matrix(canvas, matrix);
    return s.error;
}
