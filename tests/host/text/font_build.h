/* Builds small TrueType fonts in memory for the c2o-text tests. Our own
 * code, from the OpenType specification's table layouts. */
#ifndef C2O_FONT_BUILD_H
#define C2O_FONT_BUILD_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t b[1 << 17]; size_t n; } fb;     /* a growing byte buffer */
static inline void p8(fb *f, unsigned v) { if (f->n >= sizeof f->b) abort(); f->b[f->n++] = (uint8_t)v; }
static inline void p16(fb *f, int v) { p8(f, (unsigned)v >> 8 & 0xff); p8(f, (unsigned)v & 0xff); }
static inline void p32(fb *f, uint32_t v) { p16(f, (int)(v >> 16)); p16(f, (int)(v & 0xffff)); }
static inline void set16(fb *f, size_t at, unsigned v) { f->b[at] = (uint8_t)(v >> 8); f->b[at + 1] = (uint8_t)v; }
static inline void set32(fb *f, size_t at, uint32_t v) { set16(f, at, v >> 16); set16(f, at + 2, v & 0xffff); }

typedef struct { int x, y, on; } fpt;

/* One simple glyph; ends[] are the contours' last points. Coordinates as
 * 16-bit deltas (packed = 0) or in the short forms where they fit. */
static inline void simple_glyph(fb *f, const fpt *p, int np, const int *ends, int nc, int packed) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (int i = 0; i < np; i++) {
        if (!i || p[i].x < x0) x0 = p[i].x;
        if (!i || p[i].x > x1) x1 = p[i].x;
        if (!i || p[i].y < y0) y0 = p[i].y;
        if (!i || p[i].y > y1) y1 = p[i].y;
    }
    p16(f, nc); p16(f, x0); p16(f, y0); p16(f, x1); p16(f, y1);
    for (int i = 0; i < nc; i++) p16(f, ends[i]);
    p16(f, 3); p8(f, 1); p8(f, 2); p8(f, 3);               /* instructions, to be skipped */
    uint8_t fl[256];
    int px = 0, py = 0;
    for (int i = 0; i < np; i++) {
        int dx = p[i].x - px, dy = p[i].y - py;
        px = p[i].x; py = p[i].y;
        fl[i] = p[i].on ? 1 : 0;
        if (packed) {
            if (!dx) fl[i] |= 0x10; else if (abs(dx) < 256) fl[i] |= 0x02 | (dx > 0 ? 0x10 : 0);
            if (!dy) fl[i] |= 0x20; else if (abs(dy) < 256) fl[i] |= 0x04 | (dy > 0 ? 0x20 : 0);
        }
    }
    for (int i = 0; i < np; ) {
        int r = 1;
        while (packed && i + r < np && fl[i + r] == fl[i] && r < 256) r++;
        if (r > 1) { p8(f, fl[i] | 8); p8(f, (unsigned)r - 1); } else p8(f, fl[i]);
        i += r;
    }
    for (int axis = 0; axis < 2; axis++) {
        int prev = 0;
        for (int i = 0; i < np; i++) {
            int v = axis ? p[i].y : p[i].x, d = v - prev;
            prev = v;
            int sh = fl[i] & (axis ? 4 : 2), same = fl[i] & (axis ? 0x20 : 0x10);
            if (sh) p8(f, (unsigned)abs(d)); else if (!same) p16(f, d);
        }
    }
    if (f->n & 1) p8(f, 0);
}

typedef struct {
    fb glyf;
    uint32_t loca[512];
    int nglyphs;                   /* loca[nglyphs] is the end */
    int adv[512], lsb[512], nhm;
    fb cmap;
    int long_loca, upem, typo;     /* typo: an OS/2 table with USE_TYPO_METRICS */
    const char *skip;              /* leave this table out */
} fontspec;

static inline void end_glyph(fontspec *s) { s->loca[++s->nglyphs] = (uint32_t)s->glyf.n; }

/* The whole file at the end of out (tables 4-aligned). */
static inline void build_font(const fontspec *s, fb *out) {
    static fb t[8];
    static const char *const tag[8] = { "OS/2", "cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp" };
    for (int i = 0; i < 8; i++) t[i].n = 0;
    p16(&t[0], 4); while (t[0].n < 62) p8(&t[0], 0);
    p16(&t[0], 1 << 7); p16(&t[0], 32); p16(&t[0], 255);   /* fsSelection at 62, first, last */
    p16(&t[0], 700); p16(&t[0], -200); p16(&t[0], 50);     /* sTypo* at 68 */
    while (t[0].n < 96) p8(&t[0], 0);
    t[1] = s->cmap; t[2] = s->glyf;
    p32(&t[3], 0x00010000); p32(&t[3], 0); p32(&t[3], 0); p32(&t[3], 0x5F0F3CF5); p16(&t[3], 0); p16(&t[3], s->upem);
    while (t[3].n < 50) p8(&t[3], 0);
    p16(&t[3], s->long_loca); p16(&t[3], 0);
    p32(&t[4], 0x00010000); p16(&t[4], 900); p16(&t[4], -250); p16(&t[4], 10);
    while (t[4].n < 34) p8(&t[4], 0);
    p16(&t[4], s->nhm);
    for (int i = 0; i < s->nglyphs; i++) { if (i < s->nhm) p16(&t[5], s->adv[i]); p16(&t[5], s->lsb[i]); }
    for (int i = 0; i <= s->nglyphs; i++) { if (s->long_loca) p32(&t[6], s->loca[i]); else p16(&t[6], (int)(s->loca[i] / 2)); }
    p32(&t[7], 0x00010000); p16(&t[7], s->nglyphs); while (t[7].n < 32) p8(&t[7], 0);
    int n = 0;
    for (int i = 0; i < 8; i++) n += !(s->skip && !memcmp(s->skip, tag[i], 4)) && (i || s->typo);
    size_t base = out->n;
    p32(out, 0x00010000); p16(out, n); p16(out, 0); p16(out, 0); p16(out, 0);
    size_t dir = out->n;
    for (int i = 0; i < n * 4; i++) p32(out, 0);
    (void)base;
    for (int i = 0; i < 8; i++) {
        if ((s->skip && !memcmp(s->skip, tag[i], 4)) || (!i && !s->typo)) continue;
        while (out->n & 3) p8(out, 0);
        memcpy(out->b + dir, tag[i], 4);
        set32(out, dir + 8, (uint32_t)out->n); set32(out, dir + 12, (uint32_t)t[i].n);
        dir += 16;
        for (size_t k = 0; k < t[i].n; k++) p8(out, t[i].b[k]);
    }
}
#endif
