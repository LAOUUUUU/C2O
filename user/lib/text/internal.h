/* c2o-text: what font.c and var.c share. */
#ifndef C2O_TEXT_INTERNAL_H
#define C2O_TEXT_INTERNAL_H
#include "text.h"

static inline uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline int32_t s16(const uint8_t *p) { uint32_t v = u16(p); return v < 0x8000 ? (int32_t)v : (int32_t)v - 0x10000; }
static inline uint32_t u32(const uint8_t *p) { return u16(p) << 16 | u16(p + 2); }

/* Moves made by variations are kept in units of 1/2^32 of a font unit, and
 * clamped, so that no font can make a sum overflow. */
#define TXT_UNIT 4294967296.0 /* 2^32 */

/* How far the two horizontal phantom points (the ends of the advance) move. */
typedef struct { int64_t x0, x1; } txt_phantoms;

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
int txt_hvar_advance(const txt_font *f, const int16_t *coord, uint32_t glyph, int64_t *move);

#endif
