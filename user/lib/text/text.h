/* c2o-text: C2O's text library (milestone G7, decision 029). Our own code,
 * written from the OpenType specification on learn.microsoft.com (see
 * research/g7-text); no code from other text libraries.
 *
 * T1, this part: open a font with TrueType outlines, map characters to
 * glyphs, read its metrics, and give a glyph's outline as a c2o-gfx path.
 * A font is untrusted: every offset and count in it is checked before use,
 * and work on one glyph is bounded.
 *
 * Freestanding like c2o-gfx: memset and memcpy only, memory from the
 * path's allocator. A txt_font keeps pointers into the caller's bytes,
 * changes nothing after txt_font_open, and may be shared by threads. */
#ifndef C2O_TEXT_H
#define C2O_TEXT_H
#include <stddef.h>
#include <stdint.h>
#include "gfx.h"

enum {
    TXT_OK = 0,
    TXT_ENOMEM = -1,
    TXT_EINVAL = -2,       /* a bad argument */
    TXT_EFORMAT = -3,      /* the font breaks the format's rules */
    TXT_EUNSUPPORTED = -4, /* a valid font we don't read (CFF outlines, ...) */
    TXT_ELIMIT = -5,       /* a glyph over the limits below */
};

#define TXT_MAX_DEPTH 8            /* composites inside composites */
#define TXT_MAX_COMPONENTS 256     /* in one glyph, all levels together */
#define TXT_MAX_POINTS 65536u      /* in one glyph, all levels together */

typedef struct { uint32_t off, len; } txt_table;   /* inside the file */

typedef struct txt_font {
    const uint8_t *data;
    size_t size;
    txt_table hmtx, cmap, loca, glyf;
    uint32_t cmap_sub;             /* the chosen subtable, from the file's start */
    uint16_t cmap_format;          /* 4 or 12; 0: no usable one (every character is glyph 0) */
    uint16_t units_per_em, num_glyphs, num_hmetrics;
    uint8_t long_loca;
    int16_t ascent, descent, line_gap;   /* font units; descent is usually negative */
} txt_font;

/* How many fonts the file holds (more than one: a collection), or an error. */
int txt_font_count(const void *data, size_t size);
/* Opens font `index` of the file. data must stay as long as the font is used. */
int txt_font_open(txt_font *f, const void *data, size_t size, uint32_t index);

/* The glyph for a character; 0 (the "missing" glyph) if the font has none. */
uint32_t txt_glyph_index(const txt_font *f, uint32_t codepoint);
/* The advance width in font units; 0 for a glyph that doesn't exist. */
uint16_t txt_advance(const txt_font *f, uint32_t glyph);

/* Appends the glyph's outline to p (fill it GFX_NONZERO): font units times
 * scale, y turned downwards, the glyph's origin at (x, y). An empty glyph
 * (a space) appends nothing. On an error p is left as it was, except that
 * a path the allocator refused is poisoned, as c2o-gfx does. */
int txt_glyph_outline(const txt_font *f, uint32_t glyph, float scale, float x, float y, gfx_path *p);

#endif
