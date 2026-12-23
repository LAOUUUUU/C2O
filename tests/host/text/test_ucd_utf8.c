/* txt_utf8_next: strict UTF-8 decoding. */
#include <string.h>
#include "ucd_test.h"

/* Decode all of s; compare with the wanted code points. */
static void expect(int line, const char *s, size_t len, const uint32_t *want, size_t n) {
    char *copy = malloc(len ? len : 1); /* exact size: ASan sees overreads */
    memcpy(copy, s, len);
    size_t at = 0, i = 0;
    while (at < len) {
        uint32_t cp = 0;
        size_t next = txt_utf8_next(copy, len, at, &cp);
        if (next <= at || next > len) { fprintf(stderr, "line %d: no progress at %zu\n", line, at); check_failures++; break; }
        if (i >= n || cp != want[i]) {
            fprintf(stderr, "line %d: item %zu is U+%04X\n", line, i, (unsigned)cp);
            check_failures++; break;
        }
        i++; at = next;
    }
    check_count++;
    if (at >= len && i != n) { fprintf(stderr, "line %d: %zu items, want %zu\n", line, i, n); check_failures++; }
    free(copy);
}

#define EXPECT(s, ...) do { const uint32_t w_[] = { __VA_ARGS__ }; \
    expect(__LINE__, s, sizeof(s) - 1, w_, sizeof w_ / sizeof *w_); } while (0)
#define F 0xFFFD

int main(void) {
    EXPECT("A\x7f", 'A', 0x7F);
    EXPECT("\x00", 0);
    EXPECT("\xC2\x80\xDF\xBF", 0x80, 0x7FF);
    EXPECT("\xE0\xA0\x80\xEF\xBF\xBF", 0x800, 0xFFFF);
    EXPECT("\xED\x9F\xBF\xEE\x80\x80", 0xD7FF, 0xE000);
    EXPECT("\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", 0x10000, 0x10FFFF);
    /* stray continuation and bytes that never appear */
    EXPECT("\x80\xBF" "a", F, F, 'a');
    EXPECT("\xFE\xFF\xF8\x80", F, F, F, F);
    /* overlong */
    EXPECT("\xC0\xAF", F, F);
    EXPECT("\xC1\xBF", F, F);
    EXPECT("\xE0\x80\xAF", F, F, F);
    EXPECT("\xE0\x9F\xBF", F, F, F);
    EXPECT("\xF0\x80\x80\xAF", F, F, F, F);
    EXPECT("\xF0\x8F\xBF\xBF", F, F, F, F);
    /* surrogates and too large */
    EXPECT("\xED\xA0\x80", F, F, F);
    EXPECT("\xED\xBF\xBF" "x", F, F, F, 'x');
    EXPECT("\xF4\x90\x80\x80", F, F, F, F);
    EXPECT("\xF5\x80\x80\x80", F, F, F, F);
    /* cut off: one U+FFFD for the valid prefix */
    EXPECT("\xC2", F);
    EXPECT("\xE2\x82", F);
    EXPECT("\xF0\x9F\x98", F);
    EXPECT("\xE2\x82" "A", F, 'A');
    EXPECT("\xF0\x9F\x98\xC2\xA9", F, 0xA9);
    EXPECT("\xC2\x41", F, 'A');

    uint32_t cp = 0;
    CHECK_EQ(txt_utf8_next("ab", 2, 2, &cp), 2);
    CHECK_EQ(cp, F);
    CHECK_EQ(txt_utf8_next("ab", 2, 9, &cp), 2);
    CHECK_EQ(txt_utf8_next("", 0, 0, &cp), 0);
    CHECK_DONE("test_ucd_utf8");
}
