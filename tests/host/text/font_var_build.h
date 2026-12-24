/* Builds the variation tables for small fonts in memory: fvar, avar, gvar,
 * HVAR and MVAR, added to a font of font_build.h. Our own code, from the
 * OpenType specification's table layouts. */
#ifndef C2O_FONT_VAR_BUILD_H
#define C2O_FONT_VAR_BUILD_H
#include "font_build.h"

static inline void pbytes(fb *f, const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) p8(f, p[i]); }
static inline int f2dot14(double v) { return (int)(v * 16384.0 + (v < 0 ? -0.5 : 0.5)); }

typedef struct { const char *tag; double min, def, max; } var_axis;

static inline void fvar_table(fb *f, const var_axis *a, int n) {
    f->n = 0;
    p16(f, 1); p16(f, 0); p16(f, 16); p16(f, 2); p16(f, n); p16(f, 20); p16(f, 0); p16(f, 4 * n + 4);
    for (int i = 0; i < n; i++) {
        pbytes(f, (const uint8_t *)a[i].tag, 4);
        p32(f, (uint32_t)(int32_t)(a[i].min * 65536));
        p32(f, (uint32_t)(int32_t)(a[i].def * 65536));
        p32(f, (uint32_t)(int32_t)(a[i].max * 65536));
        p16(f, 0); p16(f, 256 + i);
    }
}

/* One segment map per axis, pairs of (from, to) in 2.14. */
typedef struct { int n; int v[8][2]; } var_map;

static inline void avar_table(fb *f, const var_map *m, int axes) {
    f->n = 0;
    p16(f, 1); p16(f, 0); p16(f, 0); p16(f, axes);
    for (int i = 0; i < axes; i++) {
        p16(f, m[i].n);
        for (int k = 0; k < m[i].n; k++) { p16(f, m[i].v[k][0]); p16(f, m[i].v[k][1]); }
    }
}

/* ---- packed numbers ---- */

/* Point numbers in runs of at most `run`, as words if asked or needed. n < 0:
 * "all points" (one zero byte). */
static inline void pack_points(fb *f, const int *p, int n, int words, int run) {
    if (n < 0) { p8(f, 0); return; }
    if (n > 127) { p8(f, 0x80u | (unsigned)n >> 8); p8(f, (unsigned)n & 0xff); }
    else p8(f, (unsigned)n);
    int last = 0;
    for (int i = 0; i < n;) {
        int len = n - i < run ? n - i : run, wide = words, prev = last;
        for (int k = 0; k < len; k++) {
            if (p[i + k] - prev > 255) wide = 1;
            prev = p[i + k];
        }
        p8(f, (unsigned)(len - 1) | (wide ? 0x80u : 0));
        for (int k = 0; k < len; k++) {
            if (wide) p16(f, p[i + k] - last);
            else p8(f, (unsigned)(p[i + k] - last));
            last = p[i + k];
        }
        i += len;
    }
}

/* Deltas: runs of zeros, bytes and words. */
static inline void pack_deltas(fb *f, const int *d, int n) {
    for (int i = 0; i < n;) {
        int kind = !d[i] ? 0 : d[i] >= -128 && d[i] <= 127 ? 1 : 2, len = 1;
        while (i + len < n && len < 64 && (!d[i + len] ? 0 : d[i + len] >= -128 && d[i + len] <= 127 ? 1 : 2) == kind) len++;
        p8(f, (unsigned)(len - 1) | (kind == 0 ? 0x80u : kind == 2 ? 0x40u : 0));
        for (int k = 0; k < len; k++) {
            if (kind == 1) p8(f, (unsigned)d[i + k] & 0xff);
            if (kind == 2) p16(f, d[i + k]);
        }
        i += len;
    }
}

/* ---- gvar ---- */

#define VB_AXES 4

/* One tuple. shared >= 0: its peak is that shared tuple, else `peak`.
 * npts: the private points' count, -1 all points, -2 none of its own (the
 * glyph's shared points are used; dx then has `ndx` entries). */
typedef struct {
    int shared;
    double peak[VB_AXES], start[VB_AXES], end[VB_AXES];
    int intermediate;
    int npts;
    const int *pts, *dx, *dy;
    int ndx;                       /* entries in dx and dy */
    int words;                     /* point numbers as words */
    int run;                       /* point numbers per run; 0: 128 */
} var_tuple;

/* A glyph's variation data. nshared: -2 no shared points, -1 all points. */
static inline void glyph_var(fb *f, int axes, const var_tuple *t, int nt, const int *shared, int nshared) {
    static fb head, data, one;
    head.n = data.n = 0;
    if (nshared >= -1) pack_points(&data, shared, nshared, 0, 128);
    for (int i = 0; i < nt; i++) {
        one.n = 0;
        if (t[i].npts != -2) pack_points(&one, t[i].pts, t[i].npts, t[i].words, t[i].run ? t[i].run : 128);
        static int both[8192];
        for (int k = 0; k < t[i].ndx; k++) {
            both[k] = t[i].dx[k];
            both[t[i].ndx + k] = t[i].dy ? t[i].dy[k] : 0;
        }
        pack_deltas(&one, both, 2 * t[i].ndx);
        unsigned flags = (t[i].shared < 0 ? 0x8000u : (unsigned)t[i].shared) | (t[i].intermediate ? 0x4000u : 0)
                         | (t[i].npts != -2 ? 0x2000u : 0);
        p16(&head, (int)one.n);
        p16(&head, (int)flags);
        if (t[i].shared < 0)
            for (int a = 0; a < axes; a++) p16(&head, f2dot14(t[i].peak[a]));
        if (t[i].intermediate) {
            for (int a = 0; a < axes; a++) p16(&head, f2dot14(t[i].start[a]));
            for (int a = 0; a < axes; a++) p16(&head, f2dot14(t[i].end[a]));
        }
        pbytes(&data, one.b, one.n);
    }
    p16(f, nt | (nshared >= -1 ? 0x8000 : 0));
    p16(f, (int)(4 + head.n));
    pbytes(f, head.b, head.n);
    pbytes(f, data.b, data.n);
    if (f->n & 1) p8(f, 0);
}

typedef struct {
    int axes, nshared, long_offsets;
    double shared[8][VB_AXES];
    fb data;
    uint32_t off[512];
    int nglyphs;
} gvar_spec;

static inline void end_var(gvar_spec *g) { g->off[++g->nglyphs] = (uint32_t)g->data.n; }

/* The table for `glyphs` glyphs; those not given have no data. */
static inline void gvar_table(fb *f, gvar_spec *g, int glyphs) {
    while (g->nglyphs < glyphs) end_var(g);
    f->n = 0;
    uint32_t offsets = (uint32_t)(glyphs + 1) * (g->long_offsets ? 4 : 2);
    uint32_t shared_at = 20 + offsets, array = shared_at + (uint32_t)(g->nshared * g->axes * 2);
    p16(f, 1); p16(f, 0); p16(f, g->axes); p16(f, g->nshared); p32(f, shared_at);
    p16(f, glyphs); p16(f, g->long_offsets); p32(f, array);
    for (int i = 0; i <= glyphs; i++) {
        if (g->long_offsets) p32(f, g->off[i]);
        else p16(f, (int)(g->off[i] / 2));
    }
    for (int i = 0; i < g->nshared; i++)
        for (int a = 0; a < g->axes; a++) p16(f, f2dot14(g->shared[i][a]));
    pbytes(f, g->data.b, g->data.n);
}

/* ---- item variation store, HVAR, MVAR ---- */

typedef struct { double start, peak, end; } var_coords;
typedef struct { var_coords a[VB_AXES]; } var_region;

/* One item variation data subtable. */
typedef struct {
    int items, words, nregions;
    int regions[8];
    const int *deltas;             /* items x nregions */
} var_data;

static inline void var_store(fb *f, int axes, const var_region *r, int nr, const var_data *d, int nd) {
    size_t at = f->n;
    p16(f, 1); p32(f, 0); p16(f, nd);
    for (int i = 0; i < nd; i++) p32(f, 0);
    set32(f, at + 2, (uint32_t)(f->n - at));
    p16(f, axes); p16(f, nr);
    for (int i = 0; i < nr; i++)
        for (int a = 0; a < axes; a++) {
            p16(f, f2dot14(r[i].a[a].start)); p16(f, f2dot14(r[i].a[a].peak)); p16(f, f2dot14(r[i].a[a].end));
        }
    for (int i = 0; i < nd; i++) {
        if (!d[i].deltas) continue; /* a NULL offset */
        set32(f, at + 8 + 4 * (size_t)i, (uint32_t)(f->n - at));
        p16(f, d[i].items); p16(f, d[i].words); p16(f, d[i].nregions);
        for (int k = 0; k < d[i].nregions; k++) p16(f, d[i].regions[k]);
        for (int k = 0; k < d[i].items * d[i].nregions; k++) {
            if (k % d[i].nregions < d[i].words) p16(f, d[i].deltas[k]);
            else p8(f, (unsigned)d[i].deltas[k] & 0xff);
        }
    }
}

/* A DeltaSetIndexMap: entries of `size` bytes with `bits` bits of inner. */
typedef struct { int format, size, bits, n; const uint32_t *outer_inner; } var_index_map;

/* map NULL: glyph ids are the inner indices. */
static inline void hvar_table(fb *f, int axes, const var_region *r, int nr, const var_data *d, int nd,
                              const var_index_map *map) {
    f->n = 0;
    p16(f, 1); p16(f, 0); p32(f, 20); p32(f, 0); p32(f, 0); p32(f, 0);
    var_store(f, axes, r, nr, d, nd);
    if (!map) return;
    set32(f, 8, (uint32_t)f->n);
    p8(f, (unsigned)map->format);
    p8(f, (unsigned)((map->size - 1) << 4 | (map->bits - 1)));
    if (map->format) p32(f, (uint32_t)map->n);
    else p16(f, map->n);
    for (int i = 0; i < map->n; i++) {
        uint32_t v = (map->outer_inner[2 * i] << map->bits) | map->outer_inner[2 * i + 1];
        for (int k = map->size - 1; k >= 0; k--) p8(f, v >> (8 * k) & 0xff);
    }
}

typedef struct { const char *tag; int outer, inner; } var_value;

/* record: the bytes per value record (8, or more in a later version). */
static inline void mvar_table(fb *f, int record, const var_value *v, int nv, int axes, const var_region *r, int nr,
                              const var_data *d, int nd) {
    f->n = 0;
    p16(f, 1); p16(f, 0); p16(f, 0); p16(f, record); p16(f, nv); p16(f, 12 + record * nv);
    for (int i = 0; i < nv; i++) {
        pbytes(f, (const uint8_t *)v[i].tag, 4);
        p16(f, v[i].outer); p16(f, v[i].inner);
        for (int k = 8; k < record; k++) p8(f, 0xAB);
    }
    var_store(f, axes, r, nr, d, nd);
}

/* ---- the file ---- */

typedef struct { const char *tag; const fb *data; } var_extra;

/* build_font's tables and the extra ones, in one directory. */
static inline void build_var_font(const fontspec *s, const var_extra *x, int nx, fb *out) {
    static fb base;
    base.n = 0;
    build_font(s, &base);
    int n = base.b[4] << 8 | base.b[5], extra = 0;
    for (int i = 0; i < nx; i++) extra += x[i].data && x[i].data->n;
    out->n = 0;
    p32(out, 0x00010000); p16(out, n + extra); p16(out, 0); p16(out, 0); p16(out, 0);
    size_t dir = out->n;
    for (int i = 0; i < (n + extra) * 4; i++) p32(out, 0);
    for (int i = 0; i < n + nx; i++) {
        const uint8_t *tag, *data;
        size_t len;
        if (i < n) {
            const uint8_t *r = base.b + 12 + 16 * i;
            tag = r;
            data = base.b + ((size_t)r[8] << 24 | (size_t)r[9] << 16 | (size_t)r[10] << 8 | r[11]);
            len = (size_t)r[12] << 24 | (size_t)r[13] << 16 | (size_t)r[14] << 8 | r[15];
        } else {
            if (!x[i - n].data || !x[i - n].data->n) continue;
            tag = (const uint8_t *)x[i - n].tag;
            data = x[i - n].data->b;
            len = x[i - n].data->n;
        }
        while (out->n & 3) p8(out, 0);
        memcpy(out->b + dir, tag, 4);
        set32(out, dir + 8, (uint32_t)out->n);
        set32(out, dir + 12, (uint32_t)len);
        dir += 16;
        pbytes(out, data, len);
    }
}
#endif
