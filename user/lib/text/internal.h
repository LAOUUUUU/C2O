/* c2o-text: what the files of the library share. */
#ifndef C2O_TEXT_INTERNAL_H
#define C2O_TEXT_INTERNAL_H
#include "text.h"
#include "ucd.h"

static inline uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline int32_t s16(const uint8_t *p) { uint32_t v = u16(p); return v < 0x8000 ? (int32_t)v : (int32_t)v - 0x10000; }
static inline uint32_t u32(const uint8_t *p) { return u16(p) << 16 | u16(p + 2); }

/* Moves made by variations are kept in units of 1/2^32 of a font unit, and
 * clamped, so that no font can make a sum overflow. */
#define TXT_UNIT 4294967296.0 /* 2^32 */

/* How far the two horizontal phantom points (the ends of the advance) move,
 * and the steps spent besides TXT_MAX_VAR_WORK's: tuple headers and shared
 * point numbers read. */
typedef struct {
    int64_t x0, x1;
    uint32_t read;
} txt_phantoms;

/* The points one glyph's variation data moves: its outline points, or its
 * components for a composite. The four phantom points come after them. */
typedef struct {
    uint32_t n;
    int64_t *x, *y;            /* the moves, zeroed; NULL: only the phantoms are wanted */
    /* for a simple glyph, to infer the moves of points a tuple leaves out */
    const gfx_point *pts;      /* the default places of the n points */
    const uint32_t *ends;      /* each contour's last point, counted from `first`; NULL: composite */
    uint32_t contours, first;
    int32_t *tx, *ty;          /* one tuple's deltas */
    uint8_t *given;
} txt_points;

/* var.c */
int txt_var_open(txt_font *f, txt_table fvar, txt_table avar, txt_table gvar, txt_table hvar, txt_table mvar);
int txt_var_active(const txt_font *f, const txt_instance *in);
int txt_gvar_glyph(const txt_font *f, const int16_t *coord, uint32_t glyph, const txt_points *pt,
                   txt_phantoms *ph, uint32_t *work);
int txt_hvar_advance(const txt_font *f, const int16_t *coord, uint32_t glyph, int64_t *move, uint64_t *budget);
int txt_store_move(const txt_font *f, txt_table table, uint32_t at, const int16_t *coord, uint32_t outer,
                   uint32_t inner, int64_t *move, uint64_t *budget); /* at <= table.len */
/* txt_advance_at, its steps paid from *budget; when that is gone, the
 * default advance. One store lookup costs its regions times the axes, at
 * most 65535 * TXT_MAX_AXES. */
uint16_t txt_advance_work(const txt_font *f, const txt_instance *in, uint32_t glyph, uint64_t *budget);

/* font.c: txt_glyph_outline_at with the variation steps paid from *budget
 * (at most TXT_MAX_VAR_WORK a glyph). TXT_ELIMIT with *budget 0: they ran
 * out. *decoded: what reading the glyph took, whether or not it can be drawn:
 * its points, contours and components, at least 1. A glyph can hold tens of
 * thousands of them and draw nothing, so callers bound it apart from what
 * the path holds. */
int txt_outline_budget(const txt_font *f, const txt_instance *in, uint32_t glyph, float scale, float x, float y,
                       gfx_path *p, uint64_t *budget, uint32_t *decoded);

/* ---- layout tables (otl.c, shape.c) ---- */

/* One table. A read past its end gives 0 and sets bad: read what a step
 * needs, then look at bad before changing anything. Offsets are 64-bit, so
 * that adding the file's 16- and 32-bit ones can't wrap. */
typedef struct {
    const uint8_t *d;
    uint32_t n;
    int bad;
} txt_view;

static inline uint32_t txt_r16(txt_view *v, uint64_t at) {
    if (at + 2 > v->n) { v->bad = 1; return 0; }
    return u16(v->d + at);
}
static inline uint32_t txt_r32(txt_view *v, uint64_t at) {
    if (at + 4 > v->n) { v->bad = 1; return 0; }
    return u32(v->d + at);
}

/* The coverage index of the glyph in the Coverage table at `at`, or -1. */
int32_t txt_coverage(txt_view *v, uint64_t at, uint32_t glyph);
/* The glyph's class in the ClassDef table at `at`; at 0 (no table): 0. */
uint32_t txt_class(txt_view *v, uint64_t at, uint32_t glyph);

/* Default-ignorable characters: they show nothing (shape.c). */
int txt_ignorable(uint32_t cp);

/* ---- layout (layout.c, hit.c) ---- */

/* A bit per byte of a layout's graphemes, shows and breaks; in graphemes the
 * end of the text counts. */
static inline int txt_gstart(const uint8_t *bits, size_t at) { return bits[at / 8] >> (at % 8) & 1; }

/* Characters that end a line: the line breaking rules' and the separators
 * that only the bidirectional rules know (U+001C to U+001E). */
static inline int txt_breakchar(uint32_t cp) {
    return (cp >= 0x0A && cp <= 0x0D) || (cp >= 0x1C && cp <= 0x1E) || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}

/* Whether any character of [from, to) shows something. A grapheme that
 * doesn't takes no width. */
static inline int txt_shows(const char *text, size_t len, size_t from, size_t to) {
    while (from < to) {
        uint32_t cp;
        from = txt_utf8_next(text, len, from, &cp);
        if (!txt_ignorable(cp)) return 1;
    }
    return 0;
}

/* What the shaping calls of one layout share: the steps left, and the
 * variable advances already found, by the caller's face number and glyph. */
#define TXT_ADVANCE_SLOTS 1024u
typedef struct {
    uint64_t left;
    uint32_t face;                          /* the plan's, set before each call */
    uint32_t key[TXT_ADVANCE_SLOTS];        /* face << 16 | glyph, plus 1; 0: empty */
    uint16_t advance[TXT_ADVANCE_SLOTS];
} txt_shared;

/* txt_shape, also saying how many steps of its budget were used (of lookups
 * only when shared is NULL). With shared, lookups and variable advances are
 * paid from shared->left too; what is left undone when it is gone stays
 * undone, and advances are the defaults. */
int txt_shape_run(const txt_plan *plan, const char *text, size_t len, txt_glyph *out, size_t cap, size_t *n,
                  txt_shared *shared, uint64_t *steps);

#endif
