/* libSystem v0 (Mac track M2): <ctype.h> for the C locale.
 *
 * Knowledge: the C standard (character classes of the "C" locale); the
 * public macOS SDK headers (_ctype.h, runetype.h) for the layout of
 * _RuneLocale and the _CTYPE_* mask values; and behaviour observed by
 * running programs on macOS (bytes 128..255 and every value outside
 * 0..255, EOF included, are in no class and map to themselves; the table
 * has no screen-width bits for ASCII; the digit value sits in the low 8
 * bits). Our own code.
 *
 * Plain English: Mac programs inline isalpha() and friends. For values
 * below 128 the inline code reads _DefaultRuneLocale.__runetype[c]
 * directly, so that table must exist with the exact layout. For anything
 * else it calls __maskrune(). We build the three 256-entry tables at
 * compile time from the class rules below, so there is no start-up code
 * and no pasted data. */
#include "ls.h"

/* ---- the class rules (ASCII only) ---- */

#define C_A 0x00000100u
#define C_C 0x00000200u
#define C_D 0x00000400u
#define C_G 0x00000800u
#define C_L 0x00001000u
#define C_P 0x00002000u
#define C_S 0x00004000u
#define C_U 0x00008000u
#define C_X 0x00010000u
#define C_B 0x00020000u
#define C_R 0x00040000u
#define C_I 0x00080000u
#define C_T 0x00100000u
#define C_Q 0x00200000u

#define IS_UPPER(c) ((c) >= 'A' && (c) <= 'Z')
#define IS_LOWER(c) ((c) >= 'a' && (c) <= 'z')
#define IS_DIGIT(c) ((c) >= '0' && (c) <= '9')
#define IS_ALPHA(c) (IS_UPPER(c) || IS_LOWER(c))
#define IS_ALNUM(c) (IS_ALPHA(c) || IS_DIGIT(c))
#define IS_HEX(c) (IS_DIGIT(c) || ((c) >= 'A' && (c) <= 'F') || ((c) >= 'a' && (c) <= 'f'))
#define IS_GRAPH(c) ((c) >= 33 && (c) <= 126)
#define IS_PRINT(c) ((c) >= 32 && (c) <= 126)
#define IS_SPACE(c) (((c) >= 9 && (c) <= 13) || (c) == 32)
#define IS_CNTRL(c) ((c) < 32 || (c) == 127)

/* The value of a digit or hex letter, else 0. */
#define DIGIT_VAL(c) (IS_DIGIT(c) ? (c) - '0' : \
                      ((c) >= 'A' && (c) <= 'F') ? (c) - 'A' + 10 : \
                      ((c) >= 'a' && (c) <= 'f') ? (c) - 'a' + 10 : 0)

#define RUNETYPE(c) ((uint32_t)( \
    (IS_ALPHA(c) ? C_A : 0) | (IS_CNTRL(c) ? C_C : 0) | (IS_DIGIT(c) ? C_D : 0) | \
    (IS_GRAPH(c) ? C_G : 0) | (IS_LOWER(c) ? C_L : 0) | \
    ((IS_GRAPH(c) && !IS_ALNUM(c)) ? C_P : 0) | (IS_SPACE(c) ? C_S : 0) | \
    (IS_UPPER(c) ? C_U : 0) | (IS_HEX(c) ? C_X : 0) | \
    (((c) == 9 || (c) == 32) ? C_B : 0) | (IS_PRINT(c) ? C_R : 0) | \
    (uint32_t)DIGIT_VAL(c)))
#define MAPLOWER(c) ((int32_t)(IS_UPPER(c) ? (c) + 32 : (c)))
#define MAPUPPER(c) ((int32_t)(IS_LOWER(c) ? (c) - 32 : (c)))

/* 256 comma-separated entries f(0)..f(255). */
#define ROW(f, b) f(b), f(b + 1), f(b + 2), f(b + 3), f(b + 4), f(b + 5), f(b + 6), f(b + 7), \
                  f(b + 8), f(b + 9), f(b + 10), f(b + 11), f(b + 12), f(b + 13), f(b + 14), f(b + 15)
#define ALL256(f) ROW(f, 0), ROW(f, 16), ROW(f, 32), ROW(f, 48), ROW(f, 64), ROW(f, 80), ROW(f, 96), \
                  ROW(f, 112), ROW(f, 128), ROW(f, 144), ROW(f, 160), ROW(f, 176), ROW(f, 192), \
                  ROW(f, 208), ROW(f, 224), ROW(f, 240)

/* ---- _DefaultRuneLocale: the layout the SDK's inline code reads ---- */

typedef struct { int nranges; void *ranges; } ls_rune_range;

typedef struct {
    char magic[8];                        /* 0 */
    char encoding[32];                    /* 8 */
    void *sgetrune, *sputrune;            /* 40, 48: unused */
    int32_t invalid_rune;                 /* 56 */
    uint32_t runetype[256];               /* 60 */
    int32_t maplower[256];                /* 1084 */
    int32_t mapupper[256];                /* 2108 */
    ls_rune_range runetype_ext, maplower_ext, mapupper_ext;   /* 3136: empty */
    void *variable;
    int variable_len;
    int ncharclasses;
    void *charclasses;
} ls_rune_locale;

_Static_assert(sizeof(ls_rune_locale) == 3208, "_RuneLocale is 3208 bytes");
_Static_assert(offsetof(ls_rune_locale, runetype) == 60 && offsetof(ls_rune_locale, maplower) == 1084 &&
               offsetof(ls_rune_locale, mapupper) == 2108, "tables where the SDK's inline code reads them");

LS_API const ls_rune_locale LS(_DefaultRuneLocale) = {
    .magic = { 'R', 'u', 'n', 'e', 'M', 'a', 'g', 'A' },
    .encoding = "NONE",
    .invalid_rune = 0xfffd,
    .runetype = { ALL256(RUNETYPE) },
    .maplower = { ALL256(MAPLOWER) },
    .mapupper = { ALL256(MAPUPPER) },
};

/* ---- lookups ---- */

static uint32_t bits(int c) { return (c >= 0 && c < 256) ? LS(_DefaultRuneLocale).runetype[c] : 0; }

LS_API int LS(__maskrune)(int c, unsigned long f) { return (int)(bits(c) & (uint32_t)f); }

/* The SDK's __istype and __isctype, for programs that call them as functions. */
LS_API int LS(__istype)(int c, unsigned long f) { return !!LS(__maskrune)(c, f); }
LS_API int LS(__isctype)(int c, unsigned long f) { return !!(bits(c) & (uint32_t)f); }

/* Observed on macOS: always 0 in the C locale, for every input. */
LS_API unsigned long LS(___runetype)(int c) { (void)c; return 0; }

LS_API int LS(__toupper)(int c) { return (c >= 0 && c < 256) ? LS(_DefaultRuneLocale).mapupper[c] : c; }
LS_API int LS(__tolower)(int c) { return (c >= 0 && c < 256) ? LS(_DefaultRuneLocale).maplower[c] : c; }
LS_API int LS(___toupper)(int c) { return LS(__toupper)(c); }
LS_API int LS(___tolower)(int c) { return LS(__tolower)(c); }

/* ---- the plain functions ---- */

LS_API int LS(isalnum)(int c) { return !!(bits(c) & (C_A | C_D)); }
LS_API int LS(isalpha)(int c) { return !!(bits(c) & C_A); }
LS_API int LS(isblank)(int c) { return !!(bits(c) & C_B); }
LS_API int LS(iscntrl)(int c) { return !!(bits(c) & C_C); }
LS_API int LS(isdigit)(int c) { return !!(bits(c) & C_D); }
LS_API int LS(isgraph)(int c) { return !!(bits(c) & C_G); }
LS_API int LS(islower)(int c) { return !!(bits(c) & C_L); }
LS_API int LS(isprint)(int c) { return !!(bits(c) & C_R); }
LS_API int LS(ispunct)(int c) { return !!(bits(c) & C_P); }
LS_API int LS(isspace)(int c) { return !!(bits(c) & C_S); }
LS_API int LS(isupper)(int c) { return !!(bits(c) & C_U); }
LS_API int LS(isxdigit)(int c) { return !!(bits(c) & C_X); }
LS_API int LS(isascii)(int c) { return (c & ~0x7f) == 0; }
LS_API int LS(toupper)(int c) { return LS(__toupper)(c); }
LS_API int LS(tolower)(int c) { return LS(__tolower)(c); }
LS_API int LS(digittoint)(int c) { return (int)(bits(c) & 0xff); }

/* BSD extras the SDK declares next to them. */
LS_API int LS(isnumber)(int c) { return !!(bits(c) & C_D); }
LS_API int LS(ishexnumber)(int c) { return !!(bits(c) & C_X); }
LS_API int LS(isideogram)(int c) { return !!(bits(c) & C_I); }
LS_API int LS(isphonogram)(int c) { return !!(bits(c) & C_Q); }
LS_API int LS(isspecial)(int c) { return !!(bits(c) & C_T); }
LS_API int LS(isrune)(int c) { return !!(bits(c) & 0xFFFFFF00u); }
