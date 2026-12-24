/* c2o-text: what the files of the library share. */
#ifndef C2O_TEXT_INTERNAL_H
#define C2O_TEXT_INTERNAL_H
#include "text.h"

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

/* txt_shape, also saying how many steps of its budget were used. */
int txt_shape_run(const txt_plan *plan, const char *text, size_t len, txt_glyph *out, size_t cap, size_t *n,
                  uint64_t *steps);

#endif
