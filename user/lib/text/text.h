/* c2o-text: C2O's text library (milestone G7, decision 029). Our own code,
 * written from the OpenType specification on learn.microsoft.com (see
 * research/g7-text); no code from other text libraries.
 *
 * T1: open a font with TrueType outlines, map characters to glyphs, read
 * its metrics, and give a glyph's outline as a c2o-gfx path.
 * T2: variable fonts. A txt_instance holds a place on the font's axes
 * (weight, optical size, ...) and the *_at calls take one.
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
#define TXT_MAX_AXES 16            /* in a variable font */
#define TXT_MAX_VAR_WORK (1u << 22) /* variation steps in one glyph, see var.c */

#define TXT_TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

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
    uint8_t typo_metrics;          /* those three are OS/2's sTypo values */
    /* variations; a table of length 0 is not used */
    txt_table avar, gvar, hvar, mvar;
    uint32_t axes;                 /* fvar's axis records, from the file's start */
    uint16_t axis_size, axis_count; /* axis_count 0: not a variable font */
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

/* ---- variable fonts ---- */

/* One axis, in the values a program asks for (wght 400, opsz 14). */
typedef struct {
    uint32_t tag;
    float min, def, max;
} txt_axis;

/* A place on a font's axes, normalised: -1, 0 and 1 (in 2.14) are the
 * axis's minimum, default and maximum. All zeros is the default instance.
 * It holds no pointer: copy it, share it. */
typedef struct {
    int16_t coord[TXT_MAX_AXES];
} txt_instance;

/* The number of axes, 0 for a font that isn't variable, or TXT_ELIMIT for
 * more than TXT_MAX_AXES (such a font still draws its default). */
int txt_axis_count(const txt_font *f);
int txt_axis_info(const txt_font *f, uint32_t index, txt_axis *axis);

/* Makes `in` the default instance. */
int txt_instance_init(txt_instance *in, const txt_font *f);
/* Sets the axis with this tag, clamped to the axis's range. TXT_EINVAL for
 * a tag the font doesn't have or a value that isn't finite. On an error
 * `in` is left as it was. */
int txt_instance_set(txt_instance *in, const txt_font *f, uint32_t tag, float value);

/* The calls above for an instance. With in NULL or the default instance
 * they give exactly what the calls above give. */
int txt_glyph_outline_at(const txt_font *f, const txt_instance *in, uint32_t glyph, float scale, float x, float y,
                         gfx_path *p);
/* Rounded to font units. A glyph whose variation data is broken keeps its
 * default advance. */
uint16_t txt_advance_at(const txt_font *f, const txt_instance *in, uint32_t glyph);

typedef struct {
    int16_t ascent, descent, line_gap; /* as in txt_font */
} txt_metrics;
void txt_metrics_at(const txt_font *f, const txt_instance *in, txt_metrics *m);

#endif
