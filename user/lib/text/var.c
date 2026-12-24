/* c2o-text: variable fonts (T2). Our own code, from the OpenType
 * specification: fvar, avar, gvar, HVAR, MVAR and the chapters on font
 * variations and their common formats.
 *
 * A place in a font's space is one number per axis in -1..1 (2.14). Each
 * set of deltas belongs to a region of that space; a region's scalar says
 * how much of its deltas apply here (16.16, 0..1). All of it is integer
 * arithmetic, so every compiler gets the same bits.
 *
 * The font is untrusted, as in font.c: every offset, count and packed run
 * is checked where it is read. A glyph's work is bounded: at most 4095
 * tuples a part, and for those that apply, TXT_MAX_VAR_WORK points looked at
 * or listed, all components of one glyph together. A variation store's
 * region lists are paid for from the caller's budget. */
#include "internal.h"
#pragma STDC FP_CONTRACT OFF

#define ONE 16384              /* 1.0 in 2.14 */
#define ONE16 65536            /* 1.0 in 16.16 */
#define LIMIT ((int64_t)1 << 60)

/* Saturating; a term is below 2^62. */
static void add(int64_t *sum, int64_t term) {
    int64_t v = *sum + term;
    *sum = v > LIMIT ? LIMIT : v < -LIMIT ? -LIMIT : v;
}

/* a / b to the nearest, halves away from zero; b > 0. */
static int64_t divide(int64_t a, int64_t b) { return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b); }

static int64_t s32(const uint8_t *p) {
    uint32_t v = u32(p);
    return v < 0x80000000u ? (int64_t)v : (int64_t)v - 0x100000000;
}

/* ---- opening ---- */

/* The variation tables that are there. A table of a version we don't know is
 * not used; one of a known version with a header that breaks its rules makes
 * the font bad. */
int txt_var_open(txt_font *f, txt_table fvar, txt_table avar, txt_table gvar, txt_table hvar, txt_table mvar) {
    const uint8_t *d = f->data;
    if (!fvar.len) return TXT_OK;
    const uint8_t *t = d + fvar.off;
    if (fvar.len < 16) return TXT_EFORMAT;
    if (u16(t) != 1) return TXT_OK;
    uint32_t at = u16(t + 4), count = u16(t + 8), size = u16(t + 10);
    if (!count) return TXT_OK;
    if (size < 20 || at > fvar.len || count > (fvar.len - at) / size) return TXT_EFORMAT;
    f->axis_count = (uint16_t)count;
    f->axis_size = (uint16_t)size;
    f->axes = fvar.off + at;
    if (count > TXT_MAX_AXES) return TXT_OK; /* drawn as it is */

    if (avar.len) {
        t = d + avar.off;
        if (avar.len < 8) return TXT_EFORMAT;
        if (u16(t) == 1 && u16(t + 6) == count) {
            uint32_t p = 8;
            for (uint32_t i = 0; i < count; i++) {
                if (avar.len - p < 2) return TXT_EFORMAT;
                uint32_t pairs = u16(t + p);
                p += 2;
                if (pairs > (avar.len - p) / 4) return TXT_EFORMAT;
                p += 4 * pairs;
            }
            f->avar = avar;
        }
    }
    if (gvar.len) {
        t = d + gvar.off;
        if (gvar.len < 20) return TXT_EFORMAT;
        if (u16(t) == 1) {
            uint32_t shared = u16(t + 6), shared_at = u32(t + 8), glyphs = u16(t + 12);
            uint32_t offsets = (glyphs + 1) * (u16(t + 14) & 1 ? 4 : 2);
            if (u16(t + 4) != count || glyphs != f->num_glyphs || offsets > gvar.len - 20) return TXT_EFORMAT;
            if (shared_at > gvar.len || shared > (gvar.len - shared_at) / (2 * count)) return TXT_EFORMAT;
            if (u32(t + 16) > gvar.len) return TXT_EFORMAT;
            f->gvar = gvar;
        }
    }
    if (hvar.len) {
        t = d + hvar.off;
        if (hvar.len < 20) return TXT_EFORMAT;
        if (u16(t) == 1) {
            if (u32(t + 4) > hvar.len || u32(t + 8) > hvar.len) return TXT_EFORMAT;
            f->hvar = hvar;
        }
    }
    if (mvar.len) {
        t = d + mvar.off;
        if (mvar.len < 12) return TXT_EFORMAT;
        uint32_t record = u16(t + 6), records = u16(t + 8), store = u16(t + 10);
        if (u16(t) == 1 && records) {
            if (record < 8 || records > (mvar.len - 12) / record) return TXT_EFORMAT;
            if (!store || store > mvar.len) return TXT_EFORMAT;
            f->mvar = mvar;
        }
    }
    return TXT_OK;
}

/* ---- axes and instances ---- */

int txt_axis_count(const txt_font *f) {
    if (!f) return TXT_EINVAL;
    return f->axis_count > TXT_MAX_AXES ? TXT_ELIMIT : f->axis_count;
}

/* An axis's three numbers (16.16). Out of order: the axis can't move. */
static const uint8_t *axis(const txt_font *f, uint32_t i, int64_t *min, int64_t *def, int64_t *max) {
    const uint8_t *r = f->data + f->axes + (size_t)i * f->axis_size;
    *min = s32(r + 4);
    *def = s32(r + 8);
    *max = s32(r + 12);
    if (*min > *def || *def > *max) *min = *max = *def;
    return r;
}

int txt_axis_info(const txt_font *f, uint32_t index, txt_axis *a) {
    if (!f || !a) return TXT_EINVAL;
    if (f->axis_count > TXT_MAX_AXES) return TXT_ELIMIT;
    if (index >= f->axis_count) return TXT_EINVAL;
    int64_t min, def, max;
    a->tag = u32(axis(f, index, &min, &def, &max));
    a->min = (float)min / 65536.0f;
    a->def = (float)def / 65536.0f;
    a->max = (float)max / 65536.0f;
    return TXT_OK;
}

int txt_instance_init(txt_instance *in, const txt_font *f) {
    if (!in) return TXT_EINVAL;
    __builtin_memset(in, 0, sizeof *in);
    if (!f) return TXT_EINVAL;
    return f->axis_count > TXT_MAX_AXES ? TXT_ELIMIT : TXT_OK;
}

/* avar's map for axis i, applied to n (16.16). Records that don't go up are
 * left out; a map without -1, 0 and 1 changes nothing. */
static int64_t remap(const txt_font *f, uint32_t i, int64_t n) {
    const uint8_t *p = f->data + f->avar.off + 8; /* walked by txt_var_open */
    while (i--) p += 2 + 4 * (size_t)u16(p);
    uint32_t pairs = u16(p);
    int64_t from = 0, to = 0, out = n;
    int have = 0, needed = 0, found = 0;
    for (uint32_t k = 0; k < pairs; k++) {
        int64_t a = 4 * (int64_t)s16(p + 2 + 4 * (size_t)k), b = 4 * (int64_t)s16(p + 4 + 4 * (size_t)k);
        if (have && (a <= from || b < to)) continue;
        if (a == b && (a == -ONE16 || a == 0 || a == ONE16)) needed |= a < 0 ? 1 : a ? 4 : 2;
        if (!found && a >= n) {
            out = a == n || !have ? b : to + divide((n - from) * (b - to), a - from);
            found = 1;
        }
        from = a;
        to = b;
        have = 1;
    }
    if (needed != 7) return n;
    return out > ONE16 ? ONE16 : out < -ONE16 ? -ONE16 : out;
}

/* A value in the axis's own units to -1..1 (2.14), as the specification
 * says: in 16.16, then avar, then (v + 2) >> 2. */
static int16_t normalize(const txt_font *f, uint32_t i, float value) {
    int64_t min, def, max;
    axis(f, i, &min, &def, &max);
    double v = (double)value * 65536.0;
    if (v < (double)min) v = (double)min;
    if (v > (double)max) v = (double)max;
    v += 0.5; /* to 16.16, halves up */
    int64_t t = (int64_t)v;
    if ((double)t > v) t--;
    int64_t n = 0;
    if (t < def) n = -divide((def - t) * ONE16, def - min);
    else if (t > def) n = divide((t - def) * ONE16, max - def);
    if (f->avar.len) n = remap(f, i, n);
    n += 2;
    return (int16_t)(n >= 0 ? n / 4 : -((-n + 3) / 4));
}

int txt_instance_set(txt_instance *in, const txt_font *f, uint32_t tag, float value) {
    if (!in || !f) return TXT_EINVAL;
    if (f->axis_count > TXT_MAX_AXES) return TXT_ELIMIT;
    if (!gfx_isfinite(value)) return TXT_EINVAL;
    int found = 0;
    for (uint32_t i = 0; i < f->axis_count; i++) {
        if (u32(f->data + f->axes + (size_t)i * f->axis_size) != tag) continue;
        in->coord[i] = normalize(f, i, value);
        found = 1;
    }
    return found ? TXT_OK : TXT_EINVAL;
}

/* Not the default instance, of a font we vary. */
int txt_var_active(const txt_font *f, const txt_instance *in) {
    if (!in || f->axis_count > TXT_MAX_AXES) return 0;
    for (uint32_t i = 0; i < f->axis_count; i++)
        if (in->coord[i]) return 1;
    return 0;
}

/* ---- regions ---- */

/* A region's scalar (16.16). peak, start and end point at the first axis's
 * 2.14 numbers, `step` bytes apart; start and end NULL: the region runs from
 * zero to the peak. */
static int64_t scalar(const int16_t *coord, uint32_t axes, const uint8_t *peak, const uint8_t *start,
                      const uint8_t *end, uint32_t step) {
    int64_t all = ONE16;
    for (uint32_t i = 0; i < axes; i++) {
        int32_t v = coord[i], p = s16(peak + (size_t)i * step);
        int32_t s = start ? s16(start + (size_t)i * step) : p < 0 ? p : 0;
        int32_t e = end ? s16(end + (size_t)i * step) : p > 0 ? p : 0;
        if (s > p || p > e || (s < 0 && e > 0) || !p) continue; /* the axis doesn't count */
        if (v < s || v > e) return 0;
        if (v == p) continue;
        int64_t one = v < p ? divide((int64_t)(v - s) * ONE16, p - s) : divide((int64_t)(e - v) * ONE16, e - p);
        all = (all * one + ONE16 / 2) / ONE16;
    }
    return all;
}

/* ---- packed numbers ---- */

typedef struct {
    const uint8_t *p, *end;
    uint32_t left;             /* numbers still to come */
    uint32_t run, words, last;
    int all;                   /* every point, with no list */
} point_list;

/* The count at the start of a packed point list. */
static int open_points(point_list *l, const uint8_t *p, const uint8_t *end) {
    __builtin_memset(l, 0, sizeof *l);
    l->end = end;
    if (p >= end) return TXT_EFORMAT;
    uint32_t c = *p++;
    if (!c) l->all = 1;
    else if (c & 0x80) {
        if (p >= end) return TXT_EFORMAT;
        c = (c & 0x7f) << 8 | *p++;
    }
    l->p = p;
    l->left = c;
    return TXT_OK;
}

/* The next number, which must be below `limit`. */
static int next_point(point_list *l, uint32_t limit, uint32_t *out) {
    if (!l->run) {
        if (l->p >= l->end) return TXT_EFORMAT;
        uint32_t control = *l->p++;
        l->words = control & 0x80;
        l->run = (control & 0x7f) + 1;
        if (l->run > l->left) return TXT_EFORMAT;
    }
    uint32_t size = l->words ? 2 : 1;
    if ((size_t)(l->end - l->p) < size) return TXT_EFORMAT;
    l->last += l->words ? u16(l->p) : *l->p; /* steps up; below limit before each, so no overflow */
    l->p += size;
    l->run--;
    l->left--;
    if (l->last >= limit) return TXT_EFORMAT;
    *out = l->last;
    return TXT_OK;
}

typedef struct {
    const uint8_t *p, *end;
    uint32_t run, control;
} delta_list;

static int next_delta(delta_list *l, int32_t *out) {
    if (!l->run) {
        if (l->p >= l->end) return TXT_EFORMAT;
        l->control = *l->p++;
        l->run = (l->control & 0x3f) + 1;
    }
    l->run--;
    if (l->control & 0x80) { *out = 0; return TXT_OK; }
    uint32_t size = l->control & 0x40 ? 2 : 1;
    if ((size_t)(l->end - l->p) < size) return TXT_EFORMAT;
    *out = size == 2 ? s16(l->p) : *l->p < 128 ? *l->p : *l->p - 256;
    l->p += size;
    return TXT_OK;
}

/* ---- inferred deltas ---- */

/* The move (16.16) of a point at c between two given points at c1 and c2
 * with deltas d1 and d2, in one direction. */
static int64_t infer(int64_t c, int64_t c1, int64_t c2, int32_t d1, int32_t d2) {
    if (c1 == c2) return d1 == d2 ? (int64_t)d1 * ONE16 : 0;
    if (c1 > c2) {
        int64_t t = c1;
        c1 = c2;
        c2 = t;
        int32_t u = d1;
        d1 = d2;
        d2 = u;
    }
    if (c <= c1) return (int64_t)d1 * ONE16;
    if (c >= c2) return (int64_t)d2 * ONE16;
    int64_t part = divide((c - c1) * (1 << 30), c2 - c1); /* 0 .. 2^30 */
    return (int64_t)d1 * ONE16 + divide(((int64_t)d2 - d1) * part, 1 << 14);
}

/* One tuple's deltas of a simple glyph, scaled by s and added to the moves:
 * given points take their own, the others of a contour are inferred from
 * the given ones before and after them, going round. */
static void apply_contours(const txt_points *pt, int64_t s) {
    uint32_t from = 0;
    for (uint32_t c = 0; c < pt->contours; c++) {
        uint32_t to = pt->ends[c] - pt->first; /* the last point; ends go up */
        uint32_t first = from;
        while (first <= to && !pt->given[first]) first++;
        for (uint32_t a = first; a <= to;) {
            add(&pt->x[a], (int64_t)pt->tx[a] * ONE16 * s);
            add(&pt->y[a], (int64_t)pt->ty[a] * ONE16 * s);
            uint32_t b = a;
            do b = b == to ? from : b + 1;
            while (!pt->given[b]);
            for (uint32_t i = a == to ? from : a + 1; i != b; i = i == to ? from : i + 1) {
                add(&pt->x[i], infer((int64_t)pt->pts[i].x, (int64_t)pt->pts[a].x, (int64_t)pt->pts[b].x,
                                     pt->tx[a], pt->tx[b]) * s);
                add(&pt->y[i], infer((int64_t)pt->pts[i].y, (int64_t)pt->pts[a].y, (int64_t)pt->pts[b].y,
                                     pt->ty[a], pt->ty[b]) * s);
            }
            if (b <= a) break; /* round the contour */
            a = b;
        }
        from = to + 1;
    }
}

/* ---- gvar ---- */


/* One tuple that applies: its points (of its own or the shared ones), then
 * the x deltas of all of them, then the y deltas. */
static int tuple(const txt_points *pt, point_list list, const uint8_t *deltas, const uint8_t *end, int64_t s,
                 txt_phantoms *ph, uint32_t *work) {
    uint32_t n = pt->n, total = n + 4;
    uint32_t count = list.all ? total : list.left;
    if (total + count > TXT_MAX_VAR_WORK - *work) return TXT_ELIMIT;
    *work += total + count;

    delta_list dx = { deltas, end, 0, 0 };
    delta_list dy = dx;
    int32_t x, y;
    int e;
    for (uint32_t k = 0; k < count; k++)
        if ((e = next_delta(&dy, &x))) return e;

    int inferred = pt->ends && !list.all;
    if (inferred && n) {
        __builtin_memset(pt->tx, 0, n * sizeof *pt->tx);
        __builtin_memset(pt->ty, 0, n * sizeof *pt->ty);
        __builtin_memset(pt->given, 0, n);
    }
    for (uint32_t k = 0; k < count; k++) {
        uint32_t p = k;
        if (!list.all && (e = next_point(&list, total, &p))) return e;
        if ((e = next_delta(&dx, &x)) || (e = next_delta(&dy, &y))) return e;
        if (p >= n) { /* a phantom point; only the two ends of the advance matter */
            if (p == n) add(&ph->x0, (int64_t)x * ONE16 * s);
            if (p == n + 1) add(&ph->x1, (int64_t)x * ONE16 * s);
        } else if (!pt->x) {
            continue;
        } else if (inferred) { /* listed at most 32767 times: no overflow */
            pt->tx[p] += x;
            pt->ty[p] += y;
            pt->given[p] = 1;
        } else {
            add(&pt->x[p], (int64_t)x * ONE16 * s);
            add(&pt->y[p], (int64_t)y * ONE16 * s);
        }
    }
    if (dy.run) return TXT_EFORMAT; /* a run longer than the deltas */
    if (inferred && pt->x) apply_contours(pt, s);
    return TXT_OK;
}

int txt_gvar_glyph(const txt_font *f, const int16_t *coord, uint32_t glyph, const txt_points *pt,
                   txt_phantoms *ph, uint32_t *work) {
    ph->x0 = ph->x1 = 0;
    ph->read = 0;
    if (!f->gvar.len) return TXT_OK;
    const uint8_t *t = f->data + f->gvar.off; /* the header checked by txt_var_open */
    uint32_t axes = f->axis_count, shared_count = u16(t + 6), array = u32(t + 16), a, b;
    const uint8_t *shared = t + u32(t + 8);
    if (u16(t + 14) & 1) {
        a = u32(t + 20 + 4 * (size_t)glyph);
        b = u32(t + 24 + 4 * (size_t)glyph);
    } else {
        a = 2 * u16(t + 20 + 2 * (size_t)glyph);
        b = 2 * u16(t + 22 + 2 * (size_t)glyph);
    }
    if (a > b || b > f->gvar.len - array) return TXT_EFORMAT;
    if (a == b) return TXT_OK;
    const uint8_t *g = t + array + a;
    uint32_t len = b - a;
    int e;
    if (len < 4) return TXT_EFORMAT;
    uint32_t count = u16(g) & 0x0fff, data = u16(g + 2), head = 4;
    if (data > len) return TXT_EFORMAT;
    ph->read = count * axes; /* what reading the headers costs */

    /* the point numbers shared by tuples start the data */
    point_list common = { 0 };
    int have_common = u16(g) & 0x8000;
    if (have_common) {
        if ((e = open_points(&common, g + data, g + len))) return e;
        point_list skip = common;
        uint32_t p;
        ph->read += skip.left;
        while (skip.left && !skip.all)
            if ((e = next_point(&skip, pt->n + 4, &p))) return e;
        data = (uint32_t)(skip.p - g);
    }

    for (uint32_t i = 0; i < count; i++) {
        if (len - head < 4) return TXT_EFORMAT;
        uint32_t size = u16(g + head), index = u16(g + head + 2);
        head += 4;
        const uint8_t *peak, *start = NULL, *end = NULL;
        if (index & 0x8000) {
            if (len - head < 2 * axes) return TXT_EFORMAT;
            peak = g + head;
            head += 2 * axes;
        } else {
            if ((index & 0x0fff) >= shared_count) return TXT_EFORMAT;
            peak = shared + 2 * (size_t)axes * (index & 0x0fff);
        }
        if (index & 0x4000) {
            if (len - head < 4 * axes) return TXT_EFORMAT;
            start = g + head;
            end = g + head + 2 * axes;
            head += 4 * axes;
        }
        if (size > len - data) return TXT_EFORMAT;
        const uint8_t *p = g + data, *stop = p + size;
        data += size;
        int64_t s = scalar(coord, axes, peak, start, end, 2);
        if (!s) continue;
        point_list list = common;
        if (index & 0x2000) {
            if ((e = open_points(&list, p, stop))) return e;
            point_list skip = list; /* the deltas follow the numbers */
            uint32_t q;
            while (skip.left && !skip.all)
                if ((e = next_point(&skip, pt->n + 4, &q))) return e;
            p = skip.p;
        } else if (!have_common) {
            return TXT_EFORMAT;
        }
        if ((e = tuple(pt, list, p, stop, s, ph, work))) return e;
    }
    return TXT_OK;
}

/* ---- the item variation store (HVAR, MVAR) ---- */

/* The move (2^-32 units) of delta set outer/inner of the store that starts
 * at offset `at` of the table. */
int txt_store_move(const txt_font *f, txt_table table, uint32_t at, const int16_t *coord, uint32_t outer,
                   uint32_t inner, int64_t *move, uint64_t *budget) {
    *move = 0;
    if (outer == 0xffff && inner == 0xffff) return TXT_OK; /* no variation */
    const uint8_t *s = f->data + table.off + at;
    uint32_t len = table.len - at, axes = f->axis_count; /* at <= table.len */
    if (len < 8 || u16(s) != 1) return TXT_EFORMAT;
    uint32_t list = u32(s + 2), subtables = u16(s + 6);
    if (subtables > (len - 8) / 4 || outer >= subtables) return TXT_EFORMAT;
    uint32_t off = u32(s + 8 + 4 * (size_t)outer);
    if (!off) return TXT_OK;
    if (list > len || len - list < 4 || u16(s + list) != axes) return TXT_EFORMAT;
    uint32_t regions = u16(s + list + 2);
    if (regions > (len - list - 4) / (6 * axes)) return TXT_EFORMAT;
    if (off > len || len - off < 6) return TXT_EFORMAT;
    const uint8_t *d = s + off;
    uint32_t items = u16(d), words = u16(d + 2), count = u16(d + 4);
    if (words > count || inner >= items) return TXT_EFORMAT; /* the long form (bit 15) is COLR's only */
    uint32_t row = count + words, start = 6 + 2 * count;
    if (len - off < start || (uint64_t)row * (inner + 1) > len - off - start) return TXT_EFORMAT;
    const uint8_t *v = d + start + (size_t)row * inner;
    /* a set may list 65535 regions of TXT_MAX_AXES axes: pay first */
    uint64_t cost = (uint64_t)count * axes;
    if (cost > *budget) {
        *budget = 0;
        return TXT_ELIMIT;
    }
    *budget -= cost;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t r = u16(d + 6 + 2 * (size_t)i);
        if (r >= regions) return TXT_EFORMAT;
        const uint8_t *c = s + list + 4 + 6 * (size_t)axes * r; /* start, peak, end per axis */
        int64_t k = scalar(coord, axes, c + 2, c, c + 4, 6);
        int32_t delta = i < words ? s16(v + 2 * (size_t)i) : v[words + i] < 128 ? v[words + i] : v[words + i] - 256;
        add(move, delta * k * ONE16);
    }
    return TXT_OK;
}

/* The advance's move from HVAR, which must be there. */
int txt_hvar_advance(const txt_font *f, const int16_t *coord, uint32_t glyph, int64_t *move, uint64_t *budget) {
    const uint8_t *t = f->data + f->hvar.off;
    uint32_t len = f->hvar.len, at = u32(t + 8), outer = 0, inner = glyph;
    *move = 0;
    if (at) {
        const uint8_t *m = t + at; /* at <= len */
        uint32_t room = len - at;
        if (room < 4 || m[0] > 1) return TXT_EFORMAT;
        uint32_t head = m[0] ? 6 : 4;
        if (room < head) return TXT_EFORMAT;
        uint32_t count = m[0] ? u32(m + 2) : u16(m + 2);
        if (!count) return TXT_OK;
        uint32_t size = (m[1] >> 4 & 3) + 1, bits = (m[1] & 15) + 1;
        uint32_t i = glyph < count ? glyph : count - 1;
        if ((i + 1) * size > room - head) return TXT_EFORMAT; /* i < 65536 */
        uint32_t entry = 0;
        for (uint32_t k = 0; k < size; k++) entry = entry << 8 | m[head + i * size + k];
        outer = entry >> bits;
        inner = entry & ((1u << bits) - 1);
    }
    return txt_store_move(f, f->hvar, u32(t + 4), coord, outer, inner, move, budget);
}

/* ---- metrics ---- */

static int16_t moved(int16_t v, int64_t move) {
    int64_t half = (int64_t)1 << 31, one = (int64_t)1 << 32;
    int64_t n = v * one + move + half; /* to the nearest unit, halves up */
    n = n >= 0 ? n / one : -((-n + one - 1) / one);
    return (int16_t)(n > 32767 ? 32767 : n < -32768 ? -32768 : n);
}

static void vary_metric(const txt_font *f, const int16_t *coord, uint32_t tag, int16_t *value) {
    const uint8_t *t = f->data + f->mvar.off; /* checked by txt_var_open */
    uint32_t size = u16(t + 6), count = u16(t + 8);
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *r = t + 12 + (size_t)size * i;
        if (u32(r) != tag) continue;
        int64_t move;
        uint64_t budget = UINT64_MAX; /* at most three of these a call */
        if (!txt_store_move(f, f->mvar, u16(t + 10), coord, u16(r + 4), u16(r + 6), &move, &budget))
            *value = moved(*value, move);
        return;
    }
}

void txt_metrics_at(const txt_font *f, const txt_instance *in, txt_metrics *m) {
    if (!m) return;
    __builtin_memset(m, 0, sizeof *m);
    if (!f) return;
    *m = (txt_metrics){ f->ascent, f->descent, f->line_gap };
    /* MVAR's tags for these are OS/2's sTypo values; hhea's don't vary */
    if (!f->typo_metrics || !f->mvar.len || !txt_var_active(f, in)) return;
    vary_metric(f, in->coord, TXT_TAG('h', 'a', 's', 'c'), &m->ascent);
    vary_metric(f, in->coord, TXT_TAG('h', 'd', 's', 'c'), &m->descent);
    vary_metric(f, in->coord, TXT_TAG('h', 'l', 'g', 'p'), &m->line_gap);
}
