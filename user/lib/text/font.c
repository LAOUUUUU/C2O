/* c2o-text: opening a TrueType font, the character map, metrics and glyph
 * outlines (T1). Our own code, from the OpenType specification's tables:
 * the table directory and collections, head, maxp, hhea, hmtx, OS/2, cmap
 * formats 4 and 12, loca and glyf.
 *
 * For an instance of a variable font (var.c) the glyph's points are moved as
 * they are read, before any composite transforms them.
 *
 * The font is untrusted. txt_font_open checks that every table is inside
 * the file and that the fixed-size tables are long enough; everything that
 * depends on a character or a glyph (cmap subtables, loca, glyf) is checked
 * where it is read. All numbers in the file are big-endian and read byte by
 * byte. */
#include "internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */

#define TAG TXT_TAG

static int is_truetype(uint32_t version) { return version == 0x00010000 || version == TAG('t', 'r', 'u', 'e'); }

/* ---- the file ---- */

int txt_font_count(const void *data, size_t size) {
    const uint8_t *d = data;
    if (!d) return TXT_EINVAL;
    if (size < 12) return TXT_EFORMAT;
    uint32_t version = u32(d);
    if (version == TAG('t', 't', 'c', 'f')) {
        uint32_t major = u16(d + 4), n = u32(d + 8);
        if (major != 1 && major != 2) return TXT_EUNSUPPORTED;
        if (!n || n > (size - 12) / 4 || n > 0x7fffffffu) return TXT_EFORMAT;
        return (int)n;
    }
    if (version == TAG('O', 'T', 'T', 'O')) return TXT_EUNSUPPORTED;
    return is_truetype(version) ? 1 : TXT_EFORMAT;
}

/* ---- cmap ---- */

/* The length of a usable subtable at offset `at` of a cmap of `len` bytes,
 * or 0. Its arrays are then inside that length. */
static uint32_t subtable_length(const uint8_t *cmap, uint32_t len, uint32_t at, uint32_t format) {
    if (at > len || len - at < 16 || u16(cmap + at) != format) return 0;
    const uint8_t *s = cmap + at;
    uint32_t room = len - at;
    if (format == 12) {
        uint32_t n = u32(s + 4), groups = u32(s + 12);
        return n >= 16 && n <= room && groups <= (n - 16) / 12 ? n : 0;
    }
    uint32_t n = u16(s + 2), twice = u16(s + 6);
    return n <= room && twice >= 2 && !(twice & 1) && 16 + 4 * twice <= n ? n : 0;
}

/* Picks the subtable: format 12 before format 4, the Windows platform
 * before the Unicode one. None is not an error. */
static int choose_cmap(txt_font *f) {
    const uint8_t *c = f->data + f->cmap.off;
    uint32_t len = f->cmap.len;
    if (len < 4) return TXT_EFORMAT;
    uint32_t n = u16(c + 2);
    if (4 + 8 * n > len) return TXT_EFORMAT;
    int best = 4;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *r = c + 4 + 8 * i;
        uint32_t platform = u16(r), encoding = u16(r + 2), at = u32(r + 4);
        for (int rank = 0; rank < best; rank++) {
            uint32_t format = rank < 2 ? 12 : 4;
            int named = rank & 1 ? platform == 0 : platform == 3 && encoding == (rank ? 1u : 10u);
            if (!named || !subtable_length(c, len, at, format)) continue;
            best = rank;
            f->cmap_format = (uint16_t)format;
            f->cmap_sub = f->cmap.off + at;
            break;
        }
    }
    return TXT_OK;
}

/* Format 4: segments of the Basic Multilingual Plane. The search halves its
 * range every step, so unsorted segments give wrong answers, not loops. */
static uint32_t lookup4(const uint8_t *s, uint32_t c) {
    if (c > 0xffff) return 0;
    uint32_t len = u16(s + 2), count = u16(s + 6) / 2;
    uint32_t ends = 14, starts = ends + 2 * count + 2, deltas = starts + 2 * count, ranges = deltas + 2 * count;
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (u16(s + ends + 2 * mid) < c) lo = mid + 1;
        else hi = mid;
    }
    if (lo == count) return 0;
    uint32_t start = u16(s + starts + 2 * lo), delta = u16(s + deltas + 2 * lo), range = u16(s + ranges + 2 * lo);
    if (c < start) return 0;
    if (!range) return (c + delta) & 0xffff;
    uint32_t at = ranges + 2 * lo + range + 2 * (c - start); /* from the offset's own place */
    if (at > len || len - at < 2) return 0;
    uint32_t g = u16(s + at);
    return g ? (g + delta) & 0xffff : 0;
}

/* Format 12: groups of the whole code space. */
static uint32_t lookup12(const uint8_t *s, uint32_t c, uint32_t num_glyphs) {
    uint32_t count = u32(s + 12), lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (u32(s + 16 + 12 * (size_t)mid + 4) < c) lo = mid + 1;
        else hi = mid;
    }
    if (lo == count) return 0;
    const uint8_t *g = s + 16 + 12 * (size_t)lo;
    uint32_t start = u32(g), first = u32(g + 8);
    if (c < start || first >= num_glyphs || c - start >= num_glyphs - first) return 0;
    return first + (c - start);
}

uint32_t txt_glyph_index(const txt_font *f, uint32_t codepoint) {
    if (!f || !f->cmap_format) return 0;
    const uint8_t *s = f->data + f->cmap_sub;
    uint32_t g = f->cmap_format == 12 ? lookup12(s, codepoint, f->num_glyphs) : lookup4(s, codepoint);
    return g < f->num_glyphs ? g : 0;
}

/* ---- opening ---- */

enum { T_HEAD, T_MAXP, T_HHEA, T_HMTX, T_CMAP, T_LOCA, T_GLYF, T_REQUIRED,
       T_OS2 = T_REQUIRED, T_FVAR, T_AVAR, T_GVAR, T_HVAR, T_MVAR,
       T_GDEF, T_GSUB, T_GPOS, T_COUNT };

static int open_font(txt_font *f, const uint8_t *d, size_t size, uint32_t index) {
    int fonts = txt_font_count(d, size);
    if (fonts < 0) return fonts;
    if (index >= (uint32_t)fonts) return TXT_EINVAL;
    size_t dir = 0;
    if (u32(d) == TAG('t', 't', 'c', 'f')) dir = u32(d + 12 + 4 * (size_t)index);
    if (dir > size || size - dir < 12) return TXT_EFORMAT;
    if (u32(d + dir) == TAG('O', 'T', 'T', 'O')) return TXT_EUNSUPPORTED;
    if (!is_truetype(u32(d + dir))) return TXT_EFORMAT;
    uint32_t n = u16(d + dir + 4);
    if (n > (size - dir - 12) / 16) return TXT_EFORMAT;

    static const uint32_t tags[T_COUNT] = {
        TAG('h', 'e', 'a', 'd'), TAG('m', 'a', 'x', 'p'), TAG('h', 'h', 'e', 'a'), TAG('h', 'm', 't', 'x'),
        TAG('c', 'm', 'a', 'p'), TAG('l', 'o', 'c', 'a'), TAG('g', 'l', 'y', 'f'), TAG('O', 'S', '/', '2'),
        TAG('f', 'v', 'a', 'r'), TAG('a', 'v', 'a', 'r'), TAG('g', 'v', 'a', 'r'), TAG('H', 'V', 'A', 'R'),
        TAG('M', 'V', 'A', 'R'), TAG('G', 'D', 'E', 'F'), TAG('G', 'S', 'U', 'B'), TAG('G', 'P', 'O', 'S'),
    };
    txt_table t[T_COUNT];
    __builtin_memset(t, 0, sizeof t);
    uint32_t found = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *r = d + dir + 12 + 16 * (size_t)i;
        uint32_t tag = u32(r), off = u32(r + 8), len = u32(r + 12);
        if (off > size || len > size - off) return TXT_EFORMAT;
        for (int k = 0; k < T_COUNT; k++)
            if (tag == tags[k] && !(found & 1u << k)) {
                found |= 1u << k;
                t[k] = (txt_table){ off, len };
            }
    }
    /* glyf may be empty (no glyph has an outline), but must be there */
    if ((found & ((1u << T_REQUIRED) - 1)) != (1u << T_REQUIRED) - 1) return TXT_EFORMAT;

    if (t[T_HEAD].len < 54 || t[T_MAXP].len < 6 || t[T_HHEA].len < 36) return TXT_EFORMAT;
    const uint8_t *head = d + t[T_HEAD].off, *hhea = d + t[T_HHEA].off;
    uint32_t upem = u16(head + 18), loca_format = u16(head + 50);
    uint32_t glyphs = u16(d + t[T_MAXP].off + 4), metrics = u16(hhea + 34);
    if (upem < 16 || upem > 16384 || loca_format > 1) return TXT_EFORMAT;
    if (metrics < 1 || metrics > glyphs) return TXT_EFORMAT;
    if (t[T_HMTX].len < 4 * metrics + 2 * (glyphs - metrics)) return TXT_EFORMAT;
    if (t[T_LOCA].len < (glyphs + 1) * (loca_format ? 4 : 2)) return TXT_EFORMAT;

    f->data = d;
    f->size = size;
    f->hmtx = t[T_HMTX];
    f->cmap = t[T_CMAP];
    f->loca = t[T_LOCA];
    f->glyf = t[T_GLYF];
    f->gdef = t[T_GDEF]; /* checked where otl.c and shape.c read them */
    f->gsub = t[T_GSUB];
    f->gpos = t[T_GPOS];
    f->units_per_em = (uint16_t)upem;
    f->num_glyphs = (uint16_t)glyphs;
    f->num_hmetrics = (uint16_t)metrics;
    f->long_loca = (uint8_t)loca_format;
    f->ascent = (int16_t)s16(hhea + 4);
    f->descent = (int16_t)s16(hhea + 6);
    f->line_gap = (int16_t)s16(hhea + 8);
    /* OS/2 fsSelection bit 7, USE_TYPO_METRICS: the sTypo values instead */
    const uint8_t *os2 = d + t[T_OS2].off;
    if (t[T_OS2].len >= 74 && u16(os2 + 62) & 0x80) {
        f->ascent = (int16_t)s16(os2 + 68);
        f->descent = (int16_t)s16(os2 + 70);
        f->line_gap = (int16_t)s16(os2 + 72);
        f->typo_metrics = 1;
    }
    int e = txt_var_open(f, t[T_FVAR], t[T_AVAR], t[T_GVAR], t[T_HVAR], t[T_MVAR]);
    return e ? e : choose_cmap(f);
}

/* The ids of opened fonts, so that caches can tell fonts apart after their
 * memory is used again. The library's one writable global. */
static uint64_t last_id;

int txt_font_open(txt_font *f, const void *data, size_t size, uint32_t index) {
    if (!f) return TXT_EINVAL;
    __builtin_memset(f, 0, sizeof *f);
    int e = data ? open_font(f, data, size, index) : TXT_EINVAL;
    if (e) __builtin_memset(f, 0, sizeof *f);
    else f->id = __atomic_add_fetch(&last_id, 1, __ATOMIC_RELAXED);
    return e;
}

/* ---- horizontal metrics ---- */

/* hmtx: num_hmetrics pairs (advance, left side bearing), then the side
 * bearings of the other glyphs, which share the last advance. */
uint16_t txt_advance(const txt_font *f, uint32_t glyph) {
    if (!f || glyph >= f->num_glyphs) return 0;
    if (glyph >= f->num_hmetrics) glyph = f->num_hmetrics - 1u;
    return (uint16_t)u16(f->data + f->hmtx.off + 4 * (size_t)glyph);
}

static int32_t side_bearing(const txt_font *f, uint32_t glyph) {
    const uint8_t *h = f->data + f->hmtx.off;
    if (glyph < f->num_hmetrics) return s16(h + 4 * (size_t)glyph + 2);
    return s16(h + 4 * (size_t)f->num_hmetrics + 2 * (size_t)(glyph - f->num_hmetrics));
}

/* ---- outlines ---- */

/* A glyph's bytes in glyf, from loca. len 0: the glyph is empty. */
static int glyph_bytes(const txt_font *f, uint32_t glyph, const uint8_t **p, uint32_t *len) {
    const uint8_t *loca = f->data + f->loca.off;
    uint32_t a, b;
    if (f->long_loca) {
        a = u32(loca + 4 * (size_t)glyph);
        b = u32(loca + 4 * (size_t)glyph + 4);
    } else { /* short offsets are stored halved */
        a = 2 * u16(loca + 2 * (size_t)glyph);
        b = 2 * u16(loca + 2 * (size_t)glyph + 2);
    }
    if (a > b || b > f->glyf.len || (a != b && b - a < 10)) return TXT_EFORMAT;
    *p = f->data + f->glyf.off + a;
    *len = b - a;
    return TXT_OK;
}

/* One glyph's points, all components together, in font units with y up. */
typedef struct {
    const txt_font *f;
    gfx_allocator al;
    gfx_point *pts;
    uint8_t *on;                   /* 1: on the curve */
    uint32_t *ends;                /* each contour's last point */
    uint32_t npts, cap_pts, nends, cap_ends;
    uint32_t components;
    uint32_t decoded;              /* contours and points read, also when that fails */
    const int16_t *coord;          /* the instance's; NULL: the default */
    uint32_t work;                 /* variation steps spent */
    uint64_t read;                 /* and tuple headers and shared numbers read */
} outline;

static void release(outline *o, void *p) { if (p) o->al.free(p, o->al.user); }

/* A larger copy of an array; the old one is freed. NULL: refused. */
static void *enlarge(outline *o, void *old, size_t used, size_t size) {
    void *n = o->al.alloc(size, o->al.user);
    if (!n) return NULL;
    if (used) __builtin_memcpy(n, old, used);
    release(o, old);
    return n;
}

static uint32_t capacity(uint32_t cap, uint32_t need) {
    if (!cap) cap = 64;
    while (cap < need) cap *= 2;
    return cap;
}

/* Room for npts more points and nends more contours. The limit on points
 * also limits the contours: each has at least one. */
static int reserve(outline *o, uint32_t npts, uint32_t nends) {
    if (npts > TXT_MAX_POINTS - o->npts) return TXT_ELIMIT;
    if (o->npts + npts > o->cap_pts) {
        uint32_t cap = capacity(o->cap_pts, o->npts + npts);
        gfx_point *p = enlarge(o, o->pts, o->npts * sizeof *p, cap * sizeof *p);
        if (!p) return TXT_ENOMEM;
        o->pts = p;
        uint8_t *on = enlarge(o, o->on, o->npts, cap);
        if (!on) return TXT_ENOMEM;
        o->on = on;
        o->cap_pts = cap;
    }
    if (o->nends + nends > o->cap_ends) {
        uint32_t cap = capacity(o->cap_ends, o->nends + nends);
        uint32_t *e = enlarge(o, o->ends, o->nends * sizeof *e, cap * sizeof *e);
        if (!e) return TXT_ENOMEM;
        o->ends = e;
        o->cap_ends = cap;
    }
    return TXT_OK;
}

enum { ON_CURVE = 0x01, X_SHORT = 0x02, Y_SHORT = 0x04, REPEAT = 0x08, X_SAME = 0x10, Y_SAME = 0x20 };

/* One axis: each point is a step from the one before. The sum can't
 * overflow: at most 65536 steps, each in -32768..32767. */
static int coordinates(outline *o, uint32_t first, uint32_t n, const uint8_t *g, uint32_t len,
                       uint32_t *at, int axis) {
    uint8_t is_short = axis ? Y_SHORT : X_SHORT, same = axis ? Y_SAME : X_SAME;
    int32_t v = 0;
    for (uint32_t i = first; i < first + n; i++) {
        uint8_t fl = o->on[i];
        if (fl & is_short) { /* one byte, and the "same" bit is its sign */
            if (*at >= len) return TXT_EFORMAT;
            int32_t d = g[(*at)++];
            v += fl & same ? d : -d;
        } else if (!(fl & same)) {
            if (len - *at < 2) return TXT_EFORMAT;
            v += s16(g + *at);
            *at += 2;
        }
        if (axis) o->pts[i].y = (float)v;
        else o->pts[i].x = (float)v;
    }
    return TXT_OK;
}

static int simple(outline *o, const uint8_t *g, uint32_t len, uint32_t contours) {
    uint32_t at = 10;
    if (2 * contours + 2 > len - at) return TXT_EFORMAT; /* the ends and the instruction length */
    o->decoded += contours;
    uint32_t n = 0;
    for (uint32_t i = 0; i < contours; i++, at += 2) {
        uint32_t end = u16(g + at);
        if (end < n) return TXT_EFORMAT; /* not increasing */
        n = end + 1;
    }
    uint32_t skip = u16(g + at);
    at += 2;
    if (skip > len - at) return TXT_EFORMAT;
    at += skip;
    int e = reserve(o, n, contours);
    if (e) return e;
    o->decoded += n;
    uint32_t first = o->npts;
    for (uint32_t i = 0; i < contours; i++) o->ends[o->nends++] = first + u16(g + 10 + 2 * i);
    /* the flags, kept where the on-curve marks go */
    for (uint32_t i = 0; i < n;) {
        if (at >= len) return TXT_EFORMAT;
        uint8_t fl = g[at++];
        uint32_t run = 1;
        if (fl & REPEAT) {
            if (at >= len) return TXT_EFORMAT;
            run += g[at++];
        }
        if (run > n - i) return TXT_EFORMAT;
        while (run--) o->on[first + i++] = fl;
    }
    if ((e = coordinates(o, first, n, g, len, &at, 0))) return e;
    if ((e = coordinates(o, first, n, g, len, &at, 1))) return e;
    for (uint32_t i = 0; i < n; i++) o->on[first + i] &= ON_CURVE;
    o->npts += n;
    return TXT_OK;
}

enum {
    ARGS_ARE_WORDS = 0x0001, ARGS_ARE_XY = 0x0002, HAVE_SCALE = 0x0008, MORE_COMPONENTS = 0x0020,
    HAVE_XY_SCALE = 0x0040, HAVE_2X2 = 0x0080, SCALED_OFFSET = 0x0800, UNSCALED_OFFSET = 0x1000,
};

static int decode(outline *o, uint32_t glyph, int depth, txt_phantoms *ph);

enum { USE_MY_METRICS = 0x0200 };

/* The bytes of a component record after its flags and glyph. */
static uint32_t component_size(uint32_t flags) {
    uint32_t args = flags & ARGS_ARE_WORDS ? 4 : 2;
    uint32_t values = flags & HAVE_SCALE ? 1 : flags & HAVE_XY_SCALE ? 2 : flags & HAVE_2X2 ? 4 : 0;
    return args + 2 * values;
}

/* A composite's components, counted and checked; and the one whose metrics
 * it takes (num_glyphs: none). */
static int components(const txt_font *f, const uint8_t *g, uint32_t len, uint32_t *n, uint32_t *mine) {
    uint32_t at = 10, flags;
    *n = 0;
    *mine = f->num_glyphs;
    do {
        if (len - at < 4) return TXT_EFORMAT;
        flags = u16(g + at);
        uint32_t child = u16(g + at + 2);
        at += 4;
        if (child >= f->num_glyphs || len - at < component_size(flags)) return TXT_EFORMAT;
        if (++*n > TXT_MAX_COMPONENTS) return TXT_ELIMIT;
        at += component_size(flags);
        if (flags & USE_MY_METRICS) *mine = child;
    } while (flags & MORE_COMPONENTS);
    return TXT_OK;
}

/* The moves of a composite's n components and phantom points. *block is the
 * moves (x then y), for the caller to release. */
static int composite_moves(outline *o, uint32_t glyph, const uint8_t *g, uint32_t len, int64_t **block,
                           uint32_t *count, txt_phantoms *ph) {
    uint32_t n, mine;
    int e = components(o->f, g, len, &n, &mine);
    if (e) {
        o->decoded += n; /* composite_parts won't get to count them */
        return e;
    }
    int64_t *m = o->al.alloc(2 * (size_t)n * sizeof *m, o->al.user);
    if (!m) return TXT_ENOMEM;
    __builtin_memset(m, 0, 2 * (size_t)n * sizeof *m);
    *block = m;
    *count = n;
    txt_points pt = { .n = n, .x = m, .y = m + n };
    e = txt_gvar_glyph(o->f, o->coord, glyph, &pt, ph, &o->work);
    o->read += ph->read;
    return e;
}

/* A composite: each component is decoded, then its points are transformed
 * and moved. depth counts the composites above and including this one. */
static int composite_parts(outline *o, const uint8_t *g, uint32_t len, int depth, const int64_t *moves,
                           uint32_t n, txt_phantoms *ph) {
    uint32_t at = 10, flags, i = 0;
    do {
        if (len - at < 4) return TXT_EFORMAT;
        flags = u16(g + at);
        uint32_t child = u16(g + at + 2);
        at += 4;
        if (child >= o->f->num_glyphs) return TXT_EFORMAT;
        if (++o->components > TXT_MAX_COMPONENTS) return TXT_ELIMIT;
        uint32_t args = flags & ARGS_ARE_WORDS ? 4 : 2;
        uint32_t values = flags & HAVE_SCALE ? 1 : flags & HAVE_XY_SCALE ? 2 : flags & HAVE_2X2 ? 4 : 0;
        if (len - at < args + 2 * values) return TXT_EFORMAT;
        if (!(flags & ARGS_ARE_XY)) return TXT_EUNSUPPORTED; /* matching points */
        float dx, dy;
        if (flags & ARGS_ARE_WORDS) {
            dx = (float)s16(g + at);
            dy = (float)s16(g + at + 2);
        } else {
            dx = (float)(g[at] < 128 ? g[at] : g[at] - 256);
            dy = (float)(g[at + 1] < 128 ? g[at + 1] : g[at + 1] - 256);
        }
        at += args;
        if (moves) { /* counted by components(), so i < n */
            dx = (float)((double)dx + (double)moves[i] / TXT_UNIT);
            dy = (float)((double)dy + (double)moves[n + i] / TXT_UNIT);
        }
        i++;
        float m[4] = { 1, 0, 0, 1 }; /* xscale, scale01, scale10, yscale (2.14 in the file) */
        float v[4];
        for (uint32_t i = 0; i < values; i++, at += 2) v[i] = (float)s16(g + at) / 16384.0f;
        if (values == 1) m[0] = m[3] = v[0];
        else if (values == 2) { m[0] = v[0]; m[3] = v[1]; }
        else if (values == 4) __builtin_memcpy(m, v, sizeof m);
        /* the offset is in this glyph's units unless the font asks otherwise */
        if ((flags & (SCALED_OFFSET | UNSCALED_OFFSET)) == SCALED_OFFSET) {
            float x = dx, y = dy;
            dx = m[0] * x + m[2] * y;
            dy = m[1] * x + m[3] * y;
        }
        uint32_t first = o->npts;
        txt_phantoms theirs;
        int e = decode(o, child, depth, &theirs);
        if (e) return e;
        if (flags & USE_MY_METRICS) *ph = theirs;
        for (uint32_t k = first; k < o->npts; k++) {
            float x = o->pts[k].x, y = o->pts[k].y;
            o->pts[k].x = m[0] * x + m[2] * y + dx;
            o->pts[k].y = m[1] * x + m[3] * y + dy;
        }
    } while (flags & MORE_COMPONENTS);
    return TXT_OK; /* instructions may follow; they are not run */
}

static int composite(outline *o, uint32_t glyph, const uint8_t *g, uint32_t len, int depth, txt_phantoms *ph) {
    if (depth > TXT_MAX_DEPTH) return TXT_ELIMIT;
    int64_t *moves = NULL;
    uint32_t n = 0;
    int e = o->coord ? composite_moves(o, glyph, g, len, &moves, &n, ph) : TXT_OK;
    if (!e) e = composite_parts(o, g, len, depth, moves, n, ph);
    release(o, moves);
    return e;
}

/* Moves the simple glyph just read, from point `first` and contour `end`. */
static int vary(outline *o, uint32_t glyph, uint32_t first, uint32_t end, txt_phantoms *ph) {
    uint32_t n = o->npts - first;
    txt_points pt = { .n = n, .first = first, .contours = o->nends - end };
    uint8_t *block = NULL;
    if (n) { /* the moves, one tuple's deltas and its marks; n <= 65536 */
        block = o->al.alloc((size_t)n * (2 * sizeof *pt.x + 2 * sizeof *pt.tx + 1), o->al.user);
        if (!block) return TXT_ENOMEM;
        pt.x = (int64_t *)(void *)block;
        pt.y = pt.x + n;
        pt.tx = (int32_t *)(void *)(pt.y + n);
        pt.ty = pt.tx + n;
        pt.given = (uint8_t *)(pt.ty + n);
        __builtin_memset(pt.x, 0, (size_t)n * 2 * sizeof *pt.x);
        pt.pts = o->pts + first;
        pt.ends = o->ends + end;
    }
    int e = txt_gvar_glyph(o->f, o->coord, glyph, &pt, ph, &o->work);
    o->read += ph->read;
    for (uint32_t i = 0; !e && i < n; i++) {
        o->pts[first + i].x = (float)((double)o->pts[first + i].x + (double)pt.x[i] / TXT_UNIT);
        o->pts[first + i].y = (float)((double)o->pts[first + i].y + (double)pt.y[i] / TXT_UNIT);
    }
    release(o, block);
    return e;
}

/* Appends one glyph's points; ph: how its phantom points move. */
static int decode(outline *o, uint32_t glyph, int depth, txt_phantoms *ph) {
    ph->x0 = ph->x1 = 0;
    const uint8_t *g;
    uint32_t len;
    int e = glyph_bytes(o->f, glyph, &g, &len);
    if (e) return e;
    int32_t contours = len ? s16(g) : 0; /* an empty glyph still has an advance */
    if (contours < 0) return composite(o, glyph, g, len, depth + 1, ph);
    uint32_t first = o->npts, end = o->nends;
    if (contours) e = simple(o, g, len, (uint32_t)contours);
    if (!e && o->coord) e = vary(o, glyph, first, end, ph);
    return e;
}

/* The phantom points' moves alone, for the advance: no memory needed. */
static int phantoms(const txt_font *f, const int16_t *coord, uint32_t glyph, int depth, uint32_t *work,
                    uint64_t *read, txt_phantoms *ph) {
    const uint8_t *g;
    uint32_t len, n = 0, mine = f->num_glyphs;
    int e = glyph_bytes(f, glyph, &g, &len);
    if (e) return e;
    int32_t contours = len ? s16(g) : 0;
    if (contours < 0) {
        if (depth >= TXT_MAX_DEPTH) return TXT_ELIMIT;
        if ((e = components(f, g, len, &n, &mine))) return e;
        *read += n;
    } else if (contours) {
        if (2 * (uint32_t)contours > len - 10) return TXT_EFORMAT;
        n = u16(g + 8 + 2 * (size_t)contours) + 1; /* the last contour's end */
    }
    txt_points pt = { .n = n };
    e = txt_gvar_glyph(f, coord, glyph, &pt, ph, work);
    *read += ph->read;
    if (e) return e;
    return mine < f->num_glyphs ? phantoms(f, coord, mine, depth + 1, work, read, ph) : TXT_OK;
}

uint16_t txt_advance_work(const txt_font *f, const txt_instance *in, uint32_t glyph, uint64_t *budget) {
    uint16_t advance = txt_advance(f, glyph);
    if (!f || glyph >= f->num_glyphs || !txt_var_active(f, in)) return advance;
    int64_t move;
    if (f->hvar.len) {
        if (txt_hvar_advance(f, in->coord, glyph, &move, budget)) return advance;
    } else {
        txt_phantoms ph;
        if (!*budget) return advance;
        /* one glyph may use TXT_MAX_VAR_WORK, or what the budget still has */
        uint32_t room = *budget < TXT_MAX_VAR_WORK ? (uint32_t)*budget : TXT_MAX_VAR_WORK;
        uint32_t work = TXT_MAX_VAR_WORK - room;
        uint64_t read = 0;
        int e = phantoms(f, in->coord, glyph, 0, &work, &read, &ph);
        uint64_t cost = work - (TXT_MAX_VAR_WORK - room) + read;
        *budget = cost < *budget && !(e == TXT_ELIMIT && room < TXT_MAX_VAR_WORK) ? *budget - cost : 0;
        if (e) return advance;
        move = ph.x1 - ph.x0;
    }
    int64_t one = (int64_t)1 << 32, v = advance * one + move + one / 2; /* halves up */
    if (v < 0) return 0;
    return v / one > 0xffff ? 0xffff : (uint16_t)(v / one);
}

uint16_t txt_advance_at(const txt_font *f, const txt_instance *in, uint32_t glyph) {
    uint64_t budget = UINT64_MAX; /* one glyph: bounded by itself */
    return txt_advance_work(f, in, glyph, &budget);
}

static gfx_point middle(gfx_point a, gfx_point b) {
    return (gfx_point){ a.x * 0.5f + b.x * 0.5f, a.y * 0.5f + b.y * 0.5f };
}

/* One contour of two or more points. Between two off-curve points there is
 * an on-curve point halfway, which the font leaves out. */
static void contour(gfx_path *p, const gfx_point *pt, const uint8_t *on, uint32_t n) {
    uint32_t from = 0, to = n; /* the points still to draw */
    gfx_point start;
    if (on[0]) {
        start = pt[0];
        from = 1;
    } else if (on[n - 1]) {
        start = pt[n - 1];
        to = n - 1;
    } else {
        start = middle(pt[0], pt[n - 1]);
    }
    gfx_path_move_to(p, start.x, start.y);
    gfx_point control = start;
    int curve = 0;
    for (uint32_t i = from; i < to; i++) {
        gfx_point q = pt[i];
        if (on[i]) {
            if (curve) gfx_path_quad_to(p, control.x, control.y, q.x, q.y);
            else gfx_path_line_to(p, q.x, q.y);
            curve = 0;
        } else {
            if (curve) {
                gfx_point m = middle(control, q);
                gfx_path_quad_to(p, control.x, control.y, m.x, m.y);
            }
            control = q;
            curve = 1;
        }
    }
    if (curve) gfx_path_quad_to(p, control.x, control.y, start.x, start.y);
    gfx_path_close(p);
}

static int from_gfx(int error) {
    return error == GFX_ENOMEM ? TXT_ENOMEM : error == GFX_ELIMIT ? TXT_ELIMIT : TXT_EINVAL;
}

/* Appends the decoded contours. A path that is too full or refused memory is
 * put back as it was. */
static int append(const outline *o, gfx_path *p) {
    uint32_t npts = p->npts, nverbs = p->nverbs;
    /* c2o-gfx replaces a lone move at the end, so keep the last point */
    gfx_point last = { 0, 0 };
    if (npts) last = p->pts[npts - 1];
    uint32_t first = 0;
    for (uint32_t i = 0; i < o->nends && !p->error; i++) {
        uint32_t n = o->ends[i] + 1 - first;
        if (n > 1) contour(p, o->pts + first, o->on + first, n); /* one point draws nothing */
        first += n;
    }
    if (!p->error) return TXT_OK;
    int e = from_gfx(p->error);
    p->npts = npts;
    p->nverbs = nverbs;
    if (npts) p->pts[npts - 1] = last;
    if (e == TXT_ELIMIT) p->error = GFX_OK; /* only a refusal poisons it */
    return e;
}

int txt_outline_budget(const txt_font *f, const txt_instance *in, uint32_t glyph, float scale, float x, float y,
                       gfx_path *p, uint64_t *budget, uint32_t *decoded) {
    *decoded = 1;
    if (!f || !p || glyph >= f->num_glyphs) return TXT_EINVAL;
    if (!gfx_isfinite(scale) || !gfx_isfinite(x) || !gfx_isfinite(y)) return TXT_EINVAL;
    if (p->error) return from_gfx(p->error);
    outline o;
    __builtin_memset(&o, 0, sizeof o);
    o.f = f;
    o.al = p->al;
    o.coord = txt_var_active(f, in) ? in->coord : NULL;
    /* the glyph may use TXT_MAX_VAR_WORK, or what the budget still has */
    uint32_t room = *budget < TXT_MAX_VAR_WORK ? (uint32_t)*budget : TXT_MAX_VAR_WORK;
    o.work = TXT_MAX_VAR_WORK - room;
    txt_phantoms ph;
    int e = decode(&o, glyph, 0, &ph);
    if (o.decoded + o.components > 1) *decoded = o.decoded + o.components;
    uint64_t cost = o.work - (TXT_MAX_VAR_WORK - room) + o.read;
    *budget = cost < *budget && !(e == TXT_ELIMIT && room < TXT_MAX_VAR_WORK) ? *budget - cost : 0;
    if (!e && o.npts) {
        /* xMin goes to the left side bearing: the outer glyph's only */
        const uint8_t *g;
        uint32_t len;
        glyph_bytes(f, glyph, &g, &len); /* checked by decode */
        /* the origin is the left phantom point, wherever it has moved */
        float shift = (float)((double)(side_bearing(f, glyph) - s16(g + 2)) - (double)ph.x0 / TXT_UNIT);
        /* to device space; refused whole if any point leaves the floats,
         * so that c2o-gfx never sees one */
        for (uint32_t i = 0; i < o.npts; i++) {
            float px = x + (o.pts[i].x + shift) * scale, py = y - o.pts[i].y * scale;
            if (!gfx_isfinite(px) || !gfx_isfinite(py)) { e = TXT_EINVAL; break; }
            o.pts[i] = (gfx_point){ px, py };
        }
        if (!e) e = append(&o, p);
    }
    release(&o, o.pts);
    release(&o, o.on);
    release(&o, o.ends);
    return e;
}

int txt_glyph_outline_at(const txt_font *f, const txt_instance *in, uint32_t glyph, float scale, float x, float y,
                         gfx_path *p) {
    uint64_t budget = UINT64_MAX; /* one glyph: bounded by itself */
    uint32_t decoded;
    return txt_outline_budget(f, in, glyph, scale, x, y, p, &budget, &decoded);
}

int txt_glyph_outline(const txt_font *f, uint32_t glyph, float scale, float x, float y, gfx_path *p) {
    return txt_glyph_outline_at(f, NULL, glyph, scale, x, y, p);
}
