/* c2o-text: shaping one run of text (T3): characters to glyphs, the GSUB
 * lookups, advances, the GPOS lookups and attachment. Our own code, from the
 * OpenType specification's GSUB, GPOS and common table chapters.
 *
 * Read: GSUB types 1 to 8; GPOS types 1, 2 and 4 to 9. Not read: cursive
 * attachment (GPOS 3), FeatureVariations, device tables for pixel sizes and
 * the old kern table.
 *
 * The glyphs live in the caller's array. While GSUB runs it holds a gap at
 * the place last edited, so that inserting and removing glyphs costs no more
 * than walking the run.
 *
 * The font is untrusted:
 * - A subtable that reads outside its table, or names a glyph the font
 *   doesn't have, changes nothing; the next one is tried.
 * - A run gets TXT_WORK_BASE + TXT_WORK_PER_CHAR per character steps: a
 *   position visited, a subtable or rule tried, a glyph compared, every
 *   eight places a context stored that an edit moves, and each region times
 *   axis of a variation store that a GPOS value or anchor reads. When they
 *   are gone the rest of the lookups are left out.
 * - A variable font's advances have steps of their own, TXT_MAX_VAR_WORK +
 *   TXT_WORK_PER_CHAR per character: HVAR's region lists, or without HVAR
 *   the work on gvar's phantom points. Past them a glyph keeps its default
 *   advance.
 * - Substitutions may make TXT_MAX_GROWTH glyphs per character and
 *   TXT_GROWTH_SLACK more; contexts nest TXT_MAX_NEST deep, in an array and
 *   not by recursion; a mark's base is looked for TXT_MAX_LOOKBACK back. */
#include "internal.h"
#include "ucd.h"

#define NONE ((size_t)-1)
#define LIMIT (1 << 30) /* positions saturate here, in 1/64 units */

enum { BASE = 1, LIGATURE = 2, MARK = 3, CLASS = 7, IGNORABLE = 8, MADE_LIGATURE = 16 };
enum { IGNORE_BASES = 2, IGNORE_LIGATURES = 4, IGNORE_MARKS = 8, USE_MARK_SET = 16 };
enum { NOTHING, DONE, CONTEXT };

/* A matched context whose lookup records are being applied. */
typedef struct {
    uint64_t records;
    uint32_t nrecords, record, count;
    size_t end;                    /* one past the last input glyph */
    size_t pos[TXT_MAX_CONTEXT];
} frame;

typedef struct {
    const txt_plan *p;
    const txt_font *f;
    txt_view t, gdef;              /* t: GSUB, then GPOS */
    txt_glyph *buf;
    size_t cap, n, gap, most;      /* most: the growth limit */
    uint64_t work, lookup_list;
    size_t next;                   /* where to go on after a lookup */
    uint32_t depth;
    uint16_t ligatures;
    uint8_t gpos, nospace;
    frame frames[TXT_MAX_NEST + 1];
} shaper;

typedef struct {
    uint32_t type, flag, set, count;
    uint64_t at;
} lookup_t;

static int spend(shaper *c, uint64_t steps) {
    if (c->work < steps) { c->work = 0; return 0; }
    c->work -= steps;
    return 1;
}

/* ---- the glyphs ---- */

static txt_glyph *at(shaper *c, size_t i) { return c->buf + (i < c->gap ? i : i + (c->cap - c->n)); }

static void move_gap(shaper *c, size_t i) {
    size_t room = c->cap - c->n;
    spend(c, (i > c->gap ? i - c->gap : c->gap - i) / 8);
    if (!room) { c->gap = i; return; }
    while (c->gap > i) { c->gap--; c->buf[c->gap + room] = c->buf[c->gap]; }
    while (c->gap < i) { c->buf[c->gap] = c->buf[c->gap + room]; c->gap++; }
}

/* An edit moves the places every context being applied has stored (up to
 * TXT_MAX_NEST times TXT_MAX_CONTEXT): a step for every eight of them. */
static void pay_for_places(shaper *c) {
    uint32_t stored = 0;
    for (uint32_t d = 0; d < c->depth; d++) stored += c->frames[d].count;
    spend(c, stored / 8);
}

/* Puts g after glyph `after`; there must be room. The contexts being applied
 * keep pointing at their glyphs, and one that holds `after` gets g too. */
static void insert_after(shaper *c, size_t after, txt_glyph g) {
    move_gap(c, after + 1);
    c->buf[c->gap++] = g;
    c->n++;
    pay_for_places(c);
    for (uint32_t d = 0; d < c->depth; d++) {
        frame *fr = &c->frames[d];
        if (fr->end > after) fr->end++;
        uint32_t found = fr->count;
        for (uint32_t k = 0; k < fr->count; k++) {
            if (fr->pos[k] == after) found = k;
            else if (fr->pos[k] > after) fr->pos[k]++;
        }
        if (found < fr->count && fr->count < TXT_MAX_CONTEXT) {
            for (uint32_t k = fr->count; k > found + 1; k--) fr->pos[k] = fr->pos[k - 1];
            fr->pos[found + 1] = after + 1;
            fr->count++;
        }
    }
}

static void remove_at(shaper *c, size_t i) {
    move_gap(c, i);
    c->n--;
    pay_for_places(c);
    for (uint32_t d = 0; d < c->depth; d++) {
        frame *fr = &c->frames[d];
        if (fr->end > i) fr->end--;
        uint32_t to = 0;
        for (uint32_t k = 0; k < fr->count; k++)
            if (fr->pos[k] != i) {
                fr->pos[to++] = fr->pos[k] - (fr->pos[k] > i);
            }
        fr->count = to;
    }
}

/* The class GDEF gives a glyph, or `without` when it has no classes. */
static uint32_t glyph_class(shaper *c, uint32_t glyph, uint32_t without) {
    if (!c->p->classes) return without;
    c->gdef.bad = 0;
    uint32_t cls = txt_class(&c->gdef, c->p->classes, glyph);
    return cls <= 4 && !c->gdef.bad ? cls : 0;
}

/* A glyph a substitution gives: it now shows, whatever it was. */
static void replace(shaper *c, txt_glyph *g, uint32_t glyph) {
    g->glyph = glyph;
    g->flags = (uint8_t)((g->flags & MADE_LIGATURE) | glyph_class(c, glyph, g->flags & CLASS));
}

/* ---- passing over glyphs ---- */

static int in_mark_set(shaper *c, uint32_t set, uint32_t glyph) {
    uint64_t sets = c->p->mark_sets;
    if (!sets) return 0;
    c->gdef.bad = 0;
    if (txt_r16(&c->gdef, sets) != 1 || set >= txt_r16(&c->gdef, sets + 2)) return 0;
    uint32_t off = txt_r32(&c->gdef, sets + 4 + 4 * (uint64_t)set);
    return !c->gdef.bad && txt_coverage(&c->gdef, sets + off, glyph) >= 0;
}

/* Whether a lookup with these flags looks past the glyph. */
static int ignored(shaper *c, const lookup_t *l, const txt_glyph *g) {
    uint32_t cls = g->flags & CLASS, flag = l->flag;
    if (cls == BASE) return flag & IGNORE_BASES;
    if (cls == LIGATURE) return flag & IGNORE_LIGATURES;
    if (cls != MARK) return 0;
    if (flag & IGNORE_MARKS) return 1;
    if (flag & USE_MARK_SET) return !in_mark_set(c, l->set, g->glyph);
    if (!(flag >> 8)) return 0;
    uint32_t attach = 0;
    if (c->p->attach_classes) {
        c->gdef.bad = 0;
        attach = txt_class(&c->gdef, c->p->attach_classes, g->glyph);
    }
    return attach != flag >> 8;
}

/* The next glyph after i the lookup looks at, or NONE. */
static size_t next_glyph(shaper *c, const lookup_t *l, size_t i) {
    for (i++; i < c->n && spend(c, 1); i++)
        if (!ignored(c, l, at(c, i))) return i;
    return NONE;
}

static size_t previous_glyph(shaper *c, const lookup_t *l, size_t i) {
    for (uint32_t passed = 0; i && passed <= TXT_MAX_LOOKBACK && spend(c, 1); passed++)
        if (!ignored(c, l, at(c, --i))) return i;
    return NONE;
}

/* ---- contexts (GSUB 5 and 6, GPOS 7 and 8) ---- */

enum { BY_GLYPH, BY_CLASS, BY_COVERAGE };

/* `count` 16-bit values at `at`, to be matched against glyphs. */
typedef struct {
    uint64_t at, classes, base;    /* base: what coverage offsets count from */
    uint32_t count, kind;
} pattern;

static int fits(shaper *c, const pattern *s, uint32_t k, uint32_t glyph) {
    uint32_t v = txt_r16(&c->t, s->at + 2 * (uint64_t)k);
    if (c->t.bad) return 0;
    if (s->kind == BY_GLYPH) return glyph == v;
    if (s->kind == BY_CLASS) return txt_class(&c->t, s->classes, glyph) == v;
    return v && txt_coverage(&c->t, s->base + v, glyph) >= 0;
}

/* Matches one rule at pos, whose glyph the caller has checked. in holds the
 * input after that first glyph; back is nearest first. */
static int match(shaper *c, const lookup_t *l, size_t pos, const pattern *back, const pattern *in,
                 const pattern *ahead, uint64_t records, uint32_t nrecords, frame *fr) {
    uint32_t n = in->count + 1;
    if (c->t.bad || n > TXT_MAX_CONTEXT) return NOTHING;
    fr->pos[0] = pos;
    size_t i = pos;
    for (uint32_t k = 1; k < n; k++) {
        i = next_glyph(c, l, i);
        if (i == NONE || !fits(c, in, k - 1, at(c, i)->glyph)) return NOTHING;
        fr->pos[k] = i;
    }
    fr->end = i + 1;
    for (uint32_t k = 0; k < ahead->count; k++) {
        i = next_glyph(c, l, i);
        if (i == NONE || !fits(c, ahead, k, at(c, i)->glyph)) return NOTHING;
    }
    i = pos;
    for (uint32_t k = 0; k < back->count; k++) {
        i = previous_glyph(c, l, i);
        if (i == NONE || !fits(c, back, k, at(c, i)->glyph)) return NOTHING;
    }
    if (c->t.bad) return NOTHING;
    fr->records = records;
    fr->nrecords = nrecords;
    fr->record = 0;
    fr->count = n;
    return CONTEXT;
}

/* Formats 1 and 2: the rules of one set, in order. */
static int rule_set(shaper *c, const lookup_t *l, size_t pos, uint64_t set, int chained, pattern back, pattern in,
                    pattern ahead, frame *fr) {
    uint32_t count = txt_r16(&c->t, set);
    for (uint32_t i = 0; i < count && !c->t.bad && spend(c, 1); i++) {
        uint64_t p = set + txt_r16(&c->t, set + 2 + 2 * (uint64_t)i);
        uint32_t n, records;
        if (chained) {
            back.count = txt_r16(&c->t, p);
            back.at = p + 2;
            p += 2 + 2 * (uint64_t)back.count;
            n = txt_r16(&c->t, p);
            in.at = p + 2;
            p += 2 * (uint64_t)n;
            ahead.count = txt_r16(&c->t, p);
            ahead.at = p + 2;
            p += 2 + 2 * (uint64_t)ahead.count;
            records = txt_r16(&c->t, p);
            p += 2;
        } else {
            n = txt_r16(&c->t, p);
            records = txt_r16(&c->t, p + 2);
            in.at = p + 4;
            p += 2 + 2 * (uint64_t)n;
        }
        in.count = n - 1;
        if (n && match(c, l, pos, &back, &in, &ahead, p, records, fr)) return CONTEXT;
        c->t.bad = 0; /* a broken rule doesn't end the set */
    }
    return NOTHING;
}

/* Where the ClassDef table at this offset field of subtable s is; 0: NULL. */
static uint64_t classes_at(shaper *c, uint64_t s, uint64_t field) {
    uint32_t off = txt_r16(&c->t, s + field);
    return off ? s + off : 0;
}

static int context(shaper *c, const lookup_t *l, uint64_t s, size_t pos, int chained, frame *fr) {
    txt_view *t = &c->t;
    uint32_t format = txt_r16(t, s), glyph = at(c, pos)->glyph;
    pattern back = { .base = s }, in = { .base = s }, ahead = { .base = s };
    if (format == 3) {
        uint64_t p = s + 2;
        uint32_t n, records;
        back.kind = in.kind = ahead.kind = BY_COVERAGE;
        if (chained) {
            back.count = txt_r16(t, p);
            back.at = p + 2;
            p += 2 + 2 * (uint64_t)back.count;
            n = txt_r16(t, p);
            in.at = p + 4;
            p += 2 + 2 * (uint64_t)n;
            ahead.count = txt_r16(t, p);
            ahead.at = p + 2;
            p += 2 + 2 * (uint64_t)ahead.count;
            records = txt_r16(t, p);
            p += 2;
        } else {
            n = txt_r16(t, p);
            records = txt_r16(t, p + 2);
            in.at = p + 6;
            p += 4 + 2 * (uint64_t)n;
        }
        if (!n) return NOTHING;
        in.count = n - 1;
        pattern first = { .base = s, .at = in.at - 2, .kind = BY_COVERAGE };
        return fits(c, &first, 0, glyph) ? match(c, l, pos, &back, &in, &ahead, p, records, fr) : NOTHING;
    }
    if (format != 1 && format != 2) return NOTHING;
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), glyph);
    if (index < 0) return NOTHING;
    uint64_t sets = s + 4;
    if (format == 2) {
        back.kind = in.kind = ahead.kind = BY_CLASS;
        if (chained) {
            back.classes = classes_at(c, s, 4);
            in.classes = classes_at(c, s, 6);
            ahead.classes = classes_at(c, s, 8);
            sets = s + 10;
        } else {
            in.classes = classes_at(c, s, 4);
            sets = s + 6;
        }
        index = (int32_t)txt_class(t, in.classes, glyph); /* the first glyph's class picks the set */
    }
    if ((uint32_t)index >= txt_r16(t, sets)) return NOTHING;
    uint32_t off = txt_r16(t, sets + 2 + 2 * (uint64_t)index);
    return off && !t->bad ? rule_set(c, l, pos, s + off, chained, back, in, ahead, fr) : NOTHING;
}

/* ---- GSUB ---- */

static int single_subst(shaper *c, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    txt_glyph *g = at(c, i);
    uint32_t format = txt_r16(t, s), out;
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), g->glyph);
    if (index < 0) return NOTHING;
    if (format == 1) out = (g->glyph + txt_r16(t, s + 4)) & 0xffff;
    else if (format == 2 && (uint32_t)index < txt_r16(t, s + 4)) out = txt_r16(t, s + 6 + 2 * (uint64_t)index);
    else return NOTHING;
    if (t->bad || out >= c->f->num_glyphs) return NOTHING;
    replace(c, g, out);
    return DONE;
}

/* The table the glyph at i has in a subtable of types 2, 3 and 4: offsets
 * in coverage order. 0: none. */
static uint64_t glyph_list(shaper *c, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), at(c, i)->glyph);
    if (txt_r16(t, s) != 1 || index < 0 || (uint32_t)index >= txt_r16(t, s + 4)) return 0;
    uint32_t off = txt_r16(t, s + 6 + 2 * (uint64_t)index);
    return off && !t->bad ? s + off : 0;
}

static int multiple_subst(shaper *c, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    uint64_t list = glyph_list(c, s, i);
    if (!list) return NOTHING;
    uint32_t n = txt_r16(t, list);
    /* a sequence of no glyphs isn't allowed */
    if (!n || c->n - 1 + n > c->most || !spend(c, n)) return NOTHING;
    for (uint32_t k = 0; k < n; k++)
        if (txt_r16(t, list + 2 + 2 * (uint64_t)k) >= c->f->num_glyphs || t->bad) return NOTHING;
    if (c->n - 1 + n > c->cap) {
        c->nospace = 1;
        c->work = 0;
        return NOTHING;
    }
    replace(c, at(c, i), txt_r16(t, list + 2));
    txt_glyph g = *at(c, i);
    for (uint32_t k = 1; k < n; k++) {
        replace(c, &g, txt_r16(t, list + 2 + 2 * (uint64_t)k));
        insert_after(c, i + k - 1, g);
    }
    c->next = i + n;
    return DONE;
}

static int alternate_subst(shaper *c, uint64_t s, size_t i, uint32_t value) {
    txt_view *t = &c->t;
    uint64_t list = glyph_list(c, s, i);
    if (!list || !value || value > txt_r16(t, list)) return NOTHING;
    uint32_t out = txt_r16(t, list + 2 * (uint64_t)value);
    if (t->bad || out >= c->f->num_glyphs) return NOTHING;
    replace(c, at(c, i), out);
    return DONE;
}

/* How many parts a glyph has, for the marks between them. */
static uint32_t parts(const txt_glyph *g) { return g->flags & MADE_LIGATURE ? g->comp : 1; }

/* The part of a new ligature a mark goes with, when it followed `g`, whose
 * parts come after `before` others. */
static uint8_t part_of(const txt_glyph *mark, const txt_glyph *g, uint32_t before) {
    uint32_t own = g->lig && mark->lig == g->lig ? mark->comp : parts(g) - 1u;
    own += before;
    return (uint8_t)(own > 255 ? 255 : own);
}

/* Joins the glyphs at pos[0..n-1] into `out`. */
static void join(shaper *c, const size_t *pos, uint32_t n, uint32_t out) {
    size_t first = pos[0], last = pos[n - 1];
    uint32_t cluster = at(c, first)->cluster, tail = at(c, last)->cluster;
    uint32_t total = 0, marks = 0;
    for (uint32_t k = 0; k < n; k++) {
        const txt_glyph *g = at(c, pos[k]);
        total += parts(g);
        marks += (g->flags & CLASS) == MARK;
    }
    if (total > 255) total = 255;
    if (!++c->ligatures) c->ligatures = 1;
    uint16_t id = c->ligatures;
    if (marks < n) { /* marks between and after the parts note which part is theirs */
        uint32_t before = 0, k = 0;
        const txt_glyph *part = at(c, first);
        for (size_t i = first + 1; i < c->n && spend(c, 1); i++) {
            txt_glyph *g = at(c, i);
            if (k + 1 < n && i == pos[k + 1]) {
                before += parts(part);
                part = g;
                k++;
                continue;
            }
            if ((g->flags & CLASS) != MARK) {
                if (i > last) break; /* past the marks after the last part */
                continue;
            }
            g->comp = part_of(g, part, before);
            g->lig = id;
        }
    }
    /* one cluster from the first part to the end of the last one's */
    for (size_t i = first; i < c->n && (i <= last || at(c, i)->cluster == tail); i++) {
        at(c, i)->cluster = cluster;
        spend(c, 1);
    }
    txt_glyph *g = at(c, first);
    replace(c, g, out);
    if (marks < n) {
        g->flags = (uint8_t)(g->flags | MADE_LIGATURE);
        if (!c->p->classes) g->flags = (uint8_t)((g->flags & ~CLASS) | LIGATURE);
        g->comp = (uint8_t)total;
        g->lig = id;
    }
    for (uint32_t k = n - 1; k; k--) remove_at(c, pos[k]);
}

static int ligature_subst(shaper *c, const lookup_t *l, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    uint64_t set = glyph_list(c, s, i);
    if (!set) return NOTHING;
    uint32_t count = txt_r16(t, set);
    for (uint32_t k = 0; k < count && !t->bad && spend(c, 1); k++) {
        uint64_t lig = set + txt_r16(t, set + 2 + 2 * (uint64_t)k);
        uint32_t out = txt_r16(t, lig), n = txt_r16(t, lig + 2), m = 1;
        size_t pos[TXT_MAX_CONTEXT];
        pos[0] = i;
        if (!n || n > TXT_MAX_CONTEXT) { t->bad = 0; continue; }
        for (size_t j = i; m < n; m++) {
            j = next_glyph(c, l, j);
            if (j == NONE || at(c, j)->glyph != txt_r16(t, lig + 4 + 2 * (uint64_t)(m - 1))) break;
            pos[m] = j;
        }
        if (m == n && !t->bad && out < c->f->num_glyphs) {
            join(c, pos, n, out);
            return DONE;
        }
        t->bad = 0;
    }
    return NOTHING;
}

/* Type 8: one glyph, in a context matched like a chained one. */
static int reverse_subst(shaper *c, const lookup_t *l, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), at(c, i)->glyph);
    if (txt_r16(t, s) != 1 || index < 0) return NOTHING;
    pattern back = { .base = s, .kind = BY_COVERAGE }, ahead = back;
    back.count = txt_r16(t, s + 4);
    back.at = s + 6;
    uint64_t p = s + 6 + 2 * (uint64_t)back.count;
    ahead.count = txt_r16(t, p);
    ahead.at = p + 2;
    p += 2 + 2 * (uint64_t)ahead.count;
    if ((uint32_t)index >= txt_r16(t, p)) return NOTHING;
    uint32_t out = txt_r16(t, p + 2 + 2 * (uint64_t)index);
    size_t j = i;
    for (uint32_t k = 0; k < ahead.count; k++) {
        j = next_glyph(c, l, j);
        if (j == NONE || !fits(c, &ahead, k, at(c, j)->glyph)) return NOTHING;
    }
    j = i;
    for (uint32_t k = 0; k < back.count; k++) {
        j = previous_glyph(c, l, j);
        if (j == NONE || !fits(c, &back, k, at(c, j)->glyph)) return NOTHING;
    }
    if (t->bad || out >= c->f->num_glyphs) return NOTHING;
    replace(c, at(c, i), out);
    return DONE;
}

/* ---- GPOS ---- */

static int32_t saturate(int64_t v) { return v > LIMIT ? LIMIT : v < -LIMIT ? -LIMIT : (int32_t)v; }
static void add(int32_t *to, int32_t v) { *to = saturate((int64_t)*to + v); }
static int32_t units(uint32_t v) { return (v < 0x8000 ? (int32_t)v : (int32_t)v - 0x10000) * 64; }

/* What a Device or VariationIndex table adds, in 1/64 units: the variation
 * store's deltas for this instance. Device tables are for pixel sizes and
 * add nothing. */
static int32_t device(shaper *c, uint64_t parent, uint32_t off) {
    txt_view *t = &c->t;
    if (!off || !c->p->varied || !c->p->store) return 0;
    uint64_t d = parent + off;
    uint32_t outer = txt_r16(t, d), inner = txt_r16(t, d + 2), format = txt_r16(t, d + 4);
    if (t->bad || format != 0x8000) return 0;
    int64_t move, half = (int64_t)1 << 25;
    int e = txt_store_move(c->f, c->f->gdef, c->p->store, c->p->in.coord, outer, inner, &move, &c->work);
    if (e == TXT_ELIMIT) t->bad = 1; /* no steps left: the subtable changes nothing */
    if (e) return 0;
    return saturate(move >= 0 ? (move + half) >> 26 : -((-move + half) >> 26));
}

typedef struct { int32_t x, y, advance; } value_t;

static uint32_t value_size(shaper *c, uint32_t format) {
    if (format & 0xff00) c->t.bad = 1; /* we couldn't tell its size */
    uint32_t n = 0;
    for (int b = 0; b < 8; b++) n += format >> b & 1;
    return 2 * n;
}

/* A ValueRecord. yAdvance is for vertical text only. */
static value_t value(shaper *c, uint64_t p, uint32_t format, uint64_t parent) {
    value_t v = { 0, 0, 0 };
    int32_t *const to[4] = { &v.x, &v.y, &v.advance, NULL };
    for (int b = 0; b < 4; b++)
        if (format >> b & 1) {
            uint32_t n = txt_r16(&c->t, p);
            if (to[b]) *to[b] = units(n);
            p += 2;
        }
    for (int b = 0; b < 4; b++)
        if (format >> (4 + b) & 1) {
            uint32_t off = txt_r16(&c->t, p);
            if (to[b]) add(to[b], device(c, parent, off));
            p += 2;
        }
    return v;
}

static void adjust(txt_glyph *g, value_t v) {
    add(&g->x_offset, v.x);
    add(&g->y_offset, v.y);
    add(&g->x_advance, v.advance);
}

static int single_pos(shaper *c, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    txt_glyph *g = at(c, i);
    uint32_t format = txt_r16(t, s), values = txt_r16(t, s + 4);
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), g->glyph);
    if (index < 0 || (format != 1 && format != 2)) return NOTHING;
    uint32_t size = value_size(c, values);
    uint64_t p = s + 6;
    if (format == 2) {
        if ((uint32_t)index >= txt_r16(t, s + 6)) return NOTHING;
        p = s + 8 + (uint64_t)size * (uint32_t)index;
    }
    value_t v = value(c, p, values, s);
    if (t->bad) return NOTHING;
    adjust(g, v);
    return DONE;
}

static int pair_pos(shaper *c, const lookup_t *l, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    uint32_t format = txt_r16(t, s), glyph = at(c, i)->glyph;
    int32_t index = txt_coverage(t, s + txt_r16(t, s + 2), glyph);
    if (index < 0 || (format != 1 && format != 2)) return NOTHING;
    size_t j = next_glyph(c, l, i);
    if (j == NONE) return NOTHING;
    uint32_t f1 = txt_r16(t, s + 4), f2 = txt_r16(t, s + 6), other = at(c, j)->glyph;
    uint32_t n1 = value_size(c, f1), n2 = value_size(c, f2);
    uint64_t p = 0, parent = s;
    if (format == 1) {
        if ((uint32_t)index >= txt_r16(t, s + 8)) return NOTHING;
        parent = s + txt_r16(t, s + 10 + 2 * (uint64_t)index); /* the PairSet */
        uint32_t lo = 0, hi = txt_r16(t, parent);
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            uint64_t r = parent + 2 + (uint64_t)(2 + n1 + n2) * mid;
            uint32_t second = txt_r16(t, r);
            if (second < other) lo = mid + 1;
            else if (second > other) hi = mid;
            else { p = r + 2; break; }
        }
        if (!p) return NOTHING;
    } else {
        uint32_t c1 = txt_class(t, classes_at(c, s, 8), glyph), c2 = txt_class(t, classes_at(c, s, 10), other);
        uint32_t count1 = txt_r16(t, s + 12), count2 = txt_r16(t, s + 14);
        if (c1 >= count1 || c2 >= count2) return NOTHING;
        p = s + 16 + (uint64_t)(n1 + n2) * ((uint64_t)c1 * count2 + c2);
    }
    value_t a = value(c, p, f1, parent), b = value(c, p + n1, f2, parent);
    if (t->bad) return NOTHING;
    adjust(at(c, i), a);
    adjust(at(c, j), b);
    c->next = f2 ? j + 1 : j;
    return DONE;
}

/* An Anchor table, in 1/64 units. A contour point (format 2) is for hinting. */
static void anchor(shaper *c, uint64_t a, int32_t *x, int32_t *y) {
    txt_view *t = &c->t;
    uint32_t format = txt_r16(t, a);
    *x = units(txt_r16(t, a + 2));
    *y = units(txt_r16(t, a + 4));
    if (format == 3) {
        add(x, device(c, a, txt_r16(t, a + 6)));
        add(y, device(c, a, txt_r16(t, a + 8)));
    } else if (format != 1 && format != 2) {
        t->bad = 1;
    }
}

/* Types 4 (mark to base), 5 (to ligature) and 6 (to mark). */
static int mark_pos(shaper *c, const lookup_t *l, uint32_t type, uint64_t s, size_t i) {
    txt_view *t = &c->t;
    txt_glyph *mark = at(c, i);
    int32_t mi = txt_coverage(t, s + txt_r16(t, s + 2), mark->glyph);
    if (txt_r16(t, s) != 1 || mi < 0) return NOTHING;
    size_t j = NONE;
    if (type == 6) {
        j = previous_glyph(c, l, i);
    } else { /* back to the first glyph that isn't a mark */
        size_t k = i;
        for (uint32_t passed = 0; k && passed <= TXT_MAX_LOOKBACK && spend(c, 1); passed++) {
            const txt_glyph *g = at(c, --k);
            if ((g->flags & CLASS) == MARK || ignored(c, l, g)) continue;
            j = k;
            break;
        }
    }
    if (j == NONE) return NOTHING;
    const txt_glyph *base = at(c, j);
    /* two marks on different parts of one ligature don't meet */
    if (type == 6 && mark->lig && base->lig == mark->lig && !(base->flags & MADE_LIGATURE) &&
        base->comp != mark->comp)
        return NOTHING;
    int32_t bi = txt_coverage(t, s + txt_r16(t, s + 4), base->glyph);
    uint32_t classes = txt_r16(t, s + 6);
    uint64_t marks = s + txt_r16(t, s + 8), bases = s + txt_r16(t, s + 10);
    if (bi < 0 || (uint32_t)mi >= txt_r16(t, marks)) return NOTHING;
    uint32_t cls = txt_r16(t, marks + 2 + 4 * (uint64_t)mi), mark_off = txt_r16(t, marks + 4 + 4 * (uint64_t)mi);
    if (cls >= classes || (uint32_t)bi >= txt_r16(t, bases) || !mark_off) return NOTHING;
    uint64_t rows = bases, row = (uint32_t)bi;
    if (type == 5) { /* the LigatureAttach, and the part the mark followed */
        rows = bases + txt_r16(t, bases + 2 + 2 * (uint64_t)bi);
        uint32_t n = txt_r16(t, rows);
        if (!n) return NOTHING;
        row = mark->lig && mark->lig == base->lig && mark->comp < n ? mark->comp : n - 1u;
    }
    uint32_t off = txt_r16(t, rows + 2 + 2 * (row * classes + cls));
    if (!off || t->bad) return NOTHING;
    int32_t bx, by, mx, my;
    anchor(c, rows + off, &bx, &by);
    anchor(c, marks + mark_off, &mx, &my);
    if (t->bad) return NOTHING;
    mark->attach = (uint32_t)j + 1;
    mark->x_offset = saturate((int64_t)bx - mx);
    mark->y_offset = saturate((int64_t)by - my);
    return DONE;
}

/* ---- lookups ---- */

/* The header of lookup `index`. */
static int open_lookup(shaper *c, uint32_t index, lookup_t *l) {
    txt_view *t = &c->t;
    t->bad = 0;
    if (index >= txt_r16(t, c->lookup_list)) return 0;
    l->at = c->lookup_list + txt_r16(t, c->lookup_list + 2 + 2 * (uint64_t)index);
    l->type = txt_r16(t, l->at);
    l->flag = txt_r16(t, l->at + 2);
    l->count = txt_r16(t, l->at + 4);
    l->set = l->flag & USE_MARK_SET ? txt_r16(t, l->at + 6 + 2 * (uint64_t)l->count) : 0;
    return !t->bad;
}

/* Where subtable k is and its type, looking through an extension. */
static uint32_t subtable(shaper *c, const lookup_t *l, uint32_t k, uint64_t *s) {
    txt_view *t = &c->t;
    uint32_t type = l->type, extension = c->gpos ? 9 : 7;
    *s = l->at + txt_r16(t, l->at + 6 + 2 * (uint64_t)k);
    if (type == extension) {
        if (txt_r16(t, *s) != 1) return 0;
        type = txt_r16(t, *s + 2);
        *s += txt_r32(t, *s + 4); /* an extension of one is no type we apply */
    }
    return t->bad ? 0 : type;
}

/* The first subtable that applies at i. CONTEXT: a context matched, and fr
 * holds its records, still to be applied. */
static int apply(shaper *c, const lookup_t *l, size_t i, uint32_t feature_value, frame *fr) {
    for (uint32_t k = 0; k < l->count && spend(c, 1); k++) {
        uint64_t s;
        c->t.bad = 0;
        uint32_t type = subtable(c, l, k, &s);
        int r = NOTHING;
        c->next = i + 1;
        if (!c->gpos) {
            if (type == 1) r = single_subst(c, s, i);
            else if (type == 2) r = multiple_subst(c, s, i);
            else if (type == 3) r = alternate_subst(c, s, i, feature_value);
            else if (type == 4) r = ligature_subst(c, l, s, i);
            else if (type == 5 || type == 6) r = context(c, l, s, i, type == 6, fr);
            else if (type == 8) r = reverse_subst(c, l, s, i);
        } else {
            if (type == 1) r = single_pos(c, s, i);
            else if (type == 2) r = pair_pos(c, l, s, i);
            else if (type >= 4 && type <= 6) r = mark_pos(c, l, type, s, i);
            else if (type == 7 || type == 8) r = context(c, l, s, i, type == 8, fr);
        }
        if (r) return r;
    }
    return NOTHING;
}

/* A lookup at one position, with what its contexts call. */
static int apply_at(shaper *c, const lookup_t *l, size_t i, uint32_t feature_value) {
    int r = apply(c, l, i, feature_value, &c->frames[0]);
    if (r != CONTEXT) return r;
    c->depth = 1;
    while (c->depth) {
        frame *fr = &c->frames[c->depth - 1];
        if (fr->record >= fr->nrecords || !spend(c, 1)) {
            c->depth--;
            continue;
        }
        uint64_t record = fr->records + 4 * (uint64_t)fr->record++;
        c->t.bad = 0;
        uint32_t seq = txt_r16(&c->t, record), index = txt_r16(&c->t, record + 2);
        lookup_t inner;
        if (c->t.bad || seq >= fr->count || !open_lookup(c, index, &inner)) continue;
        /* frames[depth] is the next one, or a spare when the nest is full */
        if (apply(c, &inner, fr->pos[seq], 1, &c->frames[c->depth]) == CONTEXT && c->depth < TXT_MAX_NEST)
            c->depth++;
    }
    c->next = c->frames[0].end;
    return DONE;
}

static void apply_table(shaper *c, txt_table table, const txt_plan_lookup *list, uint32_t n) {
    c->t = (txt_view){ c->f->data + table.off, table.len, 0 };
    if (!n) return;
    c->lookup_list = txt_r16(&c->t, 8);
    for (uint32_t k = 0; k < n && c->work; k++) {
        lookup_t l;
        uint64_t s;
        if (!open_lookup(c, list[k].lookup, &l) || !l.count) continue;
        if (!c->gpos && subtable(c, &l, 0, &s) == 8) { /* from the end */
            for (size_t i = c->n; i && spend(c, 1); i--) apply_at(c, &l, i - 1, list[k].value);
            continue;
        }
        for (size_t i = 0; i < c->n && spend(c, 1);) {
            if (apply_at(c, &l, i, list[k].value) && c->next > i) i = c->next;
            else i++;
        }
    }
}

/* ---- a run ---- */

/* The steps of want that the layout still has. */
static uint64_t within(const txt_shared *s, uint64_t want) { return s && s->left < want ? s->left : want; }

static void pay(txt_shared *s, uint64_t used) {
    if (s) s->left -= used < s->left ? used : s->left;
}

/* txt_advance_work through the layout's memo of variable advances. */
static uint16_t remembered(txt_shared *s, const txt_font *f, const txt_instance *in, uint32_t glyph,
                           uint64_t *budget) {
    uint32_t key = (s->face << 16 | glyph) + 1;
    uint32_t slot = (key * 2654435761u) >> 22; /* TXT_ADVANCE_SLOTS is 2^10 */
    if (s->key[slot] == key) {
        if (*budget) --*budget;
        return s->advance[slot];
    }
    uint16_t advance = txt_advance_work(f, in, glyph, budget);
    if (*budget) { /* a default for want of steps isn't remembered */
        s->key[slot] = key;
        s->advance[slot] = advance;
    }
    return advance;
}

/* Default_Ignorable_Code_Point (Unicode 18.0.0, DerivedCoreProperties). */
int txt_ignorable(uint32_t cp) {
    static const uint32_t r[][2] = {
        { 0xAD, 0xAD }, { 0x34F, 0x34F }, { 0x61C, 0x61C }, { 0x115F, 0x1160 }, { 0x17B4, 0x17B5 },
        { 0x180B, 0x180F }, { 0x200B, 0x200F }, { 0x202A, 0x202E }, { 0x2060, 0x206F }, { 0x3164, 0x3164 },
        { 0xFE00, 0xFE0F }, { 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 }, { 0xFFF0, 0xFFF8 }, { 0x1BCA0, 0x1BCA3 },
        { 0x1D173, 0x1D17A }, { 0xE0000, 0xE0FFF },
    };
    for (size_t i = 0; i < sizeof r / sizeof *r; i++)
        if (cp >= r[i][0] && cp <= r[i][1]) return 1;
    return 0;
}

size_t txt_shape_bound(size_t len) {
    return len > (SIZE_MAX - TXT_GROWTH_SLACK) / TXT_MAX_GROWTH ? SIZE_MAX : len * TXT_MAX_GROWTH + TXT_GROWTH_SLACK;
}

/* One glyph for each character. 0: the array is too small. */
static int characters(shaper *c, const char *text, size_t len) {
    for (size_t start = 0; start < len;) {
        size_t end = txt_next_grapheme(text, len, start);
        for (size_t i = start; i < end;) {
            uint32_t cp, glyph = 0;
            i = txt_utf8_next(text, len, i, &cp);
            if (c->n == c->cap) return 0;
            if (c->p->rtl) glyph = txt_glyph_index(c->f, txt_mirror(cp));
            if (!glyph) glyph = txt_glyph_index(c->f, cp);
            uint32_t cls = txt_p_bidi(txt_ucd_props(cp)) == TXT_BIDI_NSM ? MARK : BASE;
            cls = glyph_class(c, glyph, cls);
            c->buf[c->n++] = (txt_glyph){ .glyph = glyph, .cluster = (uint32_t)start,
                                          .flags = (uint8_t)(cls | (txt_ignorable(cp) ? IGNORABLE : 0)) };
        }
        start = end;
    }
    c->gap = c->n;
    return 1;
}

/* Attachments become offsets: a mark's is counted from its base's place,
 * whichever of the two is to the left. */
static void attach(shaper *c) {
    size_t n = c->n;
    uint32_t pen = 0; /* wraps; only differences are used */
    for (size_t i = 0; i < n; i++) {
        c->buf[i].pen = pen;
        pen += (uint32_t)c->buf[i].x_advance;
    }
    for (size_t k = 0; k < n; k++) { /* in the text's order: bases first */
        txt_glyph *g = &c->buf[c->p->rtl ? n - 1 - k : k];
        if (!g->attach) continue;
        size_t b = g->attach - 1;
        const txt_glyph *base = &c->buf[c->p->rtl ? n - 1 - b : b];
        g->x_offset = saturate((int64_t)g->x_offset + base->x_offset + (int32_t)(base->pen - g->pen));
        add(&g->y_offset, base->y_offset);
    }
}

int txt_shape_run(const txt_plan *plan, const char *text, size_t len, txt_glyph *out, size_t cap, size_t *n,
                  txt_shared *shared, uint64_t *steps) {
    if (!plan || !plan->font || !n || (!text && len) || (!out && cap) || len > TXT_MAX_RUN) return TXT_EINVAL;
    shaper c;
    __builtin_memset(&c, 0, sizeof c);
    c.p = plan;
    c.f = plan->font;
    c.gdef = (txt_view){ c.f->data + c.f->gdef.off, c.f->gdef.len, 0 };
    c.buf = out;
    c.cap = cap;
    *n = 0;
    if (!characters(&c, text, len)) {
        *n = txt_shape_bound(len);
        return TXT_ENOSPACE;
    }
    size_t chars = c.n;
    c.most = chars * TXT_MAX_GROWTH + TXT_GROWTH_SLACK;
    uint64_t budget = TXT_WORK_BASE + (uint64_t)TXT_WORK_PER_CHAR * c.n;
    c.work = within(shared, budget);

    uint64_t first_work = c.work, used;
    apply_table(&c, c.f->gsub, plan->gsub, plan->n_gsub);
    used = first_work - c.work;
    pay(shared, used);
    if (c.nospace) {
        *n = txt_shape_bound(len);
        return TXT_ENOSPACE;
    }
    move_gap(&c, c.n);

    /* what shows nothing is gone before positions are worked out */
    size_t kept = 0;
    for (size_t i = 0; i < c.n; i++)
        if (!(out[i].flags & IGNORABLE)) out[kept++] = out[i];
    c.n = c.gap = kept;
    /* a variable font's advances are computed one by one, so they have steps
     * of their own: enough for any one glyph, and the run's share */
    uint64_t advances = within(shared, TXT_MAX_VAR_WORK + (uint64_t)TXT_WORK_PER_CHAR * chars);
    uint64_t first_advances = advances;
    for (size_t i = 0; i < kept; i++) {
        uint32_t advance = shared && plan->varied ? remembered(shared, c.f, &plan->in, out[i].glyph, &advances)
                                                  : txt_advance_work(c.f, &plan->in, out[i].glyph, &advances);
        out[i].x_advance = (int32_t)advance * 64;
        out[i].y_advance = out[i].x_offset = out[i].y_offset = 0;
        out[i].attach = 0;
    }

    pay(shared, first_advances - advances);
    c.gpos = 1;
    c.work = within(shared, c.work);
    first_work = c.work;
    apply_table(&c, c.f->gpos, plan->gpos, plan->n_gpos);
    used += first_work - c.work;
    pay(shared, first_work - c.work);
    /* an attached mark takes no room of its own */
    for (size_t i = 0; i < kept; i++)
        if (out[i].attach && (out[i].flags & CLASS) == MARK) out[i].x_advance = 0;

    if (plan->rtl)
        for (size_t i = 0; i < kept / 2; i++) {
            txt_glyph g = out[i];
            out[i] = out[kept - 1 - i];
            out[kept - 1 - i] = g;
        }
    attach(&c);
    *n = kept;
    if (steps) *steps = used;
    return TXT_OK;
}

int txt_shape(const txt_plan *plan, const char *text, size_t len, txt_glyph *out, size_t cap, size_t *n) {
    return txt_shape_run(plan, text, len, out, cap, n, NULL, NULL);
}
