/* c2o-text T6: paragraph layout, hit testing, selection, a glyph cache and
 * drawing through c2o-gfx. Our own code. The line breaking and reordering
 * rules are those of UAX #14 and UAX #9 (linebreak.c, bidi.c); how they are
 * put together here is described in docs/modules/text.md.
 *
 * Freestanding like the rest of c2o-text: memset and memcpy only, all memory
 * from the caller's gfx_allocator. A layout or a cache belongs to one thread
 * at a time; fonts may be shared. */
#ifndef C2O_TEXT_LAYOUT_H
#define C2O_TEXT_LAYOUT_H
#include "bidi.h"
#include "text.h"

/* Positions, sizes and widths are in 1/64 of a pixel. */
#define TXT_PX(px) ((int32_t)((px) * 64))
#define TXT_NO_WIDTH INT32_MAX

#define TXT_MAX_TEXT (1u << 20)     /* bytes of text in one layout */
#define TXT_MAX_STYLES 32
#define TXT_MAX_SPANS (1u << 16)
#define TXT_MAX_FALLBACK 4          /* fonts tried after the style's own */
#define TXT_MAX_SIZE TXT_PX(1024)   /* font size */
#define TXT_MAX_WIDTH (1 << 29)
#define TXT_COORD_MAX ((1 << 30) - 1) /* positions saturate at this and its negative */
#define TXT_ITEM_BYTES 1024         /* one shaped piece is about this long at most */
#define TXT_MAX_BACKOFF 8           /* times a line that doesn't fit is made shorter */
/* The shaping steps of one layout, lookups and variable advances together:
 * a base and a share for each byte of text, over all its shaping calls. */
#define TXT_LAYOUT_STEPS_BASE (1u << 23)
#define TXT_LAYOUT_STEPS_PER_BYTE 4096u
/* The outlines one layout reads for its ink bounds, a base and a share for
 * each byte, twice over: this much for their variation steps, and this much
 * for reading them (points, contours and components). */
#define TXT_INK_WORK_BASE (1u << 22)
#define TXT_INK_WORK_PER_BYTE 64u

typedef struct {
    const txt_font *font;
    uint32_t size;                  /* 1/64 px; 1 .. TXT_MAX_SIZE */
    uint16_t weight;                /* the 'wght' axis; 0: the font's default */
    uint16_t optical;               /* the 'opsz' axis; 0: the size in px */
    uint8_t colour;                 /* index into the palette given to txt_layout_draw */
    const txt_feature *features;    /* as txt_plan_init's */
    uint32_t nfeatures;
} txt_style;

/* Text from byte `start` up to the next span's start has this style. */
typedef struct { uint32_t start, style; } txt_span;

typedef enum { TXT_ALIGN_START, TXT_ALIGN_END, TXT_ALIGN_CENTRE } txt_align;

typedef struct {
    const char *text;               /* UTF-8; read by txt_layout_make only */
    size_t len;
    const txt_style *styles;
    uint32_t nstyles;               /* 1 .. TXT_MAX_STYLES */
    const txt_span *spans;          /* ascending starts, the first 0; nspans 0: all style 0 */
    uint32_t nspans;
    const txt_font *const *fallback; /* tried in order for what the style's font lacks */
    uint32_t nfallback;
    uint32_t language;              /* OpenType language tag, or 0 */
    enum txt_dir direction;         /* each paragraph's direction */
    int32_t width;                  /* 0 .. TXT_MAX_WIDTH, or TXT_NO_WIDTH */
    txt_align align;
    uint8_t wrap;                   /* 1: break lines to the width */
    uint8_t ellipsis;               /* 1: end a cut line with U+2026, in the style of the last
                                     * cluster with a width before it, after as much as fits
                                     * with it */
    uint32_t max_lines;             /* 0: no limit */
    int32_t tab;                    /* distance between tab stops; 0: 8 spaces of the first style.
                                     * A stop closer than half such a space is passed over */
} txt_paragraph;

/* A font at a size, weight and colour: style s with font k of its chain is
 * faces[s * (1 + nfallback) + k]. */
typedef struct {
    const txt_font *font;
    txt_instance in;
    uint32_t size;                  /* 1/64 px */
    int32_t ascent, descent, gap;   /* 1/64 px, whole pixels, not negative */
    uint8_t colour, style;
} txt_face;

enum { TXT_RUN_TEXT, TXT_RUN_TAB, TXT_RUN_BREAK, TXT_RUN_ELLIPSIS };

/* A piece of a line: one face and one direction. */
typedef struct {
    uint32_t start, end;            /* bytes of the text; an ellipsis has end == start */
    uint32_t first_glyph, nglyphs;
    int32_t x, width;
    uint16_t face;
    uint8_t level, kind;            /* bidi level; TXT_RUN_* */
    /* what its glyphs' outlines cover (empty: x0 > x1), and how far any one
     * of them reaches left and right of its origin: what a draw culls by */
    int32_t ink_x0, ink_y0, ink_x1, ink_y1;
    int32_t reach_left, reach_right;
} txt_run;

typedef struct {
    uint32_t glyph;
    uint32_t cluster;               /* byte offset of its cluster */
    int32_t pen;                    /* where its advance box starts */
    int32_t x, y;                   /* the origin to draw it at; y downwards from the layout's top */
} txt_placed;

typedef struct {
    uint32_t start, end;            /* bytes [start, end), its break included */
    uint32_t content;               /* where the hanging spaces and break start, or the cut */
    uint32_t first_run, nruns;      /* left to right */
    int32_t x, width;               /* of the content, without what hangs */
    int32_t top, baseline, height;  /* the fonts on it, and at least its first style's */
    uint8_t rtl;                    /* the paragraph's direction */
    uint8_t ellipsis;
} txt_line;

typedef struct {
    gfx_allocator al;
    size_t len;                     /* bytes of the text */
    txt_line *lines;
    txt_run *runs;
    txt_placed *glyphs;
    txt_face *faces;
    /* a bit per byte: a grapheme cluster starts here; and where one does,
     * whether it shows anything and whether it is a line break */
    uint8_t *graphemes, *shows, *breaks;
    uint32_t nlines, nruns, nglyphs, nfaces;
    uint32_t cap_lines, cap_runs, cap_glyphs;
    int32_t width, height;          /* of the widest line's content, and of all lines */
    uint8_t truncated;              /* text was left out (max_lines) or cut (ellipsis) */
    uint64_t shaped;                /* bytes given to the shaper: for tests of the work bound */
    uint64_t steps;                 /* shaping steps used: also for tests */
    uint64_t decoded;               /* outline work for the ink bounds: also for tests */
} txt_layout;

/* Lays out a paragraph. TXT_EINVAL for bad arguments, TXT_ENOMEM, and
 * TXT_ELIMIT for a text over TXT_MAX_TEXT or a font that makes more than
 * TXT_MAX_GROWTH glyphs a byte. On an error l is empty and needs no free. */
int txt_layout_make(txt_layout *l, const txt_paragraph *p, const gfx_allocator *al);
void txt_layout_free(txt_layout *l);

/* ---- hit testing (both give grapheme boundaries) ---- */

/* A place in the text. upstream: it belongs to the character before it, not
 * to the one after (at a line wrap, or where the direction changes). */
typedef struct { uint32_t offset; uint8_t upstream; } txt_position;
typedef struct { int32_t x, top, height; uint32_t line; } txt_caret;
typedef struct { int32_t x, y, w, h; } txt_box;

/* The position nearest to a point of the layout. */
txt_position txt_layout_hit(const txt_layout *l, int32_t x, int32_t y);
/* Where the caret for a position goes. An offset inside a cluster is moved
 * to its start; one past the end to the end. */
int txt_layout_caret(const txt_layout *l, txt_position pos, txt_caret *out);
/* The rectangles of the bytes [from, to), line by line, left to right.
 * Returns how many there are; at most `room` are written. */
size_t txt_layout_select(const txt_layout *l, uint32_t from, uint32_t to, txt_box *boxes, size_t room);

/* ---- the glyph cache ---- */

#define TXT_CACHE_SIDE 256          /* masks are at most this wide and high */
#define TXT_CACHE_BUCKETS 4096u     /* of the cache's table */
#define TXT_DRAW_MAX_RASTERS 16384u /* outlines drawn by one txt_layout_draw ... */
#define TXT_DRAW_MAX_POINTS (1u << 22) /* ... and their points together, read or drawn */
#define TXT_DRAW_MAX_AREA (1u << 27)   /* ... and the pixels of every glyph on the clip: 16 4K screens */
#define TXT_DRAW_MAX_VAR_STEPS (1u << 26) /* ... and the variation steps of their outlines */

/* Coverage of one glyph; its top left corner is (left, top) from the whole
 * pixel of the glyph's origin. */
typedef struct {
    const uint8_t *data;
    int32_t left, top, width, height, stride;
} txt_mask;

struct txt_cache_entry;

typedef struct {
    gfx_allocator al;
    size_t limit, bytes;            /* of the entries */
    struct txt_cache_entry **buckets;
    struct txt_cache_entry *newest, *oldest;
    gfx_path path;                  /* reused for every outline */
    uint8_t *scratch;               /* TXT_CACHE_SIDE squared, where masks are drawn */
    gfx_canvas canvas;              /* on scratch */
    uint64_t draw;                  /* entries of the current draw are kept */
    uint64_t hits, misses, evictions, bypasses, uncached;
    uint32_t points;                /* of the last outline: in its path, or read if more */
    uint64_t var_steps;             /* variation steps outlines may still spend */
    uint32_t count;
} txt_cache;

/* limit: the most bytes of cached masks and their records. The table and
 * the scratch mask with its canvas (about 170 KB, and the rasteriser's edge
 * list) are not counted in it. */
int txt_cache_init(txt_cache *c, const gfx_allocator *al, size_t limit);
void txt_cache_free(txt_cache *c);
/* Drops everything. */
void txt_cache_clear(txt_cache *c);
/* Drops the masks of one font: call it before closing a font, to have the
 * room back. (A font opened later has another id, so masks left behind are
 * never used for it.) */
void txt_cache_drop_font(txt_cache *c, const txt_font *f);
/* Starts a draw: what it looks up from now on is not dropped before the
 * next txt_cache_begin. */
void txt_cache_begin(txt_cache *c);
/* The mask of a glyph at the face's size and instance, its origin `quarter`
 * (0..3) quarter pixels right of a whole pixel. 1: *m is set, valid until
 * the next call. 0: the glyph is too big for a mask; fill its outline
 * (c->path holds it). A negative TXT_ error: it can't be drawn. */
int txt_cache_glyph(txt_cache *c, const txt_face *face, uint32_t glyph, uint32_t quarter, txt_mask *m);
/* The bytes an entry with a mask of this size is counted as. */
size_t txt_cache_cost(int32_t width, int32_t height);

/* Draws a layout with its top left corner at (x, y), in 1/64 device pixels.
 * The canvas's clip and mask apply; its matrix does not (it is restored).
 * Glyphs are placed on whole pixels vertically and quarter pixels
 * horizontally. palette: non-premultiplied 0xAARRGGBB, one per colour
 * index used. A glyph that can't be drawn is left out and the first such
 * error returned; TXT_ELIMIT when the draw's limits are reached. */
int txt_layout_draw(const txt_layout *l, txt_cache *cache, gfx_canvas *canvas, int32_t x, int32_t y,
                    const uint32_t *palette, uint32_t ncolours);

#endif
