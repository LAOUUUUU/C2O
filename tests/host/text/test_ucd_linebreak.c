/* Line breaking by hand (no Unicode files). */
#include <string.h>
#include "ucd_test.h"

/* The code points with a mark between each two: "|" may, "!" must, "." none.
 * Spelled as the marks only, one per boundary after the start. */
static const char *breaks(const uint32_t *cp, size_t n) {
    static char out[128];
    char text[256];
    size_t off[64], len = 0;
    for (size_t i = 0; i < n; i++) { off[i] = len; len += t_put(text + len, cp[i]); }
    off[n] = len;
    char *copy = malloc(len ? len : 1);
    uint8_t *brk = malloc(len + 1);
    memcpy(copy, text, len);
    memset(brk, 0xAA, len + 1);
    txt_linebreaks(copy, len, brk);
    const char *bad = NULL;
    if (brk[0] != (len ? TXT_BREAK_NONE : TXT_BREAK_MUST)) bad = "bad start";
    for (size_t i = 0, k = 0; i <= len; i++) {
        if (k <= n && off[k] == i) {
            if (k > 0) out[k - 1] = brk[i] == TXT_BREAK_MUST ? '!' : brk[i] == TXT_BREAK_MAY ? '|' :
                                    brk[i] == TXT_BREAK_NONE ? '.' : '?';
            k++;
        } else if (brk[i] != TXT_BREAK_NONE) {
            bad = "break inside a code point";
        }
    }
    out[n] = 0;
    free(copy);
    free(brk);
    return bad ? bad : out;
}

#define L(want, ...) do { const uint32_t c_[] = { __VA_ARGS__ }; \
    CHECK_STR(breaks(c_, sizeof c_ / sizeof *c_), want); } while (0)

#define IDEO 0x4E00
#define CMK 0x308   /* a combining mark, class CM */
#define ZWJ 0x200D

int main(void) {
    L("..|.!", 'a', 'b', ' ', 'c', 'd');
    L("!!", 0x2028, 'a');                        /* LB4 */
    L(".!!", '\r', '\n', 'a');                   /* LB5 */
    L("!!!", '\r', '\r', 'a');
    L("!!", '\n', 'a');
    L("!!", 0x85, 'a');
    L(".!", 'a', '\n');                          /* LB6 */
    L("..!", 'a', ' ', 0x200B);                  /* LB7 */
    L(".|!", 0x200B, ' ', ')');                  /* LB8 */
    L("|!", 0x200B, '!');
    L("|.!", ' ', ZWJ, IDEO);                    /* LB18, LB8a */
    L(".!", ZWJ, IDEO);
    L("..!", IDEO, ZWJ, IDEO);
    L(".|!", IDEO, CMK, IDEO);                   /* LB9 */
    L("|.|!", ' ', CMK, CMK, IDEO);              /* LB10 */
    L("..!", 'a', 0x2060, IDEO);                 /* LB11 */
    L("..!", ' ', 0x2060, 'a');
    L("..!", IDEO, 0xA0, IDEO);                  /* LB12, LB12a */
    L(".|.!", IDEO, ' ', 0xA0, 'a');
    L(".|!", IDEO, '-', 0xA0);
    L("..!", IDEO, ' ', ')') ;                   /* LB13 */
    L(".!", IDEO, '!');
    L("...!", '(', ' ', ' ', IDEO);              /* LB14 */
    L("..!", 0xAB, ' ', IDEO);                   /* LB15a */
    L(".|..!", 'a', ' ', 0xAB, ' ', 'b');
    L("..|!", IDEO, 0xAB, ' ', IDEO);             /* not after an ideograph */
    L("..!", IDEO, ' ', 0xBB);                   /* LB15b */
    L(".|.!", IDEO, ' ', 0xBB, IDEO);            /* LB19: Pf before ideograph */
    L(".|.!", 'a', ' ', '.', '5');               /* LB15c */
    L("...!", 'a', ' ', '.', 'b');               /* LB15d */
    L("..!", ')', ' ', 0x3005);                  /* LB16 */
    L("..!", 0x2014, ' ', 0x2014);               /* LB17 */
    L(".|!", 'a', ' ', 'b');                     /* LB18 */
    L("..!", 'a', '"', 'b');                     /* LB19 */
    L("|.!", IDEO, 0xAB, IDEO);                  /* LB19a */
    L(".|!", IDEO, 0xBB, IDEO);
    L("..!", IDEO, '"', IDEO);
    L("||!", IDEO, 0xFFFC, IDEO);                /* LB20 */
    L("|..!", ' ', '-', 'a', 'b');               /* LB20a */
    L(".|!", 'a', '-', 'b');                     /* LB21 */
    L("|.!", 'a', 0xB4, 'b');
    L("..!", 0x5D0, '-', 'a');                   /* LB21a */
    L(".|!", 0x5D0, '-', 0x5D0);
    L("..!", '/', 0x5D0, 'a');                   /* LB21b */
    L(".!", IDEO, 0x2026);                       /* LB22 */
    L("..!", 'a', '1', 'b');                     /* LB23 */
    L("..!", '$', IDEO, '%');                    /* LB23a */
    L("..!", '$', 'a', '%');                     /* LB24 */
    L("....!", '1', ',', '5', ')', '%');         /* LB25 */
    L("....!", '$', '(', '1', '2', ')');
    L("....!", '$', '(', '.', '5', ')');
    L("|.!", '$', '(', 'a');
    L(".!", '-', '1');
    L("..!", 0x1100, 0x1161, 0x11A8);            /* LB26 */
    L("|.!", 0x11A8, 0x1100, 0x1161);
    L("..!", '$', 0xAC00, '%');                  /* LB27 */
    L(".!", 'a', 'b');                           /* LB28 */
    L(".|!", 0x11003, 0x11005, 'a');             /* LB28a: AP AK */
    L("..!", 0x1B05, 0x1B44, 0x1B05);            /* AK VI AK */
    L("..!", 0x25CC, 0x1B44, 0x25CC);
    L(".!", 0x1B05, 0x1BF2);                     /* AK VF */
    L("..!", 0x1B05, 0x1B05, 0x1BF2);
    L("|!", 0x1B05, 0x1B05);
    L("..!", '.', 'a', 'b');                     /* LB29 */
    L("...!", 'a', '(', 's', ')');               /* LB30 */
    L(".!", ')', 'a');
    L("|.!", 'a', 0x300C, IDEO);
    L(".|!", '(', '}', 'a');
    L(".|.!", 0x1F1E8, 0x1F1E6, 0x1F1EB, 0x1F1F7); /* LB30a */
    L(".|!", 0x1F1E8, 0x1F1E6, 0x1F1EB);
    L("..|.!", 0x1F1E8, CMK, 0x1F1E6, 0x1F1EB, 0x1F1F7);
    L(".!", 0x261D, 0x1F3FB);                    /* LB30b */
    L(".!", 0x1F02C, 0x1F3FB);                   /* unassigned pictograph */
    L("|!", 0x2600, 0x1F3FB);
    L("||!", IDEO, IDEO, IDEO);                  /* LB31 */

    /* cases the mutation check showed were missing */
    L("|..!", ' ', 0x3099, 0xAB, IDEO);          /* LB10: a lone wide mark is narrow */
    L("...!", 0xA0, 0xAB, ' ', IDEO);            /* LB15a after glue */
    L("..!", 0xA0, '-', 'a');                    /* LB20a after glue */
    L("|.!", 0xFFFC, '-', 'a');                  /* LB20a after CB */
    L("|..!", '$', '(', '.', 'a');               /* LB25: PR x OP IS needs NU */
    L(".|!", '1', '}', '2');                     /* LB25: nothing keeps CL NU */

    CHECK_STR(breaks((const uint32_t[]){0}, 0), "");
    uint8_t b[5];
    txt_linebreaks("\xff\x80" "ab", 4, b);       /* bad bytes are U+FFFD (AL) */
    CHECK_EQ(b[0] | b[1] | b[2] | b[3], 0);
    CHECK_EQ(b[4], TXT_BREAK_MUST);
    CHECK_DONE("test_ucd_linebreak");
}
