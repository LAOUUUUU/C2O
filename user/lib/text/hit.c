/* c2o-text T6: hit testing, the caret and selection rectangles of a layout.
 * Our own code; see layout.h.
 *
 * Every run is seen as a row of boxes, one a grapheme cluster: a cluster the
 * shaper made of several graphemes (a ligature) is shared between them in
 * equal parts. In a run at an odd level the text goes from right to left.
 * No memory is allocated; a query is linear in the line it lands on (a
 * selection: in the lines it covers). */
#include "layout.h"
#include "internal.h"

typedef struct {
    uint32_t g0, g1;   /* bytes; an ellipsis: both where the text is cut */
    int32_t x0, x1;    /* left and right */
    const txt_run *run;
} box;

typedef void (*visit)(void *arg, const box *b);

static uint32_t gnext(const txt_layout *l, uint32_t at, uint32_t end) {
    for (at++; at < end && !txt_gstart(l->graphemes, at); at++) {}
    return at < end ? at : end;
}

/* A run's right edge, saturated like every position. */
static int32_t edge(const txt_run *r) {
    int64_t v = (int64_t)r->x + r->width;
    return v > TXT_COORD_MAX ? TXT_COORD_MAX : v < -TXT_COORD_MAX ? -TXT_COORD_MAX : (int32_t)v;
}

/* The boxes of the graphemes of [from, to), sharing [x0, x1] in the run's
 * direction. One that shows nothing gets no width. */
static void share(const txt_layout *l, const txt_run *r, uint32_t from, uint32_t to, int32_t x0, int32_t x1,
                  visit fn, void *arg) {
    uint32_t count = 0;
    for (uint32_t g = from; g < to; g = gnext(l, g, to))
        count += (uint32_t)txt_gstart(l->shows, g);
    int64_t width = (int64_t)x1 - x0;
    uint32_t k = 0;
    for (uint32_t g = from; g < to; g = gnext(l, g, to)) {
        uint32_t shows = (uint32_t)txt_gstart(l->shows, g);
        if (!count) shows = g == from; /* a glyph for nothing that shows */
        uint32_t of = count ? count : 1;
        int32_t a = (int32_t)(width * k / of), b = (int32_t)(width * (k + shows) / of);
        box bx = { g, gnext(l, g, to), r->level & 1 ? x1 - b : x0 + a, r->level & 1 ? x1 - a : x0 + b, r };
        fn(arg, &bx);
        k += shows;
    }
}

/* Calls fn for every box of the run, in the text's order. */
static void run_boxes(const txt_layout *l, const txt_run *r, visit fn, void *arg) {
    if (r->kind != TXT_RUN_TEXT) {
        box b = { r->start, r->end, r->x, edge(r), r };
        fn(arg, &b);
        return;
    }
    int rtl = r->level & 1;
    uint32_t n = r->nglyphs, pos = r->start;
    const txt_placed *g = l->glyphs + r->first_glyph;
    int32_t right = edge(r);
    for (uint32_t i = 0; i < n;) {
        uint32_t cluster = g[rtl ? n - 1 - i : i].cluster, j = i;
        while (j < n && g[rtl ? n - 1 - j : j].cluster == cluster) j++;
        uint32_t next = j < n ? g[rtl ? n - 1 - j : j].cluster : r->end;
        /* the group's glyphs are [lo, hi) from the left */
        uint32_t lo = rtl ? n - j : i, hi = rtl ? n - i : j;
        int32_t x0 = g[lo].pen, x1 = hi < n ? g[hi].pen : right;
        if (cluster < pos) cluster = pos;
        if (next < cluster) next = cluster;
        if (pos < cluster) /* what shows nothing before the first glyph */
            share(l, r, pos, cluster, rtl ? right : r->x, rtl ? right : r->x, fn, arg);
        share(l, r, cluster, next, x0, x1, fn, arg);
        pos = next;
        i = j;
    }
    if (pos < r->end) share(l, r, pos, r->end, rtl ? r->x : right, rtl ? r->x : right, fn, arg);
}

static void line_boxes(const txt_layout *l, const txt_line *ln, visit fn, void *arg) {
    for (uint32_t k = ln->first_run; k < ln->first_run + ln->nruns; k++) run_boxes(l, &l->runs[k], fn, arg);
}

/* ---- hit testing ---- */

typedef struct { int32_t x; int64_t distance; box best; int found; } nearest;

static void near_box(void *arg, const box *b) {
    nearest *n = arg;
    if (b->run->kind == TXT_RUN_BREAK || b->x1 <= b->x0) return;
    int64_t d = n->x < b->x0 ? (int64_t)b->x0 - n->x : n->x >= b->x1 ? (int64_t)n->x - b->x1 + 1 : 0;
    if (!n->found || d < n->distance) n->distance = d, n->best = *b, n->found = 1;
}

/* The line at height y. */
static const txt_line *line_at(const txt_layout *l, int32_t y) {
    uint32_t lo = 0, hi = l->nlines;
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (l->lines[mid].top <= y) lo = mid;
        else hi = mid;
    }
    return &l->lines[lo];
}

txt_position txt_layout_hit(const txt_layout *l, int32_t x, int32_t y) {
    if (!l || !l->nlines) return (txt_position){ 0, 0 };
    const txt_line *ln = line_at(l, y);
    nearest n = { x, 0, { 0, 0, 0, 0, NULL }, 0 };
    line_boxes(l, ln, near_box, &n);
    if (!n.found) { /* a line with nothing but its break, or nothing */
        for (uint32_t k = ln->first_run; k < ln->first_run + ln->nruns; k++)
            if (l->runs[k].kind == TXT_RUN_BREAK) return (txt_position){ l->runs[k].start, 0 };
        return (txt_position){ ln->start, 0 };
    }
    const box *b = &n.best;
    if (b->run->kind == TXT_RUN_ELLIPSIS) return (txt_position){ b->g0, 0 };
    int left = x < b->x0 + (b->x1 - b->x0) / 2;
    if (b->run->level & 1) return left ? (txt_position){ b->g1, 1 } : (txt_position){ b->g0, 0 };
    return left ? (txt_position){ b->g0, 0 } : (txt_position){ b->g1, 1 };
}

/* ---- the caret ---- */

typedef struct {
    uint32_t at;
    box found, last;  /* the box of `at`; the line's last one in the text */
    int has, has_last, dots;
    box ellipsis;
} finder;

static void find_box(void *arg, const box *b) {
    finder *f = arg;
    if (b->run->kind == TXT_RUN_ELLIPSIS) {
        f->ellipsis = *b, f->dots = 1;
        return;
    }
    if (b->g0 <= f->at && f->at < b->g1) f->found = *b, f->has = 1;
    if (b->run->kind != TXT_RUN_BREAK && (!f->has_last || b->g0 >= f->last.g0)) f->last = *b, f->has_last = 1;
}

/* The line that holds byte `at`, or the last one. */
static uint32_t line_of(const txt_layout *l, uint32_t at) {
    uint32_t lo = 0, hi = l->nlines;
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (l->lines[mid].start <= at) lo = mid;
        else hi = mid;
    }
    return lo;
}

static int32_t leading(const box *b) { return b->run->level & 1 ? b->x1 : b->x0; }
static int32_t trailing(const box *b) { return b->run->level & 1 ? b->x0 : b->x1; }

static void set_caret(const txt_layout *l, uint32_t line, int32_t x, txt_caret *out) {
    out->x = x;
    out->line = line;
    out->top = l->lines[line].top;
    out->height = l->lines[line].height;
}

int txt_layout_caret(const txt_layout *l, txt_position pos, txt_caret *out) {
    if (!l || !l->nlines || !out) return TXT_EINVAL;
    uint32_t at = pos.offset > l->len ? (uint32_t)l->len : pos.offset;
    while (at && at < l->len && !txt_gstart(l->graphemes, at)) at--;

    if (pos.upstream && at) { /* after the character before */
        uint32_t before = at - 1;
        while (before && !txt_gstart(l->graphemes, before)) before--;
        if (!txt_gstart(l->breaks, before)) {
            uint32_t i = line_of(l, before);
            finder f = { .at = before };
            line_boxes(l, &l->lines[i], find_box, &f);
            if (f.has) {
                set_caret(l, i, trailing(&f.found), out);
                return TXT_OK;
            }
        }
    }
    uint32_t i = line_of(l, at);
    const txt_line *ln = &l->lines[i];
    finder f = { .at = at };
    line_boxes(l, ln, find_box, &f);
    if (f.has) set_caret(l, i, leading(&f.found), out);
    else if (f.dots && at >= ln->content) set_caret(l, i, leading(&f.ellipsis), out); /* hidden by it */
    else if (f.has_last) set_caret(l, i, trailing(&f.last), out);                     /* at or past the end */
    else set_caret(l, i, ln->x, out);                                                 /* an empty line */
    return TXT_OK;
}

/* ---- selection ---- */

typedef struct {
    uint32_t from, to;
    const txt_line *line;
    int32_t lo, hi;    /* of one run; lo >= hi: none */
} span;

static void select_box(void *arg, const box *b) {
    span *s = arg;
    int in = b->run->kind == TXT_RUN_ELLIPSIS ? s->from < s->line->end && s->to > s->line->content
                                              : b->g0 >= s->from && b->g1 <= s->to;
    if (!in || b->x1 <= b->x0) return;
    if (b->x0 < s->lo) s->lo = b->x0;
    if (b->x1 > s->hi) s->hi = b->x1;
}

static void emit(txt_box *boxes, size_t room, size_t *n, const txt_line *ln, int32_t x0, int32_t x1) {
    if (*n < room) boxes[*n] = (txt_box){ x0, ln->top, x1 - x0, ln->height };
    ++*n;
}

size_t txt_layout_select(const txt_layout *l, uint32_t from, uint32_t to, txt_box *boxes, size_t room) {
    if (!l || !l->nlines || (!boxes && room)) return 0;
    if (from > to) {
        uint32_t t = from;
        from = to, to = t;
    }
    if (to > l->len) to = (uint32_t)l->len;
    if (from >= to) return 0;
    while (from && !txt_gstart(l->graphemes, from)) from--;
    while (to < l->len && !txt_gstart(l->graphemes, to)) to++;
    size_t n = 0;
    for (uint32_t i = line_of(l, from); i < l->nlines && l->lines[i].start < to; i++) {
        const txt_line *ln = &l->lines[i];
        int32_t x0 = 0, x1 = 0, open = 0;
        for (uint32_t k = ln->first_run; k < ln->first_run + ln->nruns; k++) { /* left to right */
            span s = { from, to, ln, INT32_MAX, INT32_MIN };
            run_boxes(l, &l->runs[k], select_box, &s);
            if (s.lo >= s.hi) continue;
            if (open && s.lo <= x1 && s.hi >= x0) { /* touching: one rectangle */
                if (s.lo < x0) x0 = s.lo;
                if (s.hi > x1) x1 = s.hi;
                continue;
            }
            if (open) emit(boxes, room, &n, ln, x0, x1);
            x0 = s.lo, x1 = s.hi, open = 1;
        }
        if (open) emit(boxes, room, &n, ln, x0, x1);
    }
    return n;
}
