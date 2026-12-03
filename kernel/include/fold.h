/* Name folding for case-insensitive file systems (K10, decision 024).
 *
 * The rule, fixed once: a name is WTF-8 (UTF-8 plus lone surrogates as
 * 3-byte sequences; a surrogate pair must be the 4-byte form; no
 * overlongs; nothing above U+10FFFF). Every code point below U+10000
 * (one UTF-16 unit, lone surrogates included) maps through a frozen table:
 * the Unicode 17.0 simple uppercase mapping where it stays in the BMP.
 * Code points above the BMP never fold. No normalisation. Two names are
 * the same on a folding file system when their folded forms are equal. */
#ifndef C2O_FOLD_H
#define C2O_FOLD_H
#include <stddef.h>
#include <stdint.h>

#define FOLD_UNICODE_MAJOR 17
#define FOLD_UNICODE_MINOR 0
/* Bytes a folded name of n bytes can need (a 2-byte letter may fold to a
 * 3-byte one). */
#define FOLD_OUT_MAX(n) ((n) + (n) / 2 + 1)

/* 0 if s[0..n) is WTF-8, else C2O_EILSEQ. */
int wtf8_check(const char *s, size_t n);
/* One UTF-16 unit (or a code point: above U+FFFF it is returned as is). */
uint32_t fold_unit(uint32_t c);
/* Fold s[0..n) into out[cap]: the folded length, C2O_EILSEQ, or
 * C2O_ENAMETOOLONG when it doesn't fit (out is then unspecified). */
int fold_name(const char *s, size_t n, char *out, size_t cap);
/* 1 if a and b fold to the same name, 0 if not, C2O_EILSEQ if either
 * isn't WTF-8. Allocates nothing. */
int fold_equal(const char *a, size_t an, const char *b, size_t bn);

/* The table, for tests. */
size_t fold_table_size(void);
void fold_table_entry(size_t i, uint32_t *from, uint32_t *to);
#endif
