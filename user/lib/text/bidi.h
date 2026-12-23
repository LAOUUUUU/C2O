/* c2o-text: the Unicode Bidirectional Algorithm (UAX #9), Unicode 18.0.0.
 * Our own code, written from the annex. ucd.h states what holds for all of
 * c2o-text: UTF-8 with a length, no allocation, no recursion, no writable
 * state (calls on separate buffers can run on several threads).
 *
 * Use: split the text with txt_bidi_paragraph (P1); give each paragraph to
 * txt_bidi_levels (P2 to I2) once; after breaking it into lines, give each
 * line to txt_bidi_line (L1 and L2). Offsets are bytes in the paragraph.
 *
 * Not done here: L3 (placing of combining marks) and L4 (mirroring). The
 * drawer calls txt_mirror (ucd.h) on each character of a run whose level is
 * odd.
 *
 * Memory, per byte of paragraph: 1 for the levels and 6 of work space that
 * is free again after txt_bidi_levels; per run of a line, one struct
 * txt_bidi_run. Time is linear in the text: see bidi.c. */
#ifndef C2O_TEXT_BIDI_H
#define C2O_TEXT_BIDI_H
#include "ucd.h"

/* The paragraph direction asked for. AUTO is rules P2 and P3: the first
 * strong character outside isolates decides; with none it is LTR. */
enum txt_dir { TXT_DIR_LTR, TXT_DIR_RTL, TXT_DIR_AUTO };

/* The longest paragraph, in bytes. */
#define TXT_BIDI_MAX_LEN ((size_t)1 << 28)
/* The number of uint32_t of work space for a paragraph of len bytes. */
#define TXT_BIDI_WORK_WORDS(len) (((size_t)(len) * 6 + 3) / 4)

/* The end of the paragraph that starts at `at`: just past its paragraph
 * separator (CR LF counts as one), or len. */
size_t txt_bidi_paragraph(const char *text, size_t len, size_t at);

/* 1 if the paragraph certainly needs no reordering: the direction is not
 * RTL, so its level is 0, every level the full algorithm would give is
 * even, and each line is one left-to-right sequence with nothing to mirror.
 * No work space is needed. 0 means: run the full algorithm (which may still
 * find nothing to reorder). */
int txt_bidi_is_ltr(const char *text, size_t len, enum txt_dir dir);

/* Resolve one paragraph. levels[0..len) gets the level of each byte (all
 * bytes of a character alike) as it is after rule I2; rule L1 is applied by
 * txt_bidi_line. A character that rule X9 removes (embedding and override
 * controls, PDF, BN) gets the level of the character before it. work has
 * TXT_BIDI_WORK_WORDS(len) words; levels has len bytes. Returns the
 * paragraph level (0 or 1), or -1 if len is above TXT_BIDI_MAX_LEN. Text
 * with a paragraph separator before its end is safe but not to UAX #9. */
int txt_bidi_levels(const char *text, size_t len, enum txt_dir dir,
                    uint8_t *levels, uint32_t *work);

struct txt_bidi_run {
    uint32_t start, end; /* bytes [start, end) of the paragraph */
    uint8_t level;       /* odd: draw the characters from end to start */
};

/* The visual runs, left to right, of the line [from, to) of a paragraph
 * that txt_bidi_levels resolved (base is what it returned; from and to are
 * character boundaries; to is cut to len). Returns the number of runs. They
 * are written only if that is at most `room`, so a first call with room 0
 * (and runs NULL) says how much is needed; it is never more than to - from.
 * levels is not changed. */
size_t txt_bidi_line(const char *text, size_t len, int base, const uint8_t *levels,
                     size_t from, size_t to, struct txt_bidi_run *runs, size_t room);

#endif
