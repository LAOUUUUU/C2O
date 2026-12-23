/* Hand-written cases for the bidirectional algorithm. Each expected string
 * is worked out from UAX #9 in the comment above it.
 *
 * In the input, lower case is L; upper case is R (Hebrew letters); & is AL
 * (Arabic alef); # is AN (Arabic-Indic digit); ` is NSM (combining acute);
 * digits are EN; + ES, $ ET, comma CS, ~ is BN (soft hyphen), space WS,
 * tab S, newline B; the macros below are the explicit controls.
 *
 * "levels" has one digit per character after rules L1, x for a character
 * that rule X9 removes; "visual" is the characters left to right, without
 * the removed ones (no mirroring). */
#include <string.h>
#include "bidi.h"
#include "ucd_test.h"

#define LRE "\001"
#define RLE "\002"
#define LRO "\003"
#define RLO "\004"
#define PDF "\005"
#define LRI "\016"
#define RLI "\017"
#define FSI "\020"
#define PDI "\021"

#define LTR TXT_DIR_LTR
#define RTL TXT_DIR_RTL
#define AUTO TXT_DIR_AUTO

static uint32_t cp_of(char c) {
    switch (c) {
    case 1: return 0x202A; case 2: return 0x202B; case 3: return 0x202D; case 4: return 0x202E;
    case 5: return 0x202C; case 14: return 0x2066; case 15: return 0x2067; case 16: return 0x2068;
    case 17: return 0x2069; case '&': return 0x0627; case '#': return 0x0661;
    case '`': return 0x0301; case '~': return 0x00AD;
    case '<': return 0x2329; case '>': return 0x3009;
    default: return c >= 'A' && c <= 'Z' ? 0x05D0u + (uint32_t)(c - 'A') : (unsigned char)c;
    }
}

static int removed(char c) { return (c >= 1 && c <= 5) || c == '~'; }

#define MAXN 1024

struct para {
    char text[MAXN * 4];
    uint8_t levels[MAXN * 4];
    uint32_t work[TXT_BIDI_WORK_WORDS(MAXN * 4)];
    size_t len, n, off[MAXN + 1];
    int base;
};

static void resolve(struct para *p, const char *in, enum txt_dir dir) {
    p->len = 0;
    p->n = strlen(in);
    for (size_t i = 0; i < p->n; i++) {
        p->off[i] = p->len;
        p->len += t_put(p->text + p->len, cp_of(in[i]));
    }
    p->off[p->n] = p->len;
    memset(p->levels, 0xEE, sizeof p->levels);
    p->base = txt_bidi_levels(p->text, p->len, dir, p->levels, p->work);
}

/* Check the characters [from, to) of the input as one line. */
static void line(int at, const struct para *p, const char *in, size_t from, size_t to,
                 const char *levels, const char *visual) {
    struct txt_bidi_run runs[MAXN];
    size_t a = p->off[from], b = p->off[to];
    size_t n = txt_bidi_line(p->text, p->len, p->base, p->levels, a, b, NULL, 0);
    size_t m = txt_bidi_line(p->text, p->len, p->base, p->levels, a, b, runs, MAXN);
    char got_levels[MAXN + 1], got_visual[MAXN + 1];
    size_t v = 0;
    memset(got_levels, '?', to - from);
    got_levels[to - from] = 0;
    for (size_t r = 0; r < m && r < MAXN; r++) {
        size_t first = from, past;
        while (first < to && p->off[first] < runs[r].start) first++;
        for (past = first; past < to && p->off[past] < runs[r].end; past++)
            got_levels[past - from] =
                removed(in[past]) ? 'x' : (char)('0' + runs[r].level % 10);
        for (size_t k = first; k < past; k++) {
            size_t i = runs[r].level & 1 ? past - 1 - (k - first) : k;
            if (!removed(in[i])) got_visual[v++] = in[i];
        }
    }
    got_visual[v] = 0;
    check_count++;
    if (n != m || strcmp(got_levels, levels) || (visual && strcmp(got_visual, visual))) {
        check_failures++;
        fprintf(stderr, "%s:%d: got levels %s visual [%s] runs %zu/%zu, want %s [%s]\n", __FILE__,
                at, got_levels, got_visual, n, m, levels, visual ? visual : "");
    }
}

static void para(int at, const char *in, enum txt_dir dir, int base, const char *levels,
                 const char *visual) {
    static struct para p;
    resolve(&p, in, dir);
    CHECK_EQ(p.base, base);
    line(at, &p, in, 0, p.n, levels, visual);
}
#define P(...) para(__LINE__, __VA_ARGS__)

static void basics(void) {
    P("", AUTO, 0, "", "");
    P("", RTL, 1, "", "");
    /* one direction only */
    P("abc", AUTO, 0, "000", "abc");
    P("ABC", AUTO, 1, "111", "CBA");
    /* I2: L at an odd level goes up one */
    P("abc", RTL, 1, "222", "abc");
    /* I1; N1 does not join unlike sides, so both spaces take level 0 */
    P("ab CD ef", AUTO, 0, "00011000", "ab DC ef");
    /* P3 */
    P("12 A", AUTO, 1, "2211", "A 12");
    P("12", AUTO, 0, "00", "12");
}

static void weak(void) {
    /* W7 leaves EN after R; N1 counts EN as R, so the space is R */
    P("AB 12", AUTO, 1, "11122", "12 BA");
    /* W7: EN after L (here sos) is L */
    P("ab 12", LTR, 0, "00000", "ab 12");
    /* I1: EN at an even level goes up two */
    P("A 12", LTR, 0, "1122", "12 A");
    /* W2: EN after AL is AN; W3: AL is R */
    P("& 12", AUTO, 1, "1122", "12 &");
    /* W2 looks past weak types to the last strong one */
    P("& $1", LTR, 0, "1112", "1$ &");
    /* W4: one ES between EN and EN; two of them stay neutral (W6, N1) */
    P("A 1+2", AUTO, 1, "11222", "1+2 A");
    P("A 1++2", AUTO, 1, "112112", "2++1 A");
    /* W4: one CS between numbers of one type, not between EN and AN */
    P("A #,#", AUTO, 1, "11222", "#,# A");
    P("A 1,2", AUTO, 1, "11222", "1,2 A");
    P("A 1,#", AUTO, 1, "11212", "#,1 A");
    /* W4: ES does not join AN */
    P("A #+#", AUTO, 1, "11212", "#+# A");
    /* W5: a run of ET next to EN, on either side */
    P("A $$1", AUTO, 1, "11222", "$$1 A");
    P("A 1$$", AUTO, 1, "11222", "1$$ A");
    P("ab $1", LTR, 0, "00000", "ab $1");
    /* W6: ET with no number is neutral */
    P("A $ B", AUTO, 1, "11111", "B $ A");
    /* W1: NSM takes the type before it; at the start, sos */
    P("A`b", LTR, 0, "110", "`Ab");
    P("`", RTL, 1, "1", "`");
    /* W1: after PDI it is ON, so between L (sos) and R it takes level 0 */
    P(LRI PDI "`A", LTR, 0, "0001", LRI PDI "`A");
}

static void brackets(void) {
    /* N0: only the opposite direction inside, preceding context is not
     * opposite: both brackets take the embedding direction */
    P("AB(cd)", RTL, 1, "111221", ")cd(BA");
    /* N0: opposite inside and before: both take it (L, level 2). N1 alone
     * would leave the last bracket at level 1 */
    P("ab(cd)", RTL, 1, "222222", "ab(cd)");
    /* N0: the embedding direction is inside: brackets take it */
    P("a(b B)", LTR, 0, "000010", "a(b B)");
    /* N0: nothing strong inside; N1 makes all three R */
    P("A( )B", LTR, 0, "11111", "B) (A");
    /* BD16: ')' closes '(' past the unmatched '['; ']' then has no pair and
     * takes the embedding level */
    P("a(b[c)d]", RTL, 1, "22222221", "]a(b[c)d");
    /* BD16: U+2329 and U+3009 are a pair */
    P("ab<cd>", RTL, 1, "222222", "ab<cd>");
    /* N0: the NSM after a changed bracket follows it */
    P("ab(`cd)`", RTL, 1, "22222222", "ab(`cd)`");
}

static void explicit_codes(void) {
    /* X2, X7: inside RLE the level is 1, b is L there, so 2 */
    P("a" RLE "b" PDF "c", LTR, 0, "0x2x0", "abc");
    /* X4, X5: overrides change the types */
    P(LRO "AB" PDF, LTR, 0, "x22x", "AB");
    P(RLO "ab" PDF, LTR, 0, "x11x", "ba");
    /* RLI and PDI are neutrals at level 0 between R and R: level 1 */
    P("A" RLI "b" PDI "C", LTR, 0, "11211", "C" PDI "b" RLI "A");
    /* X5c: FSI takes the direction of its first strong character */
    P("a " FSI "AB" PDI, LTR, 0, "000110", "a " FSI "BA" PDI);
    P("a " FSI "bB" PDI, LTR, 0, "000230", "a " FSI "bB" PDI);
    /* X5c: the strong characters of a nested isolate do not count */
    P(FSI LRI "a" PDI "B" PDI, LTR, 0, "012110", FSI "B" PDI "a" LRI PDI);
    /* X6a: a PDI with no initiator does nothing */
    P("A" PDI "B", LTR, 0, "111", "B" PDI "A");
    /* P2 skips isolates, matched or not */
    P(RLI "A" PDI "b", AUTO, 0, "0100", RLI "A" PDI "b");
    P(RLI "a" PDI "B", AUTO, 1, "1411", "B" PDI "a" RLI);
    P(LRI "A", AUTO, 0, "03", LRI "A");
    /* X9: a removed character gets the level before it */
    {
        static struct para p;
        resolve(&p, "A~B", LTR);
        CHECK_EQ(p.levels[p.off[1]], 1);
        CHECK_EQ(p.levels[p.off[1] + 1], 1);
    }
    /* X8: the separator is outside every embedding */
    P("a" RLE "b\n", LTR, 0, "0x20", "ab\n");
}

/* Put n copies of c at the end of s. */
static void add(char *s, char c, int n) {
    size_t len = strlen(s);
    while (n--) s[len++] = c;
    s[len] = 0;
}

static void level_of_char(int at, const char *in, enum txt_dir dir, size_t i, int want) {
    static struct para p;
    resolve(&p, in, dir);
    check_count++;
    if (p.levels[p.off[i]] != want) {
        check_failures++;
        fprintf(stderr, "%s:%d: level %d, want %d\n", __FILE__, at, p.levels[p.off[i]], want);
    }
}

static void limits(void) {
    char s[MAXN];
    /* max_depth 125: RLE reaches 1, 3, ... 125; L there is 126 */
    *s = 0; add(s, 2, 200); add(s, 'a', 1);
    level_of_char(__LINE__, s, LTR, 200, 126);
    /* LRE reaches 124 (126 is too deep); R there is 125 */
    *s = 0; add(s, 1, 100); add(s, 'A', 1);
    level_of_char(__LINE__, s, LTR, 100, 125);
    /* an overflowed RLE and its PDF cancel: the next PDF leaves 124 */
    *s = 0; add(s, 1, 62); add(s, 1, 1); add(s, 5, 2); add(s, 'a', 1);
    level_of_char(__LINE__, s, LTR, strlen(s) - 1, 122);
    /* an overflowed isolate: its PDI and a PDF inside it change nothing */
    *s = 0; add(s, 1, 62); add(s, 14, 1); add(s, 5, 1); add(s, 17, 1); add(s, 'a', 1);
    level_of_char(__LINE__, s, LTR, strlen(s) - 1, 124);
    /* BD16: 63 open brackets are paired ... */
    *s = 0; add(s, 'a', 1); add(s, '(', 63); add(s, 'b', 1); add(s, ')', 63);
    level_of_char(__LINE__, s, RTL, strlen(s) - 1, 2);
    /* ... 64 give no pairs at all: N2 */
    *s = 0; add(s, 'a', 1); add(s, '(', 64); add(s, 'b', 1); add(s, ')', 64);
    level_of_char(__LINE__, s, RTL, strlen(s) - 1, 1);
    /* also for the pairs found before the overflow */
    *s = 0; add(s, 'a', 1); add(s, '(', 1); add(s, 'b', 1); add(s, ')', 1); add(s, '(', 64);
    level_of_char(__LINE__, s, RTL, 3, 1);
    /* the overflow is per isolating run sequence */
    *s = 0; add(s, 'a', 1); add(s, '(', 1); add(s, 'b', 1); add(s, ')', 1);
    add(s, 14, 1); add(s, '(', 64); add(s, 17, 1);
    level_of_char(__LINE__, s, RTL, 3, 2);
}

static void lines(void) {
    static struct para p;
    /* L1: a tab and the spaces before it, and spaces at the end of the
     * line, go back to the paragraph level */
    P("ab  \tcd ", RTL, 1, "22111221", " cd\t  ab");
    /* L1: isolate controls count as white space */
    P("A" RLI PDI " ", LTR, 0, "1000", "A" RLI PDI " ");
    /* L1 with a removed character in the white space */
    P("A " RLE, LTR, 0, "10x", "A ");
    /* L1 is per line: the space is at level 1 in the paragraph */
    const char *in = "AB CD";
    resolve(&p, in, LTR);
    CHECK_EQ(p.levels[4], 1);
    line(__LINE__, &p, in, 0, 3, "110", "BA ");
    line(__LINE__, &p, in, 3, 5, "11", "DC");
    line(__LINE__, &p, in, 0, 5, "11111", "DC BA");
    /* too little room writes nothing; `to` is cut to len */
    struct txt_bidi_run runs[2] = { { 7, 7, 7 }, { 7, 7, 7 } };
    CHECK_EQ(txt_bidi_line(p.text, p.len, p.base, p.levels, 0, p.len, runs, 0), 1);
    CHECK_EQ(runs[0].level, 7);
    CHECK_EQ(txt_bidi_line(p.text, p.len, p.base, p.levels, 0, 99999, runs, 2), 1);
    CHECK_EQ(runs[0].start, 0);
    CHECK_EQ(runs[0].end, p.len);
    CHECK_EQ(runs[1].level, 7);
    CHECK_EQ(txt_bidi_line(p.text, p.len, p.base, p.levels, 3, 3, runs, 2), 0);
    CHECK_EQ(txt_bidi_line(p.text, p.len, p.base, p.levels, 99, 3, runs, 2), 0);
    CHECK_EQ(txt_bidi_levels(p.text, TXT_BIDI_MAX_LEN + 1, LTR, p.levels, p.work), -1);
}

static void paragraphs(void) {
    static const char t[] = "a\nb\r\nc\xE2\x80\xA9" "d\r";
    size_t len = sizeof t - 1;
    CHECK_EQ(txt_bidi_paragraph(t, len, 0), 2);
    CHECK_EQ(txt_bidi_paragraph(t, len, 2), 5);
    CHECK_EQ(txt_bidi_paragraph(t, len, 5), 9);
    CHECK_EQ(txt_bidi_paragraph(t, len, 9), len);
    CHECK_EQ(txt_bidi_paragraph(t, len, len), len);
    CHECK_EQ(txt_bidi_paragraph(t, 4, 2), 4);
}

static void is_ltr(void) {
#define IS_LTR(s, d) txt_bidi_is_ltr(s, sizeof s - 1, d)
    CHECK_EQ(IS_LTR("", AUTO), 1);
    CHECK_EQ(IS_LTR("abc 123 (x)\n", LTR), 1);
    CHECK_EQ(IS_LTR("\xC3\xA9\xE4\xB8\x80", AUTO), 1);
    CHECK_EQ(IS_LTR("abc", RTL), 0);
    CHECK_EQ(IS_LTR("a\xD7\x90", LTR), 0);             /* R */
    CHECK_EQ(IS_LTR("a\xD8\xA7", LTR), 0);             /* AL */
    CHECK_EQ(IS_LTR("a\xD9\xA1", LTR), 0);             /* AN */
    CHECK_EQ(IS_LTR("\xE2\x80\xAB" "a", LTR), 0);      /* RLE */
    CHECK_EQ(IS_LTR("\xE2\x80\xAE" "a", LTR), 0);      /* RLO */
    CHECK_EQ(IS_LTR("\xE2\x81\xA7" "a", LTR), 0);      /* RLI */
    CHECK_EQ(IS_LTR("\xE2\x80\xAA" "a\xE2\x80\xAC", AUTO), 1); /* LRE */
    CHECK_EQ(IS_LTR("\xE2\x80\xAD" "1\xE2\x81\xA8" "a", AUTO), 1); /* LRO, FSI */
}

int main(void) {
    basics();
    weak();
    brackets();
    explicit_codes();
    limits();
    lines();
    paragraphs();
    is_ltr();
    CHECK_DONE("test_ucd_bidi");
}
