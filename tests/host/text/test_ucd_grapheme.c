/* Grapheme clusters and the property tables, by hand (no Unicode files). */
#include <string.h>
#include "ucd_test.h"

/* The boundaries after 0, as code point counts, written "1 3 4". */
static const char *clusters(const uint32_t *cp, size_t n) {
    static char out[256];
    char text[256];
    size_t off[64], len = 0;
    for (size_t i = 0; i < n; i++) { off[i] = len; len += t_put(text + len, cp[i]); }
    off[n] = len;
    char *copy = malloc(len ? len : 1);
    memcpy(copy, text, len);
    size_t o = 0, at = 0;
    out[0] = 0;
    while (at < len) {
        size_t next = txt_next_grapheme(copy, len, at), i = 0;
        if (next <= at || next > len) { free(copy); return "no progress"; }
        while (i < n && off[i] < next) i++;
        if (off[i] != next) { free(copy); return "inside a code point"; }
        o += (size_t)snprintf(out + o, sizeof out - o, o ? " %zu" : "%zu", i);
        at = next;
    }
    free(copy);
    return out;
}

#define G(want, ...) do { const uint32_t c_[] = { __VA_ARGS__ }; \
    CHECK_STR(clusters(c_, sizeof c_ / sizeof *c_), want); } while (0)

int main(void) {
    G("1 2", 'a', 'b');
    G("2", '\r', '\n');                      /* GB3 */
    G("1 2", '\n', '\r');
    G("1 2", '\r', 0x301);                   /* GB4 */
    G("1 2", 'a', '\n');                     /* GB5 */
    G("1 2", 0x01, 0x301);
    G("1 2", 0x600, '\n');                   /* GB5 before GB9b */
    G("2", 0x1100, 0x1161);                  /* GB6: L V */
    G("2", 0x1100, 0x1100);
    G("2", 0x1100, 0xAC00);                  /* L LV */
    G("2", 0x1100, 0xAC01);                  /* L LVT */
    G("1 2", 0x1100, 0x11A8);                /* L T breaks */
    G("2", 0xAC00, 0x1161);                  /* GB7: LV V */
    G("2", 0x1161, 0x11A8);                  /* V T */
    G("1 2", 0x1161, 0x1100);
    G("2", 0xAC01, 0x11A8);                  /* GB8: LVT T */
    G("2", 0x11A8, 0x11A8);
    G("1 2", 0xAC01, 0x1161);
    G("2", 'e', 0x301);                      /* GB9 */
    G("2", 'e', 0x200D);
    G("2", 0x915, 0x903);                    /* GB9a */
    G("2", 0x600, '1');                      /* GB9b */
    G("3", 0x915, 0x94D, 0x937);             /* GB9c */
    G("5", 0x915, 0x94D, 0x200D, 0x93C, 0x937);
    G("2", 0x94D, 0x937);                    /* no consonant needed before */
    G("2 3", 0x915, 0x94D, 'a');
    G("2 3", 0x915, 0x93C, 0x937);           /* no linker */
    G("3 4", 0x915, 0x94D, 0x903, 0x937);    /* a SpacingMark ends it */
    G("3", 0x1F468, 0x200D, 0x1F469);        /* GB11 */
    G("5", 0x1F468, 0x1F3FD, 0x200D, 0x2764, 0xFE0F);
    G("2 3", 0x1F468, 0x301, 0x1F469);       /* no ZWJ */
    G("2 3", 'a', 0x200D, 0x1F469);          /* no pictograph before */
    G("3 4", 0x1F468, 0x200D, 0x200D, 0x1F469);
    G("4 5", 0x1F468, 0x200D, 0x301, 0x200D, 0x1F469);
    G("2 4", 0x1F1E8, 0x1F1E6, 0x1F1EB, 0x1F1F7); /* GB12 */
    G("2 3", 0x1F1E8, 0x1F1E6, 0x1F1EB);
    G("1 3 5 6", 'a', 0x1F1E8, 0x1F1E6, 0x1F1EB, 0x1F1F7, 'b'); /* GB13 */
    G("3 4", 0x1F1E8, 0x301, 0x200D, 0x1F1E6);    /* marks end the pairing */

    G("3 4", 0x1F468, 0x200D, 0x301, 0x1F469);    /* GB11: ZWJ must be last */

    CHECK_EQ(txt_next_grapheme("", 0, 0), 0);
    CHECK_EQ(txt_next_grapheme("a", 1, 1), 1);
    CHECK_EQ(txt_next_grapheme("a", 1, 7), 1);
    /* bad bytes are U+FFFD, each its own cluster */
    CHECK_EQ(txt_next_grapheme("\xff\xff", 2, 0), 1);
    CHECK_EQ(txt_next_grapheme("\xf0\x9f\x98", 3, 0), 3);
    CHECK_EQ(txt_next_grapheme("\xff\xcc\x81", 3, 0), 3);

    /* ---- properties ---- */
    CHECK_EQ(txt_p_lb(txt_ucd_props('a')), TXT_LB_AL);
    CHECK_EQ(txt_p_lb(txt_ucd_props(' ')), TXT_LB_SP);
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x4E00)), TXT_LB_ID);
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x3041)), TXT_LB_NS);  /* CJ */
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x0E01)), TXT_LB_AL);  /* SA, Lo */
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x0E31)), TXT_LB_CM);  /* SA, Mn */
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x00A7)), TXT_LB_AL);  /* AI */
    CHECK_EQ(txt_p_lb(txt_ucd_props(0xE000)), TXT_LB_AL);  /* XX */
    CHECK_EQ(txt_p_lb(txt_ucd_props(0x3FFFD)), TXT_LB_ID); /* unassigned plane 3 */
    CHECK_EQ(txt_p_bidi(txt_ucd_props('a')), TXT_BIDI_L);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x5D0)), TXT_BIDI_R);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x627)), TXT_BIDI_AL);
    CHECK_EQ(txt_p_bidi(txt_ucd_props('1')), TXT_BIDI_EN);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x661)), TXT_BIDI_AN);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x301)), TXT_BIDI_NSM);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x2067)), TXT_BIDI_RLI);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x202C)), TXT_BIDI_PDF);
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x05FF)), TXT_BIDI_R);  /* unassigned Hebrew */
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x20CF)), TXT_BIDI_ET); /* unassigned currency */
    CHECK_EQ(txt_p_bidi(txt_ucd_props(0x10FFFF)), TXT_BIDI_BN);
    CHECK_EQ(txt_ucd_props(0x110000), txt_ucd_props(0xFFFD));
    CHECK_EQ(txt_ucd_props(0xFFFFFFFFu), txt_ucd_props(0xFFFD));
    CHECK((txt_ucd_props('(') & TXT_P_MIRRORED) != 0);
    CHECK((txt_ucd_props('a') & TXT_P_MIRRORED) == 0);
    CHECK((txt_ucd_props(0x4E00) & TXT_P_EAST_ASIAN) != 0);

    CHECK_EQ(txt_mirror('('), ')');
    CHECK_EQ(txt_mirror(')'), '(');
    CHECK_EQ(txt_mirror('<'), '>');
    CHECK_EQ(txt_mirror(0x2264), 0x2265);
    CHECK_EQ(txt_mirror('a'), 'a');
    CHECK_EQ(txt_mirror(0), 0);
    CHECK_EQ(txt_mirror(0x10FFFF), 0x10FFFF);
    CHECK_EQ(txt_mirror(0x10028), 0x10028); /* not cut to 16 bits */
    CHECK_EQ(txt_mirror(0x221D), 0x1DB10); /* new in 18.0: above U+FFFF */
    CHECK_EQ(txt_mirror(0x1DB10), 0x221D);
    enum txt_bracket_type t;
    CHECK_EQ(txt_bracket('[', &t), ']'); CHECK_EQ(t, TXT_BRACKET_OPEN);
    CHECK_EQ(txt_bracket('}', &t), '{'); CHECK_EQ(t, TXT_BRACKET_CLOSE);
    CHECK_EQ(txt_bracket(0x3009, &t), 0x3008); CHECK_EQ(t, TXT_BRACKET_CLOSE);
    CHECK_EQ(txt_bracket('<', &t), '<'); CHECK_EQ(t, TXT_BRACKET_NONE);
    CHECK_EQ(txt_bracket(0x10028, &t), 0x10028); CHECK_EQ(t, TXT_BRACKET_NONE);
    CHECK_DONE("test_ucd_grapheme");
}
