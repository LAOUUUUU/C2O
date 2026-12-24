/* c2o-text T6: paragraph layout. Our own code; see layout.h.
 *
 * The text is taken one paragraph (UAX #9's) at a time:
 *  1. break opportunities (UAX #14) and bidi levels, a level a cluster;
 *  2. items: pieces of one style, font, script, level and kind, at most
 *     about TXT_ITEM_BYTES long, each shaped once for the widths;
 *  3. lines: as many clusters as those widths allow (with 1 px of slack, so
 *     that rounding can't cost a word), then the line is shaped alone and
 *     made shorter while it is too wide (at most TXT_MAX_BACKOFF times).
 *     What fits is decided by the line as shaped alone.
 *
 * Work: every byte is shaped once for the widths and once or twice for its
 * line; making lines shorter is paid from a budget of 2 bytes a byte of
 * text plus 4096, so no font can make layout take quadratic time. All
 * shaping shares one budget of steps. The outlines read for ink bounds have
 * two, one for their variation steps and one for reading them; when a budget
 * is gone, advances are the defaults and the bounds unknown (nothing culled).
 * Every other pass is linear.
 *
 * Each run records what its glyphs' outlines cover, from the outlines
 * themselves (a font's own boxes can't be trusted, and variations move
 * points out of them), one box per glyph and face. */
#include "layout.h"
#include "internal.h"
#include "ucd.h"

#define SLACK 64                      /* for the width estimate: 1 px */
#define NSCRIPTS 6
#define DOTS_MAX 4                    /* glyphs of an ellipsis */
#define BOX_SLOTS 4096u               /* remembered glyph boxes */

typedef struct {
    uint32_t start, end;              /* in the paragraph */
    uint16_t face;
    uint8_t script, level, kind;      /* kind: TXT_RUN_TEXT, _TAB or _BREAK */
} item;

/* A glyph's outline bounds in font units, y downwards; x0 > x1: it draws
 * nothing. */
typedef struct {
    uint32_t key;                     /* face << 16 | glyph, plus 1; 0: empty */
    int32_t x0, y0, x1, y1;
} glyph_box;

/* The ellipsis in one face and direction, shaped once. */
typedef struct {
    uint8_t ready, n;
    int32_t width;
    uint32_t glyph[DOTS_MAX];
    int32_t pen[DOTS_MAX], x[DOTS_MAX], y[DOTS_MAX];
} dots;

typedef struct {
    txt_layout *l;
    const txt_paragraph *p;
    const gfx_allocator *al;
    uint32_t chain;                   /* fonts a style tries: 1 + nfallback */
    int64_t tab, tab_min;             /* between stops, and the least a tab takes */
    /* the paragraph being laid out */
    const char *text;
    uint32_t p0, len;                 /* where it starts in the whole text */
    int base, ltr;                    /* ltr: nothing to reorder */
    uint8_t *brk, *levels;
    uint32_t *work;
    int32_t *adv;                     /* the estimated width of the cluster at each byte */
    item *items;
    uint32_t nitems, cap_items;
    struct txt_bidi_run *bidi;
    uint32_t cap_bidi;
    txt_glyph *glyphs;                /* shaping */
    size_t cap_glyphs;
    txt_plan **plans;                 /* [face][script][direction] */
    dots *dots;                       /* [face][direction] */
    uint64_t line_bytes;              /* shaped to make lines: the budget */
    txt_shared *shared;               /* shaping steps and advances */
    glyph_box *boxes;                 /* BOX_SLOTS of them */
    gfx_path path;                    /* for reading outlines */
    uint64_t ink_left;                /* variation steps the ink bounds may still spend */
    uint64_t read_left;               /* and points, contours and components to read */
} ctx;

/* ---- memory ---- */

static void *get(const gfx_allocator *al, size_t n) { return al->alloc(n ? n : 1, al->user); }
static void put(const gfx_allocator *al, void *p) { if (p) al->free(p, al->user); }

/* Room for `need` elements, keeping the first `used`. */
static int grow(const gfx_allocator *al, void **arr, uint32_t *cap, uint32_t used, uint64_t need, size_t elem) {
    if (need <= *cap) return TXT_OK;
    uint64_t c = *cap ? *cap : 16;
    while (c < need) c *= 2;
    if (c > (1u << 27)) return TXT_ELIMIT;
    void *n = get(al, (size_t)c * elem);
    if (!n) return TXT_ENOMEM;
    if (used) __builtin_memcpy(n, *arr, (size_t)used * elem);
    put(al, *arr);
    *arr = n;
    *cap = (uint32_t)c;
    return TXT_OK;
}
#define GROW(c, arr, cap, used, need) \
    grow((c)->al, (void **)&(arr), &(cap), (used), (need), sizeof *(arr))

/* ---- numbers ---- */

static int32_t sat(int64_t v) {
    return v > TXT_COORD_MAX ? TXT_COORD_MAX : v < -TXT_COORD_MAX ? -TXT_COORD_MAX : (int32_t)v;
}

/* a / b to the nearest, halves away from zero; b > 0. */
static int64_t round_div(int64_t a, int64_t b) { return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b); }

/* Font units times 64 to 1/64 px at this size. */
static int32_t to_px(int64_t units, uint32_t size, uint32_t upem) {
    const int64_t most = (int64_t)1 << 40;
    if (units > most) units = most;
    if (units < -most) units = -most;
    return sat(round_div(units * size, (int64_t)upem * 64));
}

static uint32_t umin(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t umax(uint32_t a, uint32_t b) { return a > b ? a : b; }

/* ---- characters ---- */

static uint32_t cp_at(const ctx *c, uint32_t at) {
    uint32_t cp;
    txt_utf8_next(c->text, c->len, at, &cp);
    return cp;
}

/* Spaces that hang at a line's end, and what ends a line. */
static int hanging(uint32_t cp) {
    return cp == 0x20 || cp == 0x09 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A && cp != 0x2007) ||
           cp == 0x205F || cp == 0x3000 || txt_breakchar(cp);
}

/* The script of a character, of the ones we tell apart; 0: shared. */
static uint8_t script_of(uint32_t cp) {
    static const struct { uint32_t from, to; uint8_t script; } r[] = {
        { 0x41, 0x5A, 1 }, { 0x61, 0x7A, 1 }, { 0xC0, 0xD6, 1 }, { 0xD8, 0xF6, 1 }, { 0xF8, 0x24F, 1 },
        { 0x370, 0x3FF, 2 }, { 0x400, 0x52F, 3 }, { 0x591, 0x5F4, 4 }, { 0x600, 0x6FF, 5 },
        { 0x750, 0x77F, 5 }, { 0x8A0, 0x8FF, 5 }, { 0x1C80, 0x1C8F, 3 }, { 0x1E00, 0x1EFF, 1 },
        { 0x1F00, 0x1FFF, 2 }, { 0x2C60, 0x2C7F, 1 }, { 0x2DE0, 0x2DFF, 3 }, { 0xA640, 0xA69F, 3 },
        { 0xA720, 0xA7FF, 1 }, { 0xFB1D, 0xFB4F, 4 }, { 0xFB50, 0xFDFF, 5 }, { 0xFE70, 0xFEFC, 5 },
        { 0xFF21, 0xFF3A, 1 }, { 0xFF41, 0xFF5A, 1 },
    };
    if (cp < 0x41) return 0;
    for (size_t i = 0; i < sizeof r / sizeof *r && cp >= r[i].from; i++)
        if (cp <= r[i].to) return r[i].script;
    return 0;
}

static const uint32_t script_tag[NSCRIPTS] = {
    0, TXT_TAG('l', 'a', 't', 'n'), TXT_TAG('g', 'r', 'e', 'k'), TXT_TAG('c', 'y', 'r', 'l'),
    TXT_TAG('h', 'e', 'b', 'r'), TXT_TAG('a', 'r', 'a', 'b'),
};

/* ---- graphemes (offsets in the paragraph) ---- */

static int gstart(const ctx *c, uint32_t at) { return txt_gstart(c->l->graphemes, (size_t)c->p0 + at); }

/* The next boundary after at, at most `end` (a boundary). */
static uint32_t gnext(const ctx *c, uint32_t at, uint32_t end) {
    for (at++; at < end && !gstart(c, at); at++) {}
    return at < end ? at : end;
}
/* The first boundary at or after at. */
static uint32_t gceil(const ctx *c, uint32_t at, uint32_t end) {
    while (at < end && !gstart(c, at)) at++;
    return at < end ? at : end;
}
/* The boundary before at; `from` is one and at > from. */
static uint32_t gprev(const ctx *c, uint32_t at, uint32_t from) {
    for (at--; at > from && !gstart(c, at); at--) {}
    return at;
}

/* ---- styles, faces, plans ---- */

static uint32_t style_at(const ctx *c, uint32_t at) { /* at: in the whole text */
    uint32_t lo = 0, hi = c->p->nspans;
    if (!hi) return 0;
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (c->p->spans[mid].start <= at) lo = mid;
        else hi = mid;
    }
    return c->p->spans[lo].style;
}

static const txt_font *chain_font(const ctx *c, uint32_t style, uint32_t k) {
    return k ? c->p->fallback[k - 1] : c->p->styles[style].font;
}

static void make_faces(ctx *c) {
    for (uint32_t s = 0; s < c->p->nstyles; s++) {
        const txt_style *st = &c->p->styles[s];
        for (uint32_t k = 0; k < c->chain; k++) {
            txt_face *f = &c->l->faces[s * c->chain + k];
            f->font = chain_font(c, s, k);
            f->size = st->size;
            f->colour = st->colour;
            f->style = (uint8_t)s;
            txt_instance_init(&f->in, f->font);
            if (st->weight) txt_instance_set(&f->in, f->font, TXT_TAG('w', 'g', 'h', 't'), (float)st->weight);
            float optical = st->optical ? (float)st->optical : (float)st->size / 64.0f;
            txt_instance_set(&f->in, f->font, TXT_TAG('o', 'p', 's', 'z'), optical);
            txt_metrics m;
            txt_metrics_at(f->font, &f->in, &m);
            int64_t em = (int64_t)f->font->units_per_em * 64;
            int64_t asc = m.ascent > 0 ? m.ascent : 0, desc = m.descent < 0 ? -(int64_t)m.descent : 0;
            int64_t gap = m.line_gap > 0 ? m.line_gap : 0;
            f->ascent = sat((asc * st->size + em - 1) / em * 64);
            f->descent = sat((desc * st->size + em - 1) / em * 64);
            f->gap = sat((gap * st->size + em / 2) / em * 64);
        }
    }
}

static const txt_plan *plan_for(ctx *c, uint32_t face, uint32_t script, int rtl) {
    txt_plan **slot = &c->plans[(face * NSCRIPTS + script) * 2 + (rtl ? 1u : 0u)];
    if (*slot) return *slot;
    txt_plan *plan = get(c->al, sizeof *plan);
    if (!plan) return NULL;
    const txt_face *f = &c->l->faces[face];
    const txt_style *st = &c->p->styles[f->style];
    if (txt_plan_init(plan, f->font, &f->in, script_tag[script], c->p->language, rtl ? TXT_RTL : TXT_LTR,
                      st->features, st->nfeatures)) { /* can't fail: the arguments are checked */
        put(c->al, plan);
        return NULL;
    }
    return *slot = plan;
}

/* Shapes text into c->glyphs. */
static int shape(ctx *c, const char *text, uint32_t len, uint32_t face, uint32_t script, int rtl, size_t *n) {
    const txt_plan *plan = plan_for(c, face, script, rtl);
    if (!plan) return TXT_ENOMEM;
    c->l->shaped += len;
    size_t need = (size_t)len + TXT_GROWTH_SLACK;
    for (;;) {
        if (need > c->cap_glyphs) {
            put(c->al, c->glyphs);
            c->cap_glyphs = 0;
            c->glyphs = get(c->al, need * sizeof *c->glyphs);
            if (!c->glyphs) return TXT_ENOMEM;
            c->cap_glyphs = need;
        }
        c->shared->face = face;
        uint64_t before = c->shared->left;
        int e = txt_shape_run(plan, text, len, c->glyphs, c->cap_glyphs, n, c->shared, NULL);
        c->l->steps += before - c->shared->left;
        if (e != TXT_ENOSPACE || *n <= c->cap_glyphs) return e;
        need = *n;
    }
}

/* ---- items ---- */

/* Whether every character of [at, end) that shows has a glyph in f. */
static int covers(const ctx *c, const txt_font *f, uint32_t at, uint32_t end) {
    while (at < end) {
        uint32_t cp;
        at = (uint32_t)txt_utf8_next(c->text, c->len, at, &cp);
        if (!txt_ignorable(cp) && !txt_glyph_index(f, cp)) return 0;
    }
    return 1;
}

/* The font of the chain for the cluster [at, end): the first with all of it,
 * else the first with its first visible character, else the style's own.
 * -1: nothing in it shows. */
static int choose_font(const ctx *c, uint32_t style, uint32_t at, uint32_t end) {
    uint32_t first = 0, i = at;
    int shows = 0;
    while (i < end && !shows) {
        i = (uint32_t)txt_utf8_next(c->text, c->len, i, &first);
        shows = !txt_ignorable(first);
    }
    if (!shows) return -1;
    for (uint32_t k = 0; k < c->chain; k++)
        if (covers(c, chain_font(c, style, k), at, end)) return (int)k;
    for (uint32_t k = 0; k < c->chain; k++)
        if (txt_glyph_index(chain_font(c, style, k), first)) return (int)k;
    return 0;
}

static int itemise(ctx *c) {
    c->nitems = 0;
    item *last = NULL;
    for (uint32_t at = 0, end; at < c->len; at = end) {
        end = gnext(c, at, c->len);
        uint32_t cp = cp_at(c, at), style = style_at(c, c->p0 + at);
        uint8_t kind = cp == '\t' ? TXT_RUN_TAB : txt_breakchar(cp) ? TXT_RUN_BREAK : TXT_RUN_TEXT;
        uint8_t script = 0, level = c->levels[at];
        uint32_t face = style * c->chain;
        if (kind == TXT_RUN_TEXT) {
            script = script_of(cp);
            int k = choose_font(c, style, at, end);
            if (k >= 0) face += (uint32_t)k;
            else if (last && last->kind == TXT_RUN_TEXT && c->l->faces[last->face].style == style)
                face = last->face; /* what shows nothing doesn't split a piece */
        }
        if (last && kind == TXT_RUN_TEXT && last->kind == TXT_RUN_TEXT && last->face == face &&
            last->level == level && (!script || !last->script || script == last->script) &&
            last->end - last->start < 2 * TXT_ITEM_BYTES &&
            !(last->end - last->start >= TXT_ITEM_BYTES && c->text[at - 1] == ' ')) {
            last->end = end;
            if (script) last->script = script;
            continue;
        }
        int e = GROW(c, c->items, c->cap_items, c->nitems, (uint64_t)c->nitems + 1);
        if (e) return e;
        last = &c->items[c->nitems++];
        *last = (item){ at, end, (uint16_t)face, script, level, kind };
    }
    return TXT_OK;
}

/* The widths of the clusters of every item, spread over their graphemes. */
static int estimate(ctx *c) {
    __builtin_memset(c->adv, 0, (size_t)c->len * sizeof *c->adv);
    for (uint32_t t = 0; t < c->nitems; t++) {
        const item *it = &c->items[t];
        if (it->kind != TXT_RUN_TEXT) continue;
        size_t n;
        int rtl = it->level & 1, e = shape(c, c->text + it->start, it->end - it->start, it->face, it->script, rtl, &n);
        if (e) return e;
        const txt_face *f = &c->l->faces[it->face];
        int64_t cum = 0;
        for (size_t i = 0; i < n;) { /* the glyph groups in the text's order */
            uint32_t cluster = c->glyphs[rtl ? n - 1 - i : i].cluster;
            int64_t before = cum;
            for (; i < n && c->glyphs[rtl ? n - 1 - i : i].cluster == cluster; i++)
                cum += c->glyphs[rtl ? n - 1 - i : i].x_advance;
            uint32_t from = it->start + cluster;
            uint32_t to = i < n ? it->start + c->glyphs[rtl ? n - 1 - i : i].cluster : it->end;
            int64_t width = (int64_t)to_px(cum, f->size, f->font->units_per_em) -
                            to_px(before, f->size, f->font->units_per_em);
            uint32_t count = 0;
            for (uint32_t g = from; g < to; g = gnext(c, g, to))
                count += (uint32_t)txt_shows(c->text, c->len, g, gnext(c, g, to));
            uint32_t k = 0;
            for (uint32_t g = from; g < to; g = gnext(c, g, to)) {
                if (!count) { /* a glyph for nothing that shows: the first gets it */
                    c->adv[g] = sat(width);
                    break;
                }
                if (!txt_shows(c->text, c->len, g, gnext(c, g, to))) continue;
                c->adv[g] = sat(width * (k + 1) / count - width * k / count);
                k++;
            }
        }
    }
    return TXT_OK;
}

/* ---- choosing where a line ends ---- */

/* The first stop past the pen that leaves a tab at least tab_min wide, so
 * that a text ending a hair before a stop doesn't get a tab of nothing. */
static int64_t next_stop(const ctx *c, int64_t pen) {
    if (c->tab <= 0) return pen;
    if (pen < 0) pen = 0;
    int64_t next = pen / c->tab + 1, least = (pen + c->tab_min + c->tab - 1) / c->tab;
    return (least > next ? least : next) * c->tab;
}

/* The line that takes a cluster too wide for it: that cluster and what
 * follows it without making the line any wider (hanging spaces, clusters
 * without width). */
static uint32_t forced(const ctx *c, uint32_t s, uint32_t h) {
    uint32_t end = gnext(c, s, h);
    int64_t width = 0; /* of the first cluster */
    for (uint32_t i = s; i < end; i++) width += c->adv[i];
    int64_t pen = width;
    for (; end < h; end = gnext(c, end, h)) {
        if (c->text[end] == '\t') pen = next_stop(c, pen);
        else if (hanging(cp_at(c, end))) pen += c->adv[end];
        else if (c->adv[end] || pen != width) break;
    }
    return end;
}

/* The end of the longest line from s, within the hard end h, that fits
 * `avail` by the estimate. words: prefer break opportunities. force: take a
 * cluster even when nothing fits. */
static uint32_t scan(const ctx *c, uint32_t s, uint32_t h, int64_t avail, int words, int force) {
    int64_t pen = 0, ink = 0;
    uint32_t p = s, fit = s, fit_cluster = s;
    while (p < h) {
        uint32_t g = gnext(c, p, h);
        if (c->text[p] == '\t') {
            pen = next_stop(c, pen);
        } else {
            for (uint32_t i = p; i < g; i++) pen += c->adv[i];
            if (!hanging(cp_at(c, p))) ink = pen;
        }
        p = g;
        if (ink > avail) break;
        fit_cluster = p;
        if (words && (c->brk[p] == TXT_BREAK_MAY || p == h)) fit = p;
    }
    if (p == h && ink <= avail) return h;
    if (fit > s) return fit;
    if (fit_cluster > s || !force) return fit_cluster;
    return forced(c, s, h);
}

/* Where [s, end) ends without what hangs. */
static uint32_t content_end(const ctx *c, uint32_t s, uint32_t end) {
    while (end > s) {
        uint32_t g = gprev(c, end, s);
        if (!hanging(cp_at(c, g))) break;
        end = g;
    }
    return end;
}

/* For a line whose content ends at `t`: the longest end that makes the
 * content narrower (dropping only clusters without width changes nothing),
 * or s. */
static uint32_t narrower(const ctx *c, uint32_t s, uint32_t t) {
    uint32_t end = t, content = t, from = t;
    int64_t removed = 0; /* width of [from, t) */
    while (end > s && removed <= 0) {
        end = gprev(c, end, s);
        if (end < content) content = content_end(c, s, end);
        while (from > content) { /* a tab's width isn't in adv */
            from--;
            removed += c->adv[from] + (c->text[from] == '\t');
        }
    }
    return end;
}

/* The next shorter line: narrower, moved back to a break opportunity if there
 * is one. 0 if there is none. */
static uint32_t shorter(const ctx *c, uint32_t s, uint32_t t) {
    uint32_t end = narrower(c, s, t);
    if (end <= s) return 0;
    for (uint32_t q = end; q > s; q--)
        if (c->brk[q] == TXT_BREAK_MAY && gstart(c, q)) return q;
    return end;
}

/* ---- making a line ---- */

static int add_run(ctx *c, const txt_run *run) {
    txt_layout *l = c->l;
    int e = GROW(c, l->runs, l->cap_runs, l->nruns, (uint64_t)l->nruns + 1);
    if (!e) l->runs[l->nruns++] = *run;
    return e;
}

static int room_for_glyphs(ctx *c, size_t n) {
    txt_layout *l = c->l;
    if ((uint64_t)l->nglyphs + n > (uint64_t)TXT_MAX_GROWTH * l->len + TXT_GROWTH_SLACK) return TXT_ELIMIT;
    return GROW(c, l->glyphs, l->cap_glyphs, l->nglyphs, (uint64_t)l->nglyphs + n);
}

/* One piece [a, b) of an item, shaped alone. Glyph y is from the baseline. */
static int piece(ctx *c, const item *it, uint32_t a, uint32_t b, uint8_t level) {
    txt_layout *l = c->l;
    txt_run run = { .start = c->p0 + a, .end = c->p0 + b, .first_glyph = l->nglyphs, .face = it->face,
                    .level = level, .kind = it->kind };
    if (it->kind == TXT_RUN_TEXT) {
        size_t n;
        int e = shape(c, c->text + a, b - a, it->face, it->script, level & 1, &n);
        if (!e) e = room_for_glyphs(c, n);
        if (e) return e;
        const txt_face *f = &l->faces[it->face];
        uint32_t upem = f->font->units_per_em;
        int64_t cum = 0;
        for (size_t i = 0; i < n; i++) {
            const txt_glyph *g = &c->glyphs[i];
            int32_t pen = to_px(cum, f->size, upem);
            l->glyphs[l->nglyphs++] = (txt_placed){
                g->glyph, c->p0 + a + g->cluster, pen,
                sat((int64_t)pen + to_px(g->x_offset, f->size, upem)), -to_px(g->y_offset, f->size, upem) };
            cum += g->x_advance;
        }
        run.nglyphs = (uint32_t)n;
        run.width = to_px(cum, f->size, upem);
    }
    return add_run(c, &run);
}

static int add_dots(ctx *c, const dots *d, uint32_t face, uint32_t at) {
    txt_layout *l = c->l;
    int e = room_for_glyphs(c, d->n);
    if (e) return e;
    txt_run run = { .start = c->p0 + at, .end = c->p0 + at, .first_glyph = l->nglyphs, .nglyphs = d->n,
                    .width = d->width, .face = (uint16_t)face, .level = (uint8_t)c->base, .kind = TXT_RUN_ELLIPSIS };
    for (uint32_t i = 0; i < d->n; i++)
        l->glyphs[l->nglyphs++] = (txt_placed){ d->glyph[i], c->p0 + at, d->pen[i], d->x[i], d->y[i] };
    return add_run(c, &run);
}

/* The pieces of [a, b), one level, left to right. */
static int level_run(ctx *c, uint32_t a, uint32_t b, uint8_t level) {
    uint32_t lo = 0, hi = c->nitems; /* the first item that ends after a */
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (c->items[mid].end <= a) lo = mid + 1;
        else hi = mid;
    }
    uint32_t last = lo;
    while (last < c->nitems && c->items[last].start < b) last++;
    for (uint32_t k = 0; k < last - lo; k++) {
        const item *it = &c->items[level & 1 ? last - 1 - k : lo + k];
        int e = piece(c, it, umax(a, it->start), umin(b, it->end), level);
        if (e) return e;
    }
    return TXT_OK;
}

static int body(ctx *c, uint32_t s, uint32_t end) {
    if (c->ltr) return end > s ? level_run(c, s, end, 0) : TXT_OK;
    size_t n = txt_bidi_line(c->text, c->len, c->base, c->levels, s, end, NULL, 0);
    int e = GROW(c, c->bidi, c->cap_bidi, 0, (uint64_t)n);
    if (e) return e;
    txt_bidi_line(c->text, c->len, c->base, c->levels, s, end, c->bidi, c->cap_bidi);
    for (size_t i = 0; i < n && !e; i++) {
        /* a cluster goes where its first byte goes */
        uint32_t a = gceil(c, c->bidi[i].start, end), b = gceil(c, c->bidi[i].end, end);
        if (a < b) e = level_run(c, a, b, c->bidi[i].level);
    }
    return e;
}

/* ---- ink bounds ---- */

static int32_t in_units(float v) {
    const float most = 1 << 29;
    return v > most ? 1 << 29 : v < -most ? -(1 << 29) : (int32_t)v;
}

/* The glyph's box: 1, or 0 when it isn't known (no steps left), or
 * TXT_ENOMEM. A glyph that can't be drawn gets its origin alone, so that a
 * draw which shows that place finds out and says so. */
static int box_of(ctx *c, uint32_t face, uint32_t glyph, glyph_box *out) {
    uint32_t key = (face << 16 | glyph) + 1;
    glyph_box *slot = &c->boxes[(key * 2654435761u) >> 20]; /* BOX_SLOTS is 2^12 */
    if (slot->key == key) {
        *out = *slot;
        return 1;
    }
    if (!c->ink_left || !c->read_left) return 0;
    const txt_face *f = &c->l->faces[face];
    gfx_path_reset(&c->path);
    uint32_t decoded;
    int e = txt_outline_budget(f->font, &f->in, glyph, 1.0f, 0.0f, 0.0f, &c->path, &c->ink_left, &decoded);
    if (e == TXT_ENOMEM) return e;
    /* paid for also when nothing is drawn: the table of boxes is direct
     * mapped, so a glyph can be read at every one of its places */
    c->l->decoded += decoded;
    c->read_left -= decoded < c->read_left ? decoded : c->read_left;
    if (e && !c->ink_left) return 0;
    glyph_box b = { key, e ? 0 : 1, 0, 0, 0 };
    for (uint32_t i = 0; !e && i < c->path.npts; i++) {
        gfx_point p = c->path.pts[i];
        int32_t x0 = in_units(gfx_floorf(p.x)), y0 = in_units(gfx_floorf(p.y));
        int32_t x1 = in_units(gfx_ceilf(p.x)), y1 = in_units(gfx_ceilf(p.y));
        if (!i) b = (glyph_box){ key, x0, y0, x1, y1 };
        if (x0 < b.x0) b.x0 = x0;
        if (y0 < b.y0) b.y0 = y0;
        if (x1 > b.x1) b.x1 = x1;
        if (y1 > b.y1) b.y1 = y1;
    }
    *slot = b;
    *out = b;
    return 1;
}

static int64_t floor_div(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* Sets the run's ink box and reach from its placed glyphs. */
static int ink_of(ctx *c, txt_run *r) {
    const txt_face *f = &c->l->faces[r->face];
    int64_t x0 = TXT_COORD_MAX, y0 = TXT_COORD_MAX, x1 = -TXT_COORD_MAX, y1 = -TXT_COORD_MAX;
    int64_t left = 0, right = 0, upem = f->font->units_per_em;
    for (uint32_t i = r->first_glyph; i < r->first_glyph + r->nglyphs; i++) {
        const txt_placed *g = &c->l->glyphs[i];
        glyph_box b;
        int known = box_of(c, r->face, g->glyph < f->font->num_glyphs ? g->glyph : 0, &b);
        if (known < 0) return known;
        if (!known) {
            x0 = y0 = -TXT_COORD_MAX, x1 = y1 = left = right = TXT_COORD_MAX;
            break;
        }
        if (b.x0 > b.x1) continue;
        int64_t bx0 = floor_div((int64_t)b.x0 * f->size, upem), by0 = floor_div((int64_t)b.y0 * f->size, upem);
        int64_t bx1 = -floor_div(-(int64_t)b.x1 * f->size, upem), by1 = -floor_div(-(int64_t)b.y1 * f->size, upem);
        if (g->x + bx0 < x0) x0 = g->x + bx0;
        if (g->y + by0 < y0) y0 = g->y + by0;
        if (g->x + bx1 > x1) x1 = g->x + bx1;
        if (g->y + by1 > y1) y1 = g->y + by1;
        if (-bx0 > left) left = -bx0;
        if (bx1 > right) right = bx1;
    }
    r->ink_x0 = sat(x0), r->ink_y0 = sat(y0), r->ink_x1 = sat(x1), r->ink_y1 = sat(y1);
    r->reach_left = sat(left), r->reach_right = sat(right);
    return TXT_OK;
}

/* The advance of glyph i of a run. */
static int64_t advance_of(const txt_layout *l, const txt_run *r, uint32_t i) {
    uint32_t end = r->first_glyph + r->nglyphs;
    return (int64_t)(i + 1 < end ? l->glyphs[i + 1].pen : r->width) - l->glyphs[i].pen;
}

/* Appends the line [s, end) with its content [s, t) and, if d, an ellipsis
 * in face `dface` after it. Positions are from the content's left edge; the
 * alignment moves them later. *ink: the content's width. */
static int line(ctx *c, uint32_t s, uint32_t end, uint32_t t, const dots *d, uint32_t dface, int64_t *ink) {
    txt_layout *l = c->l;
    uint32_t first = l->nruns;
    int e = TXT_OK;
    if (d && c->base) e = add_dots(c, d, dface, t);
    if (!e) e = body(c, s, d ? t : end);
    if (!e && d && !c->base) e = add_dots(c, d, dface, t);
    if (!e) e = GROW(c, l->lines, l->cap_lines, l->nlines, (uint64_t)l->nlines + 1);
    if (e) return e;
    uint32_t nruns = l->nruns - first;
    c->line_bytes += (d ? t : end) - s; /* what was shaped */

    /* tab widths, from the start side: a tab is at the paragraph's level, so
     * everything on that side of it comes before it in the text */
    int64_t total = 0, hang = 0;
    for (uint32_t k = 0; k < nruns; k++) {
        txt_run *r = &l->runs[first + (c->base ? nruns - 1 - k : k)];
        if (r->kind == TXT_RUN_TAB) r->width = sat(next_stop(c, total) - total);
        total += r->width;
    }
    uint32_t from = c->p0 + t;
    for (uint32_t k = first; k < l->nruns; k++) {
        const txt_run *r = &l->runs[k];
        if (r->kind == TXT_RUN_ELLIPSIS || r->end <= from) continue;
        if (r->kind == TXT_RUN_TAB) hang += r->width;
        for (uint32_t i = r->first_glyph; i < r->first_glyph + r->nglyphs; i++)
            if (l->glyphs[i].cluster >= from) hang += advance_of(l, r, i);
    }
    *ink = total - hang;

    /* at least as high as the style the line starts with (the empty line
     * after a last break: the style the text ended with) */
    size_t at = (size_t)c->p0 + s;
    if (at >= l->len && l->len) at = l->len - 1;
    const txt_face *own = &l->faces[style_at(c, (uint32_t)at) * c->chain];
    int32_t asc = own->ascent, desc = own->descent, gap = own->gap;
    for (uint32_t k = first; k < l->nruns; k++) {
        const txt_face *f = &l->faces[l->runs[k].face];
        if (f->ascent > asc) asc = f->ascent;
        if (f->descent > desc) desc = f->descent;
        if (f->gap > gap) gap = f->gap;
    }
    txt_line *ln = &l->lines[l->nlines++];
    *ln = (txt_line){ c->p0 + s, c->p0 + end, c->p0 + t, first, nruns, 0, sat(*ink < 0 ? 0 : *ink),
                      l->height, 0, sat((int64_t)asc + desc + gap), (uint8_t)c->base, d != NULL };
    ln->baseline = sat((int64_t)ln->top + gap / 2 / 64 * 64 + asc);
    l->height = sat((int64_t)l->height + ln->height);

    int64_t x = c->base ? -hang : 0; /* what hangs is on the left of RTL text */
    for (uint32_t k = first; k < l->nruns; k++) {
        txt_run *r = &l->runs[k];
        r->x = sat(x);
        for (uint32_t i = r->first_glyph; i < r->first_glyph + r->nglyphs; i++) {
            l->glyphs[i].pen = sat(x + l->glyphs[i].pen);
            l->glyphs[i].x = sat(x + l->glyphs[i].x);
            l->glyphs[i].y = sat((int64_t)ln->baseline + l->glyphs[i].y);
        }
        x += r->width;
        if ((e = ink_of(c, r))) return e;
    }
    return TXT_OK;
}

typedef struct { uint32_t nlines, nruns, nglyphs; int32_t height; } mark;
static mark here(const txt_layout *l) { return (mark){ l->nlines, l->nruns, l->nglyphs, l->height }; }
static void back(txt_layout *l, mark m) { l->nlines = m.nlines, l->nruns = m.nruns, l->nglyphs = m.nglyphs, l->height = m.height; }

/* Whether there is budget left to shape a line again. */
static int again(const ctx *c) { return c->line_bytes <= 2 * (uint64_t)c->l->len + 4096; }

/* The ellipsis in a style: U+2026 from the first font that has it, else
 * three full stops, else the style's missing glyph. */
static int ellipsis_for(ctx *c, uint32_t style, const dots **d, uint32_t *face) {
    static const char one[] = "\xe2\x80\xa6", three[] = "...";
    const char *text = NULL;
    uint32_t k;
    for (k = 0; k < c->chain && !text; k++)
        if (txt_glyph_index(chain_font(c, style, k), 0x2026)) text = one;
    if (!text)
        for (k = 0; k < c->chain && !text; k++)
            if (txt_glyph_index(chain_font(c, style, k), '.')) text = three;
    k = text ? k - 1 : 0;
    if (!text) text = one;
    *face = style * c->chain + k;
    dots *out = &c->dots[*face * 2 + (uint32_t)c->base];
    *d = out;
    if (out->ready) return TXT_OK;
    size_t n;
    int e = shape(c, text, 3, *face, 0, c->base, &n);
    if (e) return e;
    const txt_face *f = &c->l->faces[*face];
    uint32_t upem = f->font->units_per_em;
    int64_t cum = 0;
    out->n = (uint8_t)(n < DOTS_MAX ? n : DOTS_MAX);
    for (uint32_t i = 0; i < out->n; i++) {
        const txt_glyph *g = &c->glyphs[i];
        out->glyph[i] = g->glyph;
        out->pen[i] = to_px(cum, f->size, upem);
        out->x[i] = sat((int64_t)out->pen[i] + to_px(g->x_offset, f->size, upem));
        out->y[i] = -to_px(g->y_offset, f->size, upem);
        cum += g->x_advance;
    }
    out->width = to_px(cum, f->size, upem);
    out->ready = 1;
    return TXT_OK;
}

/* Whose style the ellipsis after [s, cut) takes: the last cluster with a
 * width, else the first. */
static uint32_t dots_at(const ctx *c, uint32_t s, uint32_t cut) {
    while (cut > s) {
        cut = gprev(c, cut, s);
        if (c->adv[cut]) return cut;
    }
    return s;
}

/* The longest end of a line from s, within the hard end h, that fits `avail`
 * by the estimate together with the ellipsis it would then get. The ellipsis
 * takes the style of what comes before it, so its width changes along the
 * line, and one that doesn't fit here may fit further on: every end is tried,
 * until the content alone is too wide. *cut: after a cluster that doesn't
 * hang, or s. */
static int cut_scan(ctx *c, uint32_t s, uint32_t h, int64_t avail, uint32_t *cut) {
    int64_t pen = 0;
    uint32_t styled = s;              /* dots_at() of the end being tried */
    uint32_t style = UINT32_MAX;      /* whose ellipsis `width` is of */
    int32_t width = 0;
    *cut = s;
    for (uint32_t p = s, g; p < h; p = g) {
        g = gnext(c, p, h);
        if (c->text[p] == '\t')
            pen = next_stop(c, pen);
        else
            for (uint32_t i = p; i < g; i++) pen += c->adv[i];
        if (c->adv[p]) styled = p;
        if (hanging(cp_at(c, p))) continue; /* no line ends after it */
        if (pen > avail + SLACK) break;
        uint32_t now = style_at(c, c->p0 + styled);
        if (now != style) {
            const dots *d;
            uint32_t face;
            int e = ellipsis_for(c, now, &d, &face);
            if (e) return e;
            style = now;
            width = d->width;
        }
        if (pen <= avail - width + SLACK) *cut = g;
    }
    return TXT_OK;
}

/* The line from s cut short, with an ellipsis; h: its hard end. */
static int cut_line(ctx *c, uint32_t s, uint32_t h, int64_t avail) {
    const dots *d;
    uint32_t face, cut;
    int e = TXT_OK;
    if (c->p->width != TXT_NO_WIDTH) e = cut_scan(c, s, h, avail, &cut);
    else cut = content_end(c, s, h);
    if (e) return e;
    mark m = here(c->l);
    for (int k = 0;; k++) {
        /* the style of what comes before the ellipsis */
        e = ellipsis_for(c, style_at(c, c->p0 + dots_at(c, s, cut)), &d, &face);
        int64_t ink;
        if (!e) e = line(c, s, h, cut, d, face, &ink);
        if (e || ink <= avail || cut == s || k == TXT_MAX_BACKOFF || !again(c)) break;
        cut = content_end(c, s, narrower(c, s, cut));
        back(c->l, m);
    }
    c->l->truncated = 1;
    return e;
}

/* The lines of the current paragraph. *stop: max_lines is reached. */
static int lines(ctx *c, int *stop) {
    const txt_paragraph *p = c->p;
    txt_layout *l = c->l;
    int wraps = p->wrap && p->width != TXT_NO_WIDTH;
    int64_t avail = p->width == TXT_NO_WIDTH ? INT64_MAX / 4 : p->width;
    uint32_t h = 0;
    for (uint32_t s = 0; s < c->len;) {
        if (h <= s) /* the next place a line must end */
            for (h = s + 1; h < c->len && c->brk[h] != TXT_BREAK_MUST; h++) {}
        /* a line that reaches max_lines with text left over ends it all */
        int last = p->max_lines && l->nlines + 1 == p->max_lines;
        uint32_t end = wraps ? scan(c, s, h, avail + SLACK, 1, 1) : h;
        mark m = here(l);
        int64_t ink;
        int e = line(c, s, end, content_end(c, s, end), NULL, 0, &ink);
        for (int k = 0; !e && wraps && ink > avail && k < TXT_MAX_BACKOFF && again(c); k++) {
            uint32_t q = shorter(c, s, content_end(c, s, end)); /* less content, not just less space */
            if (!q) q = forced(c, s, h); /* one cluster too wide by less than the slack */
            if (q == end) break;
            end = q;
            back(l, m);
            e = line(c, s, end, content_end(c, s, end), NULL, 0, &ink);
        }
        if (e) return e;
        int cut = last && c->p0 + end < l->len;
        if (p->ellipsis && (cut || (!wraps && ink > avail))) {
            back(l, m);
            if ((e = cut_line(c, s, h, avail))) return e;
            if (!wraps) end = h;
            if (cut) l->lines[l->nlines - 1].end = (uint32_t)l->len;
        } else if (cut) {
            l->truncated = 1;
        }
        if (cut) {
            *stop = 1;
            break;
        }
        s = end;
    }
    return TXT_OK;
}

/* ---- the whole text ---- */

static int check(const txt_paragraph *p) {
    if (!p->text && p->len) return TXT_EINVAL;
    if (!p->styles || !p->nstyles || p->nstyles > TXT_MAX_STYLES) return TXT_EINVAL;
    for (uint32_t i = 0; i < p->nstyles; i++) {
        const txt_style *s = &p->styles[i];
        if (!s->font || !s->size || s->size > TXT_MAX_SIZE || (!s->features && s->nfeatures)) return TXT_EINVAL;
    }
    if (p->nfallback > TXT_MAX_FALLBACK || (p->nfallback && !p->fallback)) return TXT_EINVAL;
    for (uint32_t i = 0; i < p->nfallback; i++)
        if (!p->fallback[i]) return TXT_EINVAL;
    if (p->nspans > TXT_MAX_SPANS || (p->nspans && !p->spans)) return TXT_EINVAL;
    for (uint32_t i = 0; i < p->nspans; i++)
        if (p->spans[i].style >= p->nstyles ||
            (i ? p->spans[i].start <= p->spans[i - 1].start : p->spans[i].start != 0))
            return TXT_EINVAL;
    if (p->width != TXT_NO_WIDTH && (p->width < 0 || p->width > TXT_MAX_WIDTH)) return TXT_EINVAL;
    if (p->tab < 0 || (unsigned)p->align > TXT_ALIGN_CENTRE || (unsigned)p->direction > TXT_DIR_AUTO)
        return TXT_EINVAL;
    return p->len > TXT_MAX_TEXT ? TXT_ELIMIT : TXT_OK;
}

/* A line with no text of its own: the empty text, or after a last break. */
static int empty_line(ctx *c) {
    c->text = c->p->text;
    c->p0 = (uint32_t)c->l->len;
    c->len = 0;
    c->base = c->p->direction == TXT_DIR_RTL;
    c->ltr = 1;
    int64_t ink;
    return line(c, 0, 0, 0, NULL, 0, &ink);
}

static void align(ctx *c) {
    txt_layout *l = c->l;
    for (uint32_t i = 0; i < l->nlines; i++)
        if (l->lines[i].width > l->width) l->width = l->lines[i].width;
    int64_t box = c->p->width != TXT_NO_WIDTH ? c->p->width : l->width;
    for (uint32_t i = 0; i < l->nlines; i++) {
        txt_line *ln = &l->lines[i];
        int64_t free = box - ln->width, x = ln->rtl ? free : 0;
        if (free >= 0 && c->p->align == TXT_ALIGN_END) x = ln->rtl ? 0 : free;
        if (free >= 0 && c->p->align == TXT_ALIGN_CENTRE) x = free / 2;
        ln->x = sat(x);
        for (uint32_t k = ln->first_run; k < ln->first_run + ln->nruns; k++) {
            txt_run *r = &l->runs[k];
            r->x = sat((int64_t)r->x + x);
            r->ink_x0 = sat((int64_t)r->ink_x0 + x);
            r->ink_x1 = sat((int64_t)r->ink_x1 + x);
            for (uint32_t g = r->first_glyph; g < r->first_glyph + r->nglyphs; g++) {
                l->glyphs[g].pen = sat((int64_t)l->glyphs[g].pen + x);
                l->glyphs[g].x = sat((int64_t)l->glyphs[g].x + x);
            }
        }
    }
}

static int layout(ctx *c) {
    const txt_paragraph *p = c->p;
    txt_layout *l = c->l;
    size_t len = l->len;

    l->nfaces = p->nstyles * c->chain;
    l->faces = get(c->al, l->nfaces * sizeof *l->faces);
    size_t bits = len / 8 + 1;
    l->graphemes = get(c->al, 3 * bits);
    c->plans = get(c->al, (size_t)l->nfaces * NSCRIPTS * 2 * sizeof *c->plans);
    c->dots = get(c->al, (size_t)l->nfaces * 2 * sizeof *c->dots);
    c->shared = get(c->al, sizeof *c->shared);
    c->boxes = get(c->al, BOX_SLOTS * sizeof *c->boxes);
    if (c->boxes) __builtin_memset(c->boxes, 0, BOX_SLOTS * sizeof *c->boxes);
    c->ink_left = c->read_left = TXT_INK_WORK_BASE + (uint64_t)TXT_INK_WORK_PER_BYTE * len;
    gfx_path_init(&c->path, c->al);
    if (c->shared) {
        __builtin_memset(c->shared, 0, sizeof *c->shared);
        c->shared->left = TXT_LAYOUT_STEPS_BASE + (uint64_t)TXT_LAYOUT_STEPS_PER_BYTE * len;
    }
    if (c->plans) __builtin_memset(c->plans, 0, (size_t)l->nfaces * NSCRIPTS * 2 * sizeof *c->plans);
    if (c->dots) __builtin_memset(c->dots, 0, (size_t)l->nfaces * 2 * sizeof *c->dots);
    if (!l->faces || !l->graphemes || !c->plans || !c->dots || !c->shared || !c->boxes) return TXT_ENOMEM;
    make_faces(c);
    l->shows = l->graphemes + bits;
    l->breaks = l->shows + bits;
    __builtin_memset(l->graphemes, 0, 3 * bits);
    for (size_t at = 0, end; at < len; at = end) {
        end = txt_next_grapheme(p->text, len, at);
        uint32_t cp;
        txt_utf8_next(p->text, len, at, &cp);
        uint8_t bit = (uint8_t)(1u << (at % 8));
        l->graphemes[at / 8] |= bit;
        if (txt_shows(p->text, len, at, end)) l->shows[at / 8] |= bit;
        if (txt_breakchar(cp)) l->breaks[at / 8] |= bit;
    }
    l->graphemes[len / 8] |= (uint8_t)(1u << (len % 8));

    { /* the first style's space: eight make a tab, half is a tab's least */
        const txt_face *f = &l->faces[style_at(c, 0) * c->chain];
        uint32_t glyph = txt_glyph_index(f->font, ' ');
        int64_t space = to_px((int64_t)txt_advance_at(f->font, &f->in, glyph) * 64, f->size, f->font->units_per_em);
        c->tab = p->tab ? p->tab : 8 * space;
        c->tab_min = space / 2;
    }

    size_t most = 0;
    for (size_t at = 0, end; at < len; at = end) {
        end = txt_bidi_paragraph(p->text, len, at);
        if (end - at > most) most = end - at;
    }
    c->brk = get(c->al, most + 1);
    c->levels = get(c->al, most);
    c->adv = get(c->al, most * sizeof *c->adv);
    if (!c->brk || !c->levels || !c->adv) return TXT_ENOMEM;

    int stop = 0;
    for (size_t at = 0, end; at < len && !stop; at = end) {
        end = txt_bidi_paragraph(p->text, len, at);
        c->text = p->text + at;
        c->p0 = (uint32_t)at;
        c->len = (uint32_t)(end - at);
        txt_linebreaks(c->text, c->len, c->brk);
        c->ltr = txt_bidi_is_ltr(c->text, c->len, p->direction);
        if (c->ltr) {
            c->base = 0;
            __builtin_memset(c->levels, 0, c->len);
        } else {
            if (!c->work && !(c->work = get(c->al, TXT_BIDI_WORK_WORDS(most) * sizeof *c->work))) return TXT_ENOMEM;
            c->base = txt_bidi_levels(c->text, c->len, p->direction, c->levels, c->work);
            for (uint32_t i = 1; i < c->len; i++) /* one level a cluster */
                if (!gstart(c, i)) c->levels[i] = c->levels[i - 1];
        }
        int e = itemise(c);
        if (!e) e = estimate(c);
        if (!e) e = lines(c, &stop);
        if (e) return e;
    }

    int broken = 0; /* does the text end with a line break? */
    if (len) {
        size_t last = len - 1;
        while (last && !txt_gstart(l->graphemes, last)) last--;
        broken = txt_gstart(l->breaks, last);
    }
    if (!len || (broken && !stop && !(p->max_lines && l->nlines >= p->max_lines))) {
        int e = empty_line(c);
        if (e) return e;
    }
    align(c);
    return TXT_OK;
}

void txt_layout_free(txt_layout *l) {
    if (!l || !l->al.free) return;
    put(&l->al, l->lines);
    put(&l->al, l->runs);
    put(&l->al, l->glyphs);
    put(&l->al, l->faces);
    put(&l->al, l->graphemes);
    __builtin_memset(l, 0, sizeof *l);
}

int txt_layout_make(txt_layout *l, const txt_paragraph *p, const gfx_allocator *al) {
    if (!l) return TXT_EINVAL;
    __builtin_memset(l, 0, sizeof *l);
    if (!p || !al || !al->alloc || !al->free) return TXT_EINVAL;
    int e = check(p);
    if (e) return e;
    l->al = *al;
    l->len = p->len;
    ctx c;
    __builtin_memset(&c, 0, sizeof c);
    c.l = l;
    c.p = p;
    c.al = al;
    c.chain = 1 + p->nfallback;
    e = layout(&c);
    if (c.plans)
        for (uint32_t i = 0; i < l->nfaces * NSCRIPTS * 2; i++) put(al, c.plans[i]);
    put(al, c.plans);
    put(al, c.dots);
    put(al, c.shared);
    put(al, c.boxes);
    if (c.path.al.alloc) gfx_path_free(&c.path);
    put(al, c.brk);
    put(al, c.levels);
    put(al, c.work);
    put(al, c.adv);
    put(al, c.items);
    put(al, c.bidi);
    put(al, c.glyphs);
    if (e) txt_layout_free(l);
    return e;
}
