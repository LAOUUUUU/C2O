/* c2o-text: Unicode character properties, UTF-8 decoding, grapheme
 * clusters (UAX #29, extended) and line breaking (UAX #14), Unicode 18.0.0,
 * default rules, untailored. Our own code, written from the annexes.
 *
 * - Text is UTF-8 bytes with a length; no terminator is needed and U+0000
 *   is an ordinary character.
 * - No allocation, no recursion, no writable state: the tables are const
 *   and threads can share them.
 * - Freestanding: the only outside calls are memset and memcpy.
 */
#ifndef C2O_TEXT_UCD_H
#define C2O_TEXT_UCD_H
#include <stddef.h>
#include <stdint.h>

/* ---- properties ------------------------------------------------------- */

/* Line break classes after rule LB1: AI, SG and XX are already AL, CJ is
 * NS, and SA is CM (Mn, Mc) or AL. tools/mkucd.py has the same order. */
enum txt_lb {
    TXT_LB_AL, TXT_LB_BK, TXT_LB_CR, TXT_LB_LF, TXT_LB_NL, TXT_LB_SP, TXT_LB_ZW,
    TXT_LB_ZWJ, TXT_LB_CM, TXT_LB_WJ, TXT_LB_GL, TXT_LB_AK, TXT_LB_AP, TXT_LB_AS,
    TXT_LB_B2, TXT_LB_BA, TXT_LB_BB, TXT_LB_CB, TXT_LB_CL, TXT_LB_CP, TXT_LB_EB,
    TXT_LB_EM, TXT_LB_EX, TXT_LB_H2, TXT_LB_H3, TXT_LB_HH, TXT_LB_HL, TXT_LB_HY,
    TXT_LB_ID, TXT_LB_IN, TXT_LB_IS, TXT_LB_JL, TXT_LB_JT, TXT_LB_JV, TXT_LB_NS,
    TXT_LB_NU, TXT_LB_OP, TXT_LB_PO, TXT_LB_PR, TXT_LB_QU, TXT_LB_RI, TXT_LB_SY,
    TXT_LB_VF, TXT_LB_VI,
    TXT_LB_COUNT
};

/* Grapheme_Cluster_Break. */
enum txt_gcb {
    TXT_GCB_OTHER, TXT_GCB_CR, TXT_GCB_LF, TXT_GCB_CONTROL, TXT_GCB_EXTEND,
    TXT_GCB_ZWJ, TXT_GCB_RI, TXT_GCB_PREPEND, TXT_GCB_SPACINGMARK, TXT_GCB_L,
    TXT_GCB_V, TXT_GCB_T, TXT_GCB_LV, TXT_GCB_LVT,
    TXT_GCB_COUNT
};

/* Indic_Conjunct_Break. */
enum txt_incb { TXT_INCB_NONE, TXT_INCB_LINKER, TXT_INCB_CONSONANT, TXT_INCB_EXTEND };

/* Bidi_Class. */
enum txt_bidi {
    TXT_BIDI_L, TXT_BIDI_R, TXT_BIDI_AL, TXT_BIDI_EN, TXT_BIDI_ES, TXT_BIDI_ET,
    TXT_BIDI_AN, TXT_BIDI_CS, TXT_BIDI_NSM, TXT_BIDI_BN, TXT_BIDI_B, TXT_BIDI_S,
    TXT_BIDI_WS, TXT_BIDI_ON, TXT_BIDI_LRE, TXT_BIDI_LRO, TXT_BIDI_RLE,
    TXT_BIDI_RLO, TXT_BIDI_PDF, TXT_BIDI_LRI, TXT_BIDI_RLI, TXT_BIDI_FSI,
    TXT_BIDI_PDI,
    TXT_BIDI_COUNT
};

/* Bidi_Paired_Bracket_Type. */
enum txt_bracket_type { TXT_BRACKET_NONE, TXT_BRACKET_OPEN, TXT_BRACKET_CLOSE };

/* One code point's properties, packed; read them with the functions below.
 * A value above 0x10FFFF gives the properties of U+FFFD. */
uint32_t txt_ucd_props(uint32_t cp);

#define TXT_P_EAST_ASIAN 0x00020000u /* East_Asian_Width F, W or H */
#define TXT_P_QU_PI      0x00040000u /* line break QU with General_Category Pi */
#define TXT_P_QU_PF      0x00080000u /* line break QU with General_Category Pf */
#define TXT_P_PICT_CN    0x00100000u /* Extended_Pictographic and unassigned */
#define TXT_P_EXTPICT    0x00200000u /* Extended_Pictographic */
#define TXT_P_MIRRORED   0x00400000u /* Bidi_Mirrored */

static inline enum txt_lb txt_p_lb(uint32_t p) { return (enum txt_lb)(p & 63u); }
static inline enum txt_gcb txt_p_gcb(uint32_t p) { return (enum txt_gcb)((p >> 6) & 15u); }
static inline enum txt_incb txt_p_incb(uint32_t p) { return (enum txt_incb)((p >> 10) & 3u); }
static inline enum txt_bidi txt_p_bidi(uint32_t p) { return (enum txt_bidi)((p >> 12) & 31u); }

/* Bidi_Mirroring_Glyph, or cp itself when there is none. */
uint32_t txt_mirror(uint32_t cp);
/* The paired bracket of cp and its type, or cp and TXT_BRACKET_NONE. The
 * caller treats U+2329/U+232A as equal to U+3008/U+3009 (UAX #9, BD16). */
uint32_t txt_bracket(uint32_t cp, enum txt_bracket_type *type);

/* ---- UTF-8 ------------------------------------------------------------ */

/* Decode the code point starting at byte `at`; returns the offset of the
 * next one. Strict: a byte that cannot start a sequence, an overlong form,
 * a surrogate, a value above 0x10FFFF or a cut-off sequence gives U+FFFD
 * and passes over the longest prefix that could still have been valid (at
 * least one byte), as the Unicode Standard recommends. At or past the end
 * it returns len and stores U+FFFD. */
size_t txt_utf8_next(const char *text, size_t len, size_t at, uint32_t *cp);

/* ---- grapheme clusters ------------------------------------------------ */

/* The end of the cluster that starts at `at`. `at` must be a boundary: 0,
 * or a value this function returned. Returns len at or past the end. It
 * reads the cluster and one code point more, so walking a whole text is
 * linear. */
size_t txt_next_grapheme(const char *text, size_t len, size_t at);

/* ---- line breaking ---------------------------------------------------- */

enum txt_break {
    TXT_BREAK_NONE, /* no break here */
    TXT_BREAK_MAY,  /* a line may end here */
    TXT_BREAK_MUST  /* a line ends here */
};

/* Fill brk[0..len] (len + 1 entries): brk[i] is what may happen between
 * byte i-1 and byte i. brk[0] is NONE and brk[len] is MUST (for an empty
 * text the one entry is MUST). Offsets inside a code point are NONE. One
 * pass: at most three units (a code point and its combining marks)
 * is read ahead. */
void txt_linebreaks(const char *text, size_t len, uint8_t *brk);

#endif
