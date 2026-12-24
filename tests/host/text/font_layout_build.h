/* Builds GSUB, GPOS and GDEF tables for small fonts in memory. Our own code,
 * from the OpenType specification's table layouts.
 *
 * A node is one table: 16-bit values and offsets to child nodes, which are
 * written after it. Offsets count from the start of the node that holds
 * them, as OpenType's do. */
#ifndef C2O_FONT_LAYOUT_BUILD_H
#define C2O_FONT_LAYOUT_BUILD_H
#include <stdarg.h>
#include "font_var_build.h"

#define LB_NODES 1024
#define LB_WORDS 640
typedef struct lnode {
    int n;                          /* 16-bit words */
    uint16_t w[LB_WORDS];
    int nk;                         /* children */
    struct { int at, wide; const struct lnode *to; } kid[640];
} lnode;

static lnode lb_pool[LB_NODES];
static int lb_used;

static inline void lb_reset(void) { lb_used = 0; }

static inline lnode *node(void) {
    if (lb_used >= LB_NODES) abort();
    lnode *t = &lb_pool[lb_used++];
    t->n = t->nk = 0;
    return t;
}

static inline void w16(lnode *t, int v) { if (t->n >= LB_WORDS) abort(); t->w[t->n++] = (uint16_t)v; }
static inline void w32(lnode *t, uint32_t v) { w16(t, (int)(v >> 16)); w16(t, (int)(v & 0xffff)); }

/* An Offset16 to `to`; NULL writes 0. */
static inline void o16(lnode *t, const lnode *to) {
    if (to) {
        if (t->nk >= 640) abort();
        t->kid[t->nk].at = t->n; t->kid[t->nk].wide = 0; t->kid[t->nk++].to = to;
    }
    w16(t, 0);
}
static inline void o32(lnode *t, const lnode *to) {
    if (to) {
        if (t->nk >= 640) abort();
        t->kid[t->nk].at = t->n; t->kid[t->nk].wide = 1; t->kid[t->nk++].to = to;
    }
    w32(t, 0);
}

static inline void lb_write(const lnode *t, fb *f) {
    size_t at = f->n;
    for (int i = 0; i < t->n; i++) p16(f, t->w[i]);
    for (int k = 0; k < t->nk; k++) {
        size_t rel = f->n - at, where = at + 2 * (size_t)t->kid[k].at;
        if (t->kid[k].wide) set32(f, where, (uint32_t)rel);
        else {
            if (rel > 0xffff) abort();
            set16(f, where, (unsigned)rel);
        }
        lb_write(t->kid[k].to, f);
    }
}

/* n values, given as arguments. */
static inline lnode *words(int n, ...) {
    lnode *t = node();
    va_list a;
    va_start(a, n);
    while (n--) w16(t, va_arg(a, int));
    va_end(a);
    return t;
}

/* A count and then the values. */
static inline void list(lnode *t, int n, const int *v) {
    w16(t, n);
    for (int i = 0; i < n; i++) w16(t, v[i]);
}

/* Coverage format 1 from glyphs in rising order, ended by 0. */
static inline lnode *cov(int first, ...) {
    int v[64], n = 0;
    va_list a;
    va_start(a, first);
    for (int g = first; g; g = va_arg(a, int)) v[n++] = g;
    va_end(a);
    lnode *t = node();
    w16(t, 1);
    list(t, n, v);
    return t;
}

/* Coverage format 2, one range from `a` to `b` at index 0. */
static inline lnode *cov_range(int a, int b) { return words(5, 2, 1, a, b, 0); }

/* ClassDef format 2 from (first, last, class) triples in rising order. */
static inline lnode *classes(int n, ...) {
    lnode *t = node();
    va_list a;
    va_start(a, n);
    w16(t, 2);
    w16(t, n);
    for (int i = 0; i < 3 * n; i++) w16(t, va_arg(a, int));
    va_end(a);
    return t;
}

/* A node that is a count and offsets to the given nodes. */
static inline lnode *offsets(int n, lnode *const *to) {
    lnode *t = node();
    w16(t, n);
    for (int i = 0; i < n; i++) o16(t, to[i]);
    return t;
}

/* A lookup of one or two subtables. mfs is used when flag has 0x10. */
static inline lnode *lookup2(int type, int flag, int mfs, const lnode *a, const lnode *b) {
    lnode *t = node();
    w16(t, type);
    w16(t, flag);
    w16(t, b ? 2 : 1);
    o16(t, a);
    if (b) o16(t, b);
    if (flag & 0x10) w16(t, mfs);
    return t;
}
static inline lnode *lookup(int type, int flag, const lnode *sub) { return lookup2(type, flag, 0, sub, NULL); }

/* ---- GSUB subtables ---- */

static inline lnode *single1(const lnode *coverage, int delta) {
    lnode *t = node();
    w16(t, 1); o16(t, coverage); w16(t, delta);
    return t;
}
/* single2 and alternates and multiple: the substitutes in coverage order. */
static inline lnode *single2(const lnode *coverage, int n, const int *to) {
    lnode *t = node();
    w16(t, 2); o16(t, coverage); list(t, n, to);
    return t;
}
static inline lnode *one(int from, int to) { return single2(cov(from, 0), 1, &to); }

/* Multiple (type 2) and alternate (type 3) for one glyph. */
static inline lnode *sequence(int from, int n, const int *to) {
    lnode *s = node(), *t = node();
    list(s, n, to);
    w16(t, 1); o16(t, cov(from, 0)); w16(t, 1); o16(t, s);
    return t;
}

/* A ligature: glyph, then the components after the first. */
static inline lnode *ligature(int glyph, int ncomp, ...) {
    lnode *t = node();
    va_list a;
    va_start(a, ncomp);
    w16(t, glyph); w16(t, ncomp);
    for (int i = 1; i < ncomp; i++) w16(t, va_arg(a, int));
    va_end(a);
    return t;
}
/* Type 4 for one first glyph. */
static inline lnode *ligatures(int first, int n, lnode *const *lig) {
    lnode *set = offsets(n, lig), *t = node();
    w16(t, 1); o16(t, cov(first, 0)); w16(t, 1); o16(t, set);
    return t;
}

/* (sequence index, lookup) pairs */
static inline void records(lnode *t, int n, const int *r) {
    for (int i = 0; i < 2 * n; i++) w16(t, r[i]);
}

/* Context format 3 (types 5 and 7). */
static inline lnode *context3(int n, lnode *const *covs, int nrec, const int *rec) {
    lnode *t = node();
    w16(t, 3); w16(t, n); w16(t, nrec);
    for (int i = 0; i < n; i++) o16(t, covs[i]);
    records(t, nrec, rec);
    return t;
}

/* Chained context format 3 (types 6 and 8). back is nearest first. */
static inline lnode *chain3(int nb, lnode *const *back, int ni, lnode *const *in, int na, lnode *const *ahead,
                            int nrec, const int *rec) {
    lnode *t = node();
    w16(t, 3);
    w16(t, nb); for (int i = 0; i < nb; i++) o16(t, back[i]);
    w16(t, ni); for (int i = 0; i < ni; i++) o16(t, in[i]);
    w16(t, na); for (int i = 0; i < na; i++) o16(t, ahead[i]);
    w16(t, nrec);
    records(t, nrec, rec);
    return t;
}

/* A rule of context format 1 or 2: values (glyphs or classes) after the first. */
static inline lnode *rule(int n, const int *in, int nrec, const int *rec) {
    lnode *t = node();
    w16(t, n); w16(t, nrec);
    for (int i = 0; i + 1 < n; i++) w16(t, in[i]);
    records(t, nrec, rec);
    return t;
}
static inline lnode *chain_rule(int nb, const int *back, int ni, const int *in, int na, const int *ahead,
                                int nrec, const int *rec) {
    lnode *t = node();
    w16(t, nb); for (int i = 0; i < nb; i++) w16(t, back[i]);
    w16(t, ni); for (int i = 0; i + 1 < ni; i++) w16(t, in[i]);
    w16(t, na); for (int i = 0; i < na; i++) w16(t, ahead[i]);
    w16(t, nrec);
    records(t, nrec, rec);
    return t;
}

/* Reverse chaining single (type 8), one input glyph. */
static inline lnode *reverse1(int from, int to, int nb, lnode *const *back, int na, lnode *const *ahead) {
    lnode *t = node();
    w16(t, 1); o16(t, cov(from, 0));
    w16(t, nb); for (int i = 0; i < nb; i++) o16(t, back[i]);
    w16(t, na); for (int i = 0; i < na; i++) o16(t, ahead[i]);
    w16(t, 1); w16(t, to);
    return t;
}

static inline lnode *extension(int type, const lnode *sub) {
    lnode *t = node();
    w16(t, 1); w16(t, type); o32(t, sub);
    return t;
}

/* ---- GPOS subtables ---- */

static inline lnode *anchor(int x, int y) { return words(3, 1, x, y); }
static inline lnode *anchor2(int x, int y, int point) { return words(4, 2, x, y, point); }
static inline lnode *anchor3(int x, int y, const lnode *xdev, const lnode *ydev) {
    lnode *t = node();
    w16(t, 3); w16(t, x); w16(t, y); o16(t, xdev); o16(t, ydev);
    return t;
}
static inline lnode *variation_index(int outer, int inner) { return words(3, outer, inner, 0x8000); }

/* MarkArray: n (class, anchor) records. */
static inline lnode *mark_array(int n, const int *cls, lnode *const *an) {
    lnode *t = node();
    w16(t, n);
    for (int i = 0; i < n; i++) { w16(t, cls[i]); o16(t, an[i]); }
    return t;
}
/* BaseArray or Mark2Array: rows of nclass anchors (NULL allowed). */
static inline lnode *anchor_rows(int rows, int nclass, lnode *const *an) {
    lnode *t = node();
    w16(t, rows);
    for (int i = 0; i < rows * nclass; i++) o16(t, an[i]);
    return t;
}
/* One LigatureAttach: components x nclass anchors. */
static inline lnode *lig_array(int comps, int nclass, lnode *const *an) {
    lnode *attach = anchor_rows(comps, nclass, an), *t = node();
    w16(t, 1); o16(t, attach);
    return t;
}
/* Mark-to-base, -ligature or -mark (types 4, 5, 6). */
static inline lnode *mark_pos(const lnode *marks, const lnode *bases, int nclass, const lnode *marray,
                              const lnode *barray) {
    lnode *t = node();
    w16(t, 1); o16(t, marks); o16(t, bases); w16(t, nclass); o16(t, marray); o16(t, barray);
    return t;
}

/* ---- the three tables ---- */

/* many: a longer list, used instead of lookups. */
typedef struct { const char *tag; int n; int lookups[12]; const int *many; } lb_feature;
/* A script: features of the default LangSys, then of one other language. */
typedef struct {
    const char *tag;
    int n; int features[16]; int required;       /* required: 0xffff none */
    const char *lang; int ln; int lfeatures[16];
} lb_script;

static inline void wtag(lnode *t, const char *s) { w16(t, s[0] << 8 | s[1]); w16(t, s[2] << 8 | s[3]); }

static inline lnode *langsys(int required, int n, const int *f) {
    lnode *t = node();
    w16(t, 0); w16(t, required); list(t, n, f);
    return t;
}

static inline void layout_table(fb *out, const lb_script *s, int ns, const lb_feature *f, int nf,
                                lnode *const *lookups, int nl) {
    lnode *sl = node(), *fl = node(), *t = node();
    w16(sl, ns);
    for (int i = 0; i < ns; i++) {
        lnode *script = node();
        o16(script, langsys(s[i].required, s[i].n, s[i].features));
        w16(script, s[i].lang ? 1 : 0);
        if (s[i].lang) {
            wtag(script, s[i].lang);
            o16(script, langsys(0xffff, s[i].ln, s[i].lfeatures));
        }
        wtag(sl, s[i].tag);
        o16(sl, script);
    }
    w16(fl, nf);
    for (int i = 0; i < nf; i++) {
        lnode *feature = node();
        w16(feature, 0); list(feature, f[i].n, f[i].many ? f[i].many : f[i].lookups);
        wtag(fl, f[i].tag);
        o16(fl, feature);
    }
    w16(t, 1); w16(t, 0); o16(t, sl); o16(t, fl); o16(t, offsets(nl, lookups));
    out->n = 0;
    lb_write(t, out);
}

/* GDEF 1.3: glyph classes, mark attachment classes, mark glyph sets (their
 * coverages) and a variation store given as bytes. Any may be NULL. */
static inline void gdef_table(fb *out, const lnode *cls, const lnode *attach, int nsets, lnode *const *sets,
                              const uint8_t *store, size_t store_len) {
    lnode *t = node(), *ms = NULL;
    if (nsets) {
        ms = node();
        w16(ms, 1); w16(ms, nsets);
        for (int i = 0; i < nsets; i++) o32(ms, sets[i]);
    }
    w16(t, 1); w16(t, 3); o16(t, cls); w16(t, 0); w16(t, 0); o16(t, attach); o16(t, ms); w32(t, 0);
    out->n = 0;
    lb_write(t, out);
    if (store) {
        set32(out, 14, (uint32_t)out->n);
        pbytes(out, store, store_len);
    }
}
#endif
