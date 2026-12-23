/* Unicode's conformance tests for line breaking and grapheme clusters:
 *     conform_ucd <ucd-folder>
 * Reads auxiliary/LineBreakTest.txt and auxiliary/GraphemeBreakTest.txt.
 * Every line must pass; there is no list of exceptions. */
#include <string.h>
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

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: conform_ucd <ucd-folder>\n"); return 2; }
    int bad = run(argv[1], "LineBreakTest.txt", line_breaks_ok);
    bad |= run(argv[1], "GraphemeBreakTest.txt", graphemes_ok);
    return bad;
}
