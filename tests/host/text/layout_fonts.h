/* The fonts of the layout tests (T6), built in memory with font_build.h and
 * font_layout_build.h: block shapes with advances chosen so that widths come
 * out exact. The host tests, the simple model, the fuzzer and the boot
 * case's font tool share them. Our own code. */
#ifndef C2O_LAYOUT_FONTS_H
#define C2O_LAYOUT_FONTS_H
#include <stdio.h>
#include "font_layout_build.h"

#define LF_CHARS 480

typedef struct { uint32_t cp; int adv; } lf_char;
typedef struct {
    lf_char c[LF_CHARS];    /* glyph i + 1 is c[i]; glyph 0 is the box */
    int n, upem;
} lf_set;

static inline void lf_add(lf_set *s, uint32_t first, uint32_t last, int adv) {
    for (uint32_t cp = first; cp <= last; cp++) {
        if (s->n >= LF_CHARS) abort();
        s->c[s->n++] = (lf_char){ cp, adv };
    }
}
static inline int lf_glyph(const lf_set *s, uint32_t cp) {
    for (int i = 0; i < s->n; i++)
        if (s->c[i].cp == cp) return i + 1;
    return 0;
}
static inline int lf_advance(const lf_set *s, int glyph) { return glyph ? s->c[glyph - 1].adv : s->upem / 2; }
static inline void lf_set_adv(lf_set *s, uint32_t cp, int adv) {
    for (int i = 0; i < s->n; i++)
        if (s->c[i].cp == cp) s->c[i].adv = adv;
}

/* The main font: Latin, digits, punctuation, two ideographs. */
static inline void lf_latin(lf_set *s) {
    s->n = 0;
    s->upem = 1000;
    lf_add(s, ' ', ' ', 250);
    lf_add(s, 'a', 'z', 500);
    lf_add(s, 'A', 'Z', 600);
    lf_add(s, '0', '9', 500);
    lf_add(s, '!', '!', 250);
    lf_add(s, ',', ',', 250);
    lf_add(s, '-', '-', 300);
    lf_add(s, '.', '.', 250);
    lf_add(s, '(', ')', 300);
    lf_add(s, '>', '>', 500);
    lf_add(s, 0xA0, 0xA0, 250);
    lf_add(s, 0x301, 0x301, 0);
    lf_add(s, 0x2026, 0x2026, 750);
    lf_add(s, 0x4E00, 0x4E00, 1000);
    lf_add(s, 0x4E8C, 0x4E8C, 1000);
    lf_set_adv(s, 'i', 200);
    lf_set_adv(s, 'l', 250);
    lf_set_adv(s, 'm', 750);
    lf_set_adv(s, 'w', 750);
}

/* The second font, with half as many units to the em (so its line box is
 * twice as high): Hebrew and one Cyrillic letter. */
static inline void lf_hebrew(lf_set *s) {
    s->n = 0;
    s->upem = 500;
    lf_add(s, ' ', ' ', 125);
    lf_add(s, 0x5D0, 0x5EA, 300);
    lf_add(s, '(', ')', 150);
    lf_add(s, 0x431, 0x431, 250);
    lf_add(s, 0x5F3, 0x5F3, 100);
}

static inline void lf_rect(fpt *p, int *np, int x0, int y0, int x1, int y1, int hole) {
    int n = *np;
    if (!hole) {
        p[n] = (fpt){ x0, y0, 1 }; p[n + 1] = (fpt){ x0, y1, 1 }; p[n + 2] = (fpt){ x1, y1, 1 }; p[n + 3] = (fpt){ x1, y0, 1 };
    } else {
        p[n] = (fpt){ x0, y0, 1 }; p[n + 1] = (fpt){ x1, y0, 1 }; p[n + 2] = (fpt){ x1, y1, 1 }; p[n + 3] = (fpt){ x0, y1, 1 };
    }
    *np = n + 4;
}

/* One glyph's shape in units of 1000 to the em: a block with a cut corner
 * whose height and cut depend on the character, so letters can be told
 * apart; a box for glyph 0; a small high block for a mark. */
static inline void lf_outline(fontspec *S, uint32_t cp, int adv, int upem) {
    fpt p[16];
    int np = 0, ends[2], nc = 1;
    int k = upem;                           /* shapes scale with the em */
    if (cp == ' ' || cp == 0xA0) {
        end_glyph(S);
        return;
    }
    if (!cp) {                              /* the missing glyph */
        lf_rect(p, &np, 40 * k / 1000, 0, adv - 40 * k / 1000, 700 * k / 1000, 0);
        ends[0] = np - 1;
        lf_rect(p, &np, 100 * k / 1000, 60 * k / 1000, adv - 100 * k / 1000, 640 * k / 1000, 1);
        ends[1] = np - 1;
        nc = 2;
    } else if (!adv) {                      /* a mark: before the pen */
        lf_rect(p, &np, -300 * k / 1000, 780 * k / 1000, -150 * k / 1000, 900 * k / 1000, 0);
        ends[0] = np - 1;
    } else {
        int x0 = 40 * k / 1000, x1 = adv - 40 * k / 1000, top = (480 + (int)(cp % 6) * 44) * k / 1000;
        int bottom = strchr("gjpqy", (int)(cp < 128 ? cp : 1)) ? -200 * k / 1000 : 0;
        int cut = (60 + (int)(cp % 5) * 40) * k / 1000;
        if (x1 - x0 < cut) cut = (x1 - x0) / 2;
        p[0] = (fpt){ x0, bottom, 1 };
        p[1] = (fpt){ x0, top, 1 };
        p[2] = (fpt){ x1 - cut, top, 1 };
        p[3] = (fpt){ x1, top - cut, 1 };
        p[4] = (fpt){ x1, bottom, 1 };
        np = 5;
        ends[0] = 4;
    }
    simple_glyph(&S->glyf, p, np, ends, nc, 1);
    end_glyph(S);
}

/* LF_LAYOUT: ligatures "fi" (advance 800) and "->" (900), and a kern of
 * -200 between "-" and "a". LF_AXES: the axes wght and opsz, which change no
 * outline (there is no gvar). LF_LATN: the layout tables name only the
 * script latn, so their features reach only text shaped as Latin. LF_GROW
 * (with LF_LAYOUT): "a" becomes four "b"s; LF_BURST: forty. LF_LAYOUT also
 * moves "!" 100 units right and 200 up. LF_CHAIN (with LF_LAYOUT): an "a"
 * before a "z" or before such an "a" turns 10 units wide, so a line shaped
 * without the "z" is far wider than the same letters were in the text.
 * LF_SLOW: a variable font of 16 axes whose HVAR makes every advance cost
 * 16 x 16384 steps (axis wght, 100..900). LF_BUSY (with LF_AXES): "a" has
 * 4095 tuples of gvar data, so reading its outline or advance costs about
 * 80,000 steps. Neither moves anything. LF_STACK (with LF_LAYOUT): each
 * combining acute sits 200 units above the one before (mkmk). LF_HEAVY: "a"
 * is LF_HEAVY_POINTS contours of one point, which takes long to read and
 * draws nothing; "b" is one contour of twice that many points without its
 * coordinates, so it fails after its flags are read. LF_DENSE: "c" is a
 * square two ems wide and high with LF_HEAVY_POINTS points more on one
 * corner, off the curve, so that its path holds twice what is read. */
#define LF_LAYOUT 1
#define LF_AXES 2
#define LF_LATN 4
#define LF_GROW 8
#define LF_BURST 16
#define LF_CHAIN 32
#define LF_SLOW 64
#define LF_BUSY 128
#define LF_SLOW_REGIONS 16384
#define LF_STACK 256
#define LF_HEAVY 512
#define LF_DENSE 1024
#define LF_HEAVY_POINTS 30000

/* n points with the flags fl, as repeats. */
static inline void lf_flags(fb *f, unsigned fl, int n) {
    for (; n > 0; n -= 256) {
        p8(f, fl | 8);
        p8(f, (unsigned)(n < 256 ? n : 256) - 1);
    }
}

/* The header of a glyph of nc contours, its box left empty. */
static inline void lf_header(fb *f, int nc) {
    p16(f, nc);
    for (int i = 0; i < 4; i++) p16(f, 0);
}

static inline void lf_many_contours(fontspec *S) {
    fb *f = &S->glyf;
    lf_header(f, LF_HEAVY_POINTS);
    for (int i = 0; i < LF_HEAVY_POINTS; i++) p16(f, i);
    p16(f, 0);                               /* no instructions */
    lf_flags(f, 0x31, LF_HEAVY_POINTS);      /* on the curve, where the last was */
    if (f->n & 1) p8(f, 0);
    end_glyph(S);
}

static inline void lf_cut_short(fontspec *S) {
    fb *f = &S->glyf;
    lf_header(f, 1);
    p16(f, 2 * LF_HEAVY_POINTS - 1);
    p16(f, 0);
    lf_flags(f, 0x01, 2 * LF_HEAVY_POINTS);  /* words for x and y, which aren't there */
    if (f->n & 1) p8(f, 0);
    end_glyph(S);
}

static inline void lf_dense(fontspec *S) {
    fb *f = &S->glyf;
    lf_header(f, 1);
    p16(f, LF_HEAVY_POINTS + 3);
    p16(f, 0);
    lf_flags(f, 0x31, 1);                    /* (0, 0) */
    lf_flags(f, 0x11, 1);                    /* up: x the same, y a word */
    lf_flags(f, 0x21, 1);                    /* right */
    lf_flags(f, 0x11, 1);                    /* down */
    lf_flags(f, 0x30, LF_HEAVY_POINTS);      /* and stays there, off the curve */
    p16(f, 2000);                            /* x: of the point going right */
    p16(f, 2000);                            /* y: up, then down */
    p16(f, -2000);
    if (f->n & 1) p8(f, 0);
    end_glyph(S);
}

/* Builds the set into out (which must hold it); the number of bytes. */
static inline size_t lf_build(const lf_set *s, int flags, fb *out) {
    static fontspec S;
    static fb gsub, gpos, sub;
    memset(&S, 0, sizeof S);
    S.upem = s->upem;
    S.long_loca = 1;
    int liga = 0;
    lf_outline(&S, 0, s->upem / 2, s->upem);
    S.adv[0] = s->upem / 2;
    for (int i = 0; i < s->n; i++) {
        S.adv[S.nglyphs] = s->c[i].adv;
        if ((flags & LF_HEAVY) && s->c[i].cp == 'a') lf_many_contours(&S);
        else if ((flags & LF_HEAVY) && s->c[i].cp == 'b') lf_cut_short(&S);
        else if ((flags & LF_DENSE) && s->c[i].cp == 'c') lf_dense(&S);
        else lf_outline(&S, s->c[i].cp, s->c[i].adv, s->upem);
    }
    if (flags & LF_LAYOUT) {
        liga = S.nglyphs;
        S.adv[S.nglyphs] = 800;
        lf_outline(&S, 'M', 800, s->upem);
        S.adv[S.nglyphs] = 900;
        lf_outline(&S, 'N', 900, s->upem);
        S.adv[S.nglyphs] = 10;
        lf_outline(&S, 'i', 10, s->upem);
    }
    S.nhm = S.nglyphs;
    /* cmap: format 12, a group a character, in order of code points */
    static lf_char sorted[LF_CHARS];
    memcpy(sorted, s->c, sizeof *sorted * (size_t)s->n);
    static uint16_t gid[LF_CHARS];
    for (int i = 0; i < s->n; i++) gid[i] = (uint16_t)(i + 1);
    for (int i = 1; i < s->n; i++)
        for (int j = i; j && sorted[j].cp < sorted[j - 1].cp; j--) {
            lf_char t = sorted[j]; sorted[j] = sorted[j - 1]; sorted[j - 1] = t;
            uint16_t g = gid[j]; gid[j] = gid[j - 1]; gid[j - 1] = g;
        }
    sub.n = 0;
    p16(&sub, 12); p16(&sub, 0); p32(&sub, 16 + 12 * (uint32_t)s->n); p32(&sub, 0); p32(&sub, (uint32_t)s->n);
    for (int i = 0; i < s->n; i++) { p32(&sub, sorted[i].cp); p32(&sub, sorted[i].cp); p32(&sub, gid[i]); }
    fb *c = &S.cmap;
    c->n = 0;
    p16(c, 0); p16(c, 1); p16(c, 3); p16(c, 10); p32(c, 12);
    for (size_t i = 0; i < sub.n; i++) p8(c, sub.b[i]);
    gsub.n = gpos.n = 0;
    if (flags & LF_LAYOUT) {
        lb_reset();
        int f = lf_glyph(s, 'f'), i = lf_glyph(s, 'i'), hy = lf_glyph(s, '-'), gt = lf_glyph(s, '>');
        lnode *lig_f[] = { ligature(liga, 2, i) }, *lig_h[] = { ligature(liga + 1, 2, gt) };
        static int bs[40];
        int times = flags & LF_BURST ? 40 : 4;
        for (int k = 0; k < times; k++) bs[k] = lf_glyph(s, 'b');
        lnode *lookups[] = { lookup(4, 0, ligatures(f, 1, lig_f)), lookup(4, 0, ligatures(hy, 1, lig_h)),
                             lookup(2, 0, sequence(lf_glyph(s, 'a'), times, bs)) };
        int nl = flags & (LF_GROW | LF_BURST) ? 3 : 2;
        lb_feature lf = { .tag = "liga", .n = nl, .lookups = { 0, 1, 2 } };
        if (flags & LF_CHAIN) {
            lnode *ahead[] = { cov(lf_glyph(s, 'z'), liga + 2, 0) };
            lookups[2] = lookup(8, 0, reverse1(lf_glyph(s, 'a'), liga + 2, 0, NULL, 1, ahead));
            nl = lf.n = 3;
        }
        lb_script sc = { .tag = flags & LF_LATN ? "latn" : "DFLT", .n = 1, .features = { 0 }, .required = 0xffff };
        layout_table(&gsub, &sc, 1, &lf, 1, lookups, nl);
        /* PairPos format 1: (-, a) moves the hyphen's advance by -200 */
        lnode *set = node(), *pp = node();
        w16(set, 1); w16(set, lf_glyph(s, 'a')); w16(set, -200);
        w16(pp, 1); o16(pp, cov(hy, 0)); w16(pp, 4); w16(pp, 0); w16(pp, 1); o16(pp, set);
        /* SinglePos format 1: "!" by (100, 200) */
        lnode *sp = node();
        w16(sp, 1); o16(sp, cov(lf_glyph(s, '!'), 0)); w16(sp, 3); w16(sp, 100); w16(sp, 200);
        lnode *plk[3] = { lookup(2, 0, pp), lookup(1, 0, sp) };
        int np = 2;
        if (flags & LF_STACK) {
            /* MarkMarkPos: a mark's (0, 0) on the one below's (0, 200) */
            int acute = lf_glyph(s, 0x301), cls[] = { 0 };
            lnode *mine[] = { anchor(0, 0) }, *theirs[] = { anchor(0, 200) };
            plk[2] = lookup(6, 0, mark_pos(cov(acute, 0), cov(acute, 0), 1, mark_array(1, cls, mine),
                                           anchor_rows(1, 1, theirs)));
            np = 3;
        }
        lb_feature kf = { .tag = "kern", .n = np, .lookups = { 0, 1, 2 } };
        layout_table(&gpos, &sc, 1, &kf, 1, plk, np);
    }
    static fb fvar, hvar, gvar;
    fvar.n = hvar.n = gvar.n = 0;
    if (flags & LF_AXES) {
        static const var_axis axes[] = { { "wght", 100, 400, 900 }, { "opsz", 14, 14, 32 } };
        fvar_table(&fvar, axes, 2);
    }
    if (flags & LF_SLOW) {
        static var_axis axes[16];
        static char tags[16][5];
        for (int i = 0; i < 16; i++) {
            snprintf(tags[i], 5, i ? "ax%02d" : "wght", i);
            axes[i] = i ? (var_axis){ tags[i], 0, 0, 1 } : (var_axis){ tags[i], 100, 400, 900 };
        }
        fvar_table(&fvar, axes, 16);
        /* HVAR: one item whose set lists the one region many times over */
        p16(&hvar, 1); p16(&hvar, 0); p32(&hvar, 20); p32(&hvar, 0); p32(&hvar, 0); p32(&hvar, 0);
        size_t store = hvar.n;
        p16(&hvar, 1); p32(&hvar, 12); p16(&hvar, 1); p32(&hvar, 12 + 4 + 6 * 16);
        p16(&hvar, 16); p16(&hvar, 1); /* the region: wght from 0 to 1 */
        for (int i = 0; i < 16; i++) { p16(&hvar, 0); p16(&hvar, i ? 0 : 0x4000); p16(&hvar, i ? 0 : 0x4000); }
        p16(&hvar, 1); p16(&hvar, 0); p16(&hvar, LF_SLOW_REGIONS);
        for (int i = 0; i < LF_SLOW_REGIONS; i++) p16(&hvar, 0);
        for (int i = 0; i < LF_SLOW_REGIONS; i++) p8(&hvar, 0);
        set32(&hvar, 8, (uint32_t)(hvar.n - 0)); /* every glyph: item 0 */
        p8(&hvar, 0); p8(&hvar, 0); p16(&hvar, 1); p8(&hvar, 0);
        (void)store;
    }
    if (flags & LF_BUSY) {
        static gvar_spec spec;
        static var_tuple tuples[4095];
        static const int zeros[64];
        memset(&spec, 0, sizeof spec);
        spec.axes = 2;
        spec.nshared = 1;
        spec.shared[0][0] = 1.0;
        spec.long_offsets = 1;
        for (int t = 0; t < 4095; t++)
            tuples[t] = (var_tuple){ .shared = 0, .npts = -1, .dx = zeros, .dy = zeros, .ndx = 9 };
        int a = lf_glyph(s, 'a');
        while (spec.nglyphs < a) end_var(&spec);
        glyph_var(&spec.data, 2, tuples, 4095, NULL, -2);
        end_var(&spec);
        gvar_table(&gvar, &spec, S.nglyphs);
    }
    var_extra x[] = { { "GSUB", &gsub }, { "GPOS", &gpos }, { "fvar", &fvar }, { "HVAR", &hvar }, { "gvar", &gvar } };
    out->n = 0;
    build_var_font(&S, x, 5, out);
    return out->n;
}
#endif
