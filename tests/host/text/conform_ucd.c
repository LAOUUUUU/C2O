/* Unicode's conformance tests for line breaking, grapheme clusters and the
 * bidirectional algorithm:
 *     conform_ucd <ucd-folder>
 * Reads auxiliary/LineBreakTest.txt, auxiliary/GraphemeBreakTest.txt,
 * BidiTest.txt and BidiCharacterTest.txt. Every line must pass; there is no list of exceptions. */
#include <string.h>
#include "bidi.h"
#include "ucd_test.h"

#define MAXCP 256

/* A line is "× 0023 ÷ 0308 ÷  # comment": a mark, then code point and mark
 * pairs. Returns the number of code points, 0 for a comment line. */
static int parse(char *line, uint32_t cp[MAXCP], int brk[MAXCP + 1]) {
    int n = 0, marks = 0;
    char *hash = strchr(line, '#');
    if (hash)
        *hash = 0;
    for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n")) {
        int br = !strcmp(t, "\xC3\xB7"), no = !strcmp(t, "\xC3\x97");
        if (br || no) {
            if (marks != n) return -1;
            brk[marks++] = br;
        } else {
            char *end;
            unsigned long v = strtoul(t, &end, 16);
            if (*end || n >= MAXCP || marks != n + 1 || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
                return -1;
            cp[n++] = (uint32_t)v;
        }
    }
    if (!n && !marks) return 0;
    return marks == n + 1 ? n : -1;
}

static int line_breaks_ok(const char *text, size_t len, const size_t *off, int n, const int *want) {
    uint8_t *got = malloc(len + 1);
    txt_linebreaks(text, len, got);
    int ok = 1;
    for (size_t i = 0, k = 0; i <= len; i++) {
        if (k <= (size_t)n && off[k] == i) {
            if ((got[i] != TXT_BREAK_NONE) != want[k]) ok = 0;
            k++;
        } else if (got[i] != TXT_BREAK_NONE) {
            ok = 0;
        }
    }
    free(got);
    return ok;
}

static int graphemes_ok(const char *text, size_t len, const size_t *off, int n, const int *want) {
    size_t at = 0;
    int k = 0;
    if (!want[0]) return 0; /* GB1 */
    while (at < len) {
        size_t next = txt_next_grapheme(text, len, at);
        if (next <= at || next > len) return 0;
        for (k++; k < n && off[k] < next; k++)
            if (want[k]) return 0;
        if (k > n || off[k] != next || !want[k]) return 0;
        at = next;
    }
    return k == n;
}

typedef int (*check_fn)(const char *, size_t, const size_t *, int, const int *);

static int run(const char *dir, const char *name, check_fn fn) {
    char path[1024], line[65536];
    snprintf(path, sizeof path, "%s/auxiliary/%s", dir, name);
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "conform_ucd: cannot open %s\n", path); return 1; }
    int total = 0, passed = 0, number = 0;
    while (fgets(line, sizeof line, f)) {
        uint32_t cp[MAXCP];
        int want[MAXCP + 1];
        number++;
        if (!strchr(line, '\n') && !feof(f)) {
            fprintf(stderr, "%s:%d: line too long\n", name, number);
            total++;
            break;
        }
        int n = parse(line, cp, want);
        if (n == 0) continue;
        total++;
        if (n < 0) { fprintf(stderr, "%s:%d: cannot read the line\n", name, number); continue; }
        char text[MAXCP * 4];
        size_t off[MAXCP + 1], len = 0;
        for (int i = 0; i < n; i++) { off[i] = len; len += t_put(text + len, cp[i]); }
        off[n] = len;
        char *copy = malloc(len); /* exact size: ASan sees overreads */
        memcpy(copy, text, len);
        if (fn(copy, len, off, n, want))
            passed++;
        else if (total - passed <= 20)
            fprintf(stderr, "%s:%d: failed\n", name, number);
        free(copy);
    }
    fclose(f);
    printf("%s: %d of %d lines passed\n", name, passed, total);
    return total == 0 || passed != total;
}

/* ---- UAX #9 ----------------------------------------------------------- */

struct order { int n, at[MAXCP]; };

/* Resolve one paragraph of n code points as a single line. want_level[i] is
 * -1 for a character that rule X9 removes; visual lists the others left to
 * right. want_base is -1 where the file does not give it. */
static int bidi_ok(const uint32_t *cp, int n, enum txt_dir dir, int want_base,
                   const int *want_level, const struct order *visual) {
    char buf[MAXCP * 4];
    size_t off[MAXCP + 1], len = 0;
    for (int i = 0; i < n; i++) { off[i] = len; len += t_put(buf + len, cp[i]); }
    off[n] = len;
    /* exact sizes: ASan sees anything past an array */
    char *text = malloc(len ? len : 1);
    uint8_t *levels = malloc(len ? len : 1);
    uint32_t *work = malloc(TXT_BIDI_WORK_WORDS(len) * sizeof *work + !len);
    memcpy(text, buf, len);
    int base = txt_bidi_levels(text, len, dir, levels, work);
    int ok = base >= 0 && (want_base < 0 || base == want_base);
    ok &= txt_bidi_paragraph(text, len, 0) == len;
    size_t runs_n = txt_bidi_line(text, len, base, levels, 0, len, NULL, 0);
    struct txt_bidi_run *runs = malloc(runs_n * sizeof *runs + !runs_n);
    ok &= txt_bidi_line(text, len, base, levels, 0, len, runs, runs_n) == runs_n;
    int ltr = txt_bidi_is_ltr(text, len, dir);
    int v = 0;
    size_t covered = 0;
    for (size_t r = 0; r < runs_n && ok; r++) {
        int first = 0, past;
        while (first < n && off[first] < runs[r].start) first++;
        for (past = first; past < n && off[past] < runs[r].end; past++) {}
        covered += runs[r].end - runs[r].start;
        if (ltr && ((runs[r].level & 1) || base)) ok = 0;
        for (int k = first; k < past; k++) {
            int i = runs[r].level & 1 ? past - 1 - (k - first) : k;
            if (want_level[k] >= 0 && runs[r].level != want_level[k]) ok = 0;
            if (want_level[i] >= 0 && (v >= visual->n || visual->at[v++] != i)) ok = 0;
        }
    }
    ok &= covered == len && v == visual->n;
    free(text); free(levels); free(work); free(runs);
    return ok;
}

/* Numbers, or x for -1. Returns how many, -1 if it cannot be read. */
static int numbers(char *field, int *out, int base) {
    int n = 0;
    for (char *t = strtok(field, " \t\r\n"); t; t = strtok(NULL, " \t\r\n")) {
        char *end;
        if (n >= MAXCP) return -1;
        if (!strcmp(t, "x")) { out[n++] = -1; continue; }
        out[n++] = (int)strtoul(t, &end, base);
        if (*end) return -1;
    }
    return n;
}

/* One character of every class BidiTest.txt names; none is a bracket. */
static const struct { const char *name; uint32_t cp; } classes[] = {
    { "L", 'a' }, { "R", 0x05D0 }, { "AL", 0x0627 }, { "EN", '0' }, { "ES", '+' },
    { "ET", '$' }, { "AN", 0x0660 }, { "CS", ',' }, { "NSM", 0x0300 }, { "BN", 0x00AD },
    { "B", 0x2029 }, { "S", '\t' }, { "WS", ' ' }, { "ON", '!' }, { "LRE", 0x202A },
    { "LRO", 0x202D }, { "RLE", 0x202B }, { "RLO", 0x202E }, { "PDF", 0x202C },
    { "LRI", 0x2066 }, { "RLI", 0x2067 }, { "FSI", 0x2068 }, { "PDI", 0x2069 },
};

static FILE *open_file(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "r");
    if (!f) fprintf(stderr, "conform_ucd: cannot open %s\n", path);
    return f;
}

static int bidi_test(const char *dir) {
    const char *name = "BidiTest.txt";
    FILE *f = open_file(dir, name);
    if (!f) return 1;
    char line[65536];
    int level[MAXCP], nlevel = 0, number = 0, total = 0, passed = 0, cases = 0, ok_cases = 0;
    struct order visual = { 0, { 0 } };
    while (fgets(line, sizeof line, f)) {
        number++;
        if (*line == '#' || *line == '\n') continue;
        if (*line == '@') {
            if (!strncmp(line, "@Levels:", 8)) nlevel = numbers(line + 8, level, 10);
            else if (!strncmp(line, "@Reorder:", 9)) visual.n = numbers(line + 9, visual.at, 10);
            continue;
        }
        total++;
        char *semi = strchr(line, ';');
        uint32_t cp[MAXCP];
        int n = 0, bad = !semi;
        unsigned set = semi ? (unsigned)strtoul(semi + 1, NULL, 16) : 0;
        if (semi) *semi = 0;
        for (char *t = strtok(line, " \t"); t && !bad; t = strtok(NULL, " \t")) {
            size_t i = 0;
            while (i < sizeof classes / sizeof *classes && strcmp(t, classes[i].name)) i++;
            if (i == sizeof classes / sizeof *classes || n >= MAXCP) bad = 1;
            else cp[n++] = classes[i].cp;
        }
        if (bad || n != nlevel || visual.n < 0 || !set || (set & ~7u)) {
            fprintf(stderr, "%s:%d: cannot read the line\n", name, number);
            continue;
        }
        static const enum txt_dir dirs[3] = { TXT_DIR_AUTO, TXT_DIR_LTR, TXT_DIR_RTL };
        int ok = 1;
        for (int d = 0; d < 3; d++) {
            if (!(set & (1u << d))) continue;
            cases++;
            int want_base = d == 1 ? 0 : d == 2 ? 1 : -1;
            if (bidi_ok(cp, n, dirs[d], want_base, level, &visual)) ok_cases++;
            else ok = 0;
        }
        if (ok) passed++;
        else if (total - passed <= 20) fprintf(stderr, "%s:%d: failed\n", name, number);
    }
    fclose(f);
    printf("%s: %d of %d lines passed (%d of %d cases)\n", name, passed, total, ok_cases, cases);
    return total == 0 || passed != total;
}

static int bidi_character_test(const char *dir) {
    const char *name = "BidiCharacterTest.txt";
    FILE *f = open_file(dir, name);
    if (!f) return 1;
    char line[65536];
    int number = 0, total = 0, passed = 0;
    while (fgets(line, sizeof line, f)) {
        number++;
        if (*line == '#' || *line == '\n') continue;
        total++;
        char *field[5];
        int nfield = 0;
        for (char *at = line; at && nfield < 5; nfield++) {
            field[nfield] = at;
            at = strchr(at, ';');
            if (at) *at++ = 0;
        }
        int cps[MAXCP], level[MAXCP], n = -1;
        struct order visual;
        uint32_t cp[MAXCP];
        if (nfield == 5) n = numbers(field[0], cps, 16);
        int d = nfield == 5 ? atoi(field[1]) : -1;
        int base = nfield == 5 ? atoi(field[2]) : -1;
        if (n <= 0 || d < 0 || d > 2 || numbers(field[3], level, 10) != n ||
            (visual.n = numbers(field[4], visual.at, 10)) < 0) {
            fprintf(stderr, "%s:%d: cannot read the line\n", name, number);
            continue;
        }
        for (int i = 0; i < n; i++) cp[i] = (uint32_t)cps[i];
        static const enum txt_dir dirs[3] = { TXT_DIR_LTR, TXT_DIR_RTL, TXT_DIR_AUTO };
        if (bidi_ok(cp, n, dirs[d], base, level, &visual)) passed++;
        else if (total - passed <= 20) fprintf(stderr, "%s:%d: failed\n", name, number);
    }
    fclose(f);
    printf("%s: %d of %d lines passed\n", name, passed, total);
    return total == 0 || passed != total;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: conform_ucd <ucd-folder>\n"); return 2; }
    int bad = run(argv[1], "LineBreakTest.txt", line_breaks_ok);
    bad |= run(argv[1], "GraphemeBreakTest.txt", graphemes_ok);
    bad |= bidi_test(argv[1]);
    bad |= bidi_character_test(argv[1]);
    return bad;
}
