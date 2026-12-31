/* Host tests of c2o-cmd's output: lines, cleaned text, numbers, columns,
 * JSON. Our own code. */
#include "cmd_test.h"

#define SHOWS(s, want) do { t_clear(); cmd_text(&t_out, s); CHECK_STR(t_text(), want); \
    CHECK(cmd_width(s) == shown(want)); } while (0)

static size_t shown(const char *s) {           /* characters, not bytes */
    size_t n = 0;
    for (; *s; s++) n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

static void lines(void) {
    t_clear();
    cmd_put(&t_out, "one ");
    cmd_num(&t_out, 1);
    cmd_put(&t_out, "\ntwo");
    CHECK(writes == 0);                         /* nobody asked to see it yet */
    cmd_to(&t_out, 2);                          /* what was meant for fd 1 stays there */
    CHECK(writes == 1);
    cmd_put(&t_out, "to 2\n");
    cmd_to(&t_out, 1);
    CHECK_STR(got[1], "one 1\ntwo");
    CHECK_STR(got[2], "to 2\n");
    t_clear();
    CHECK(writes == 0);                         /* nothing there: no write */
    /* More than fits: whole lines go out, and nothing is lost. */
    static char all[1 << 15];
    size_t n = 0;
    for (int i = 0; i < 900; i++) n += (size_t)snprintf(all + n, sizeof all - n, "line %d %.*s\n", i, i % 23, "abcdefghijklmnopqrstuvw");
    cmd_put(&t_out, all);
    CHECK(writes > 10 && writes < 40 && half_lines == 0);
    CHECK_STR(t_text(), all);
    CHECK(half_lines == 0);
    t_clear();                                  /* a line longer than the buffer goes out in parts */
    memset(all, 'x', 5000);
    all[5000] = 0;
    cmd_put(&t_out, all);
    CHECK_STR(t_text(), all);
}

static void clean(void) {
    SHOWS("", "");
    SHOWS("plain ~", "plain ~");
    SHOWS("\x1b[31mred\x07", "\\x1b[31mred\\x07");
    SHOWS("a\nb\tc\rd\x7f", "a\\x0ab\\x09c\\x0dd\\x7f");
    SHOWS("Gr\xc3\xbc\xc3\x9f" "e \xe2\x82\xac \xf0\x9f\x98\x80", "Gr\xc3\xbc\xc3\x9f" "e \xe2\x82\xac \xf0\x9f\x98\x80");
    SHOWS("\xc2\x9b" "31m\xc2\x80\xc2\xa0", "\\u{9b}31m\\u{80}\xc2\xa0");       /* C1: a CSI in one character */
    SHOWS("\x9b" "31m", "\\x9b" "31m");
    SHOWS("a\xe2\x80\xae" "b", "a\\u{202e}b");
    SHOWS("\xe2\x80\x8a\xe2\x80\x8b\xe2\x80\x8f\xe2\x80\x90", "\xe2\x80\x8a\\u{200b}\\u{200f}\xe2\x80\x90");
    SHOWS("\xe2\x80\xa7\xe2\x80\xa8\xe2\x80\xaf", "\xe2\x80\xa7\\u{2028}\xe2\x80\xaf");
    SHOWS("\xe2\x81\x9f\xe2\x81\xa0\xe2\x81\xa6\xe2\x81\xaf\xe2\x81\xb0", "\xe2\x81\x9f\\u{2060}\\u{2066}\\u{206f}\xe2\x81\xb0");
    SHOWS("\xd8\x9b\xd8\x9c\xd8\x9d", "\xd8\x9b\\u{61c}\xd8\x9d");
    SHOWS("\xef\xbb\xbf\xef\xbb\xbe", "\\u{feff}\xef\xbb\xbe");
    /* soft hyphen, letters that are only blank, notes between lines, tags */
    SHOWS("a\xc2\xad" "b\xc2\xae", "a\\u{ad}b\xc2\xae");
    SHOWS("\xe1\x85\x9e\xe1\x85\x9f\xe1\x85\xa0", "\xe1\x85\x9e\\u{115f}\xe1\x85\xa0");
    SHOWS("\xe1\xa0\x8d\xe1\xa0\x8e\xe1\xa0\x8f", "\xe1\xa0\x8d\\u{180e}\xe1\xa0\x8f");
    SHOWS("\xe3\x85\xa3\xe3\x85\xa4\xe3\x85\xa5", "\xe3\x85\xa3\\u{3164}\xe3\x85\xa5");
    SHOWS("\xef\xbf\xb8\xef\xbf\xb9\xef\xbf\xba\xef\xbf\xbb\xef\xbf\xbc", "\xef\xbf\xb8\\u{fff9}\\u{fffa}\\u{fffb}\xef\xbf\xbc");
    SHOWS("\xf3\x9f\xbf\xbf\xf3\xa0\x80\x80\xf3\xa0\x81\xbf\xf3\xa0\x82\x80",
          "\xf3\x9f\xbf\xbf\\u{e0000}\\u{e007f}\xf3\xa0\x82\x80");
    /* not UTF-8: too long a form, half of a pair, past the end, cut */
    SHOWS("\xc0\x80\xc1\xbf", "\\xc0\\x80\\xc1\\xbf");
    SHOWS("\xe0\x9f\xbf\xe0\xa0\x80", "\\xe0\\x9f\\xbf\xe0\xa0\x80");
    SHOWS("\xed\x9f\xbf\xed\xa0\x80", "\xed\x9f\xbf\\xed\\xa0\\x80");
    SHOWS("\xf0\x8f\xbf\xbf\xf4\x8f\xbf\xbf\xf4\x90\x80\x80\xf5",
          "\\xf0\\x8f\\xbf\\xbf\xf4\x8f\xbf\xbf\\xf4\\x90\\x80\\x80\\xf5");
    SHOWS("\xf5\x80\x80\x80", "\\xf5\\x80\\x80\\x80");
    SHOWS("ab\xe2\x82", "ab\\xe2\\x82");
    SHOWS("\xe2\x82g", "\\xe2\\x82g");
    SHOWS("\xe2\x1b[m", "\\xe2\\x1b[m");
    SHOWS("C:\\x1b", "C:\\x1b");
}

/* A stream gives the same in whatever pieces it comes. */
static void stream(void) {
    static const char in[] = "GET\r\n\ttab \x1b]0;x\x07 \xe2\x82\xac \xe2\x80\xae \xf0\x9f\x98\x80 \r\r\n lone\r x \xe2\x82\n\xc2";
    static const char want[] = "GET\n\ttab \\x1b]0;x\\x07 \xe2\x82\xac \\u{202e} \xf0\x9f\x98\x80 \\x0d\n lone\\x0d x \\xe2\\x82\n\\xc2";
    for (size_t step = 1; step <= sizeof in - 1; step++) {
        struct cmd_clean c = { { 0 }, 0 };
        t_clear();
        for (size_t at = 0; at < sizeof in - 1; at += step)
            cmd_clean_more(&c, &t_out, in + at, step < sizeof in - 1 - at ? step : sizeof in - 1 - at);
        cmd_clean_end(&c, &t_out);
        CHECK(c.n == 0);
        CHECK_STR(t_text(), want);
    }
    struct cmd_clean c = { { 0 }, 0 };
    t_clear();
    cmd_clean_more(&c, &t_out, "x\0y\r", 4);
    cmd_clean_end(&c, &t_out);
    CHECK_STR(t_text(), "x\\x00y\\x0d");
}

static void numbers(void) {
    char b[CMD_NUM];
    CHECK_STR(cmd_dec(b, 0), "0");
    CHECK_STR(cmd_dec(b, 1000), "1000");
    CHECK_STR(cmd_dec(b, ~0ull), "18446744073709551615");
    static const struct { uint64_t v; const char *s; } t[] = {
        { 0, "0 B" }, { 999, "999 B" }, { 1000, "1.0 kB" }, { 1049, "1.0 kB" }, { 1050, "1.1 kB" }, { 1249, "1.2 kB" },
        { 9949, "9.9 kB" }, { 9950, "10 kB" }, { 10499, "10 kB" }, { 10500, "11 kB" }, { 999499, "999 kB" },
        { 999500, "1.0 MB" }, { 16777216, "17 MB" }, { 1200000000, "1.2 GB" }, { 999999999999ull, "1.0 TB" },
        { 5000000000000000ull, "5.0 PB" }, { 999500000000000000ull, "1.0 EB" }, { ~0ull, "18 EB" },
        { 9949999999999999999ull, "9.9 EB" }, { 9950000000000000000ull, "10 EB" },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) CHECK_STR(cmd_size(b, t[i].v), t[i].s);
    uint64_t v = 7;
    CHECK(cmd_number("0", 5, &v) == 0 && v == 0);
    CHECK(cmd_number("65535", 65535, &v) == 0 && v == 65535);
    CHECK(cmd_number("007", 65535, &v) == 0 && v == 7);
    CHECK(cmd_number("18446744073709551615", ~0ull, &v) == 0 && v == ~0ull);
    v = 7;
    static const char *const bad[] = { "", "-1", "+1", " 1", "1 ", "0x10", "65536", "18446744073709551616",
                                       "99999999999999999999999999999" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(cmd_number(bad[i], i < 7 ? 65535 : ~0ull, &v) == -1);
    CHECK(v == 7);
}

static void columns(void) {
    struct cmd_col c[4] = { { "Name", 0, 0 }, { "Size", 1, 0 }, { "Used", 1, 0 }, { "", 0, 0 } };
    static const char *const r1[4] = { "a", "1.2 GB", "0 B", "read-only" }, *const r2[4] = { "na\xc3\xafve\x1b", "7 B", "7 B", "" };
    cmd_row(0, c, 4, r1);
    cmd_row(0, c, 4, r2);
    t_clear();
    cmd_heads(&t_out, c, 4);
    cmd_row(&t_out, c, 4, r1);
    cmd_row(&t_out, c, 4, r2);
    CHECK_STR(t_text(), "Name         Size  Used\n"
                        "a          1.2 GB   0 B  read-only\n"
                        "na\xc3\xafve\\x1b     7 B   7 B\n");
    struct cmd_col e[2] = { { "Name", 0, 0 }, { "Size", 1, 0 } };      /* no rows: the heads alone */
    t_clear();
    cmd_heads(&t_out, e, 2);
    CHECK_STR(t_text(), "Name  Size\n");
}

static void json(void) {
    struct cmd_json j;
    t_clear();
    cmd_json_start(&j, &t_out, "c2o.test/1");
    cmd_json_end(&j);
    CHECK_STR(t_text(), "{\"schema\":\"c2o.test/1\"}\n");
    t_clear();
    cmd_json_start(&j, &t_out, "c2o.test/1");
    cmd_json_list(&j, "empty");
    cmd_json_close(&j);
    cmd_json_list(&j, "rows");
    for (int i = 0; i < 2; i++) {
        cmd_json_object(&j, 0);
        cmd_json_num(&j, "n", i ? ~0ull : 0);
        cmd_json_bool(&j, "yes", i);
        cmd_json_close(&j);
    }
    cmd_json_str(&j, 0, "last");
    cmd_json_close(&j);
    cmd_json_null(&j, "none");
    cmd_json_object(&j, "open");
    cmd_json_str(&j, "s", "x");
    cmd_json_end(&j);                           /* closes both */
    CHECK_STR(t_text(), "{\"schema\":\"c2o.test/1\",\"empty\":[],\"rows\":[{\"n\":0,\"yes\":false},"
                        "{\"n\":18446744073709551615,\"yes\":true},\"last\"],\"none\":null,\"open\":{\"s\":\"x\"}}\n");
    CHECK(t_json_line(t_text()));
    t_clear();
    cmd_json_text(&t_out, "q\" b\\ n\n t\t e\x1b d\x7f \xc3\xa9 \xc2\x9b \xe2\x80\xae \xf0\x9f\x98\x80 bad\xff \xe2\x82");
    CHECK_STR(t_text(), "q\\\" b\\\\ n\\n t\\t e\\u001b d\\u007f \xc3\xa9 \\u009b \\u202e \xf0\x9f\x98\x80 bad\\ufffd \\ufffd\\ufffd");
    t_clear();                                  /* past U+FFFF: two halves */
    cmd_json_text(&t_out, "\xc2\xad \xf3\xa0\x80\x80 \xf3\xa0\x81\x81 \xf3\xa0\x82\x80");
    CHECK_STR(t_text(), "\\u00ad \\udb40\\udc00 \\udb40\\udc41 \xf3\xa0\x82\x80");
    /* As deep as it goes, and no further: nothing breaks. */
    t_clear();
    cmd_json_start(&j, &t_out, "deep");
    for (int i = 1; i < CMD_JSON_DEPTH; i++) cmd_json_object(&j, "k");
    cmd_json_end(&j);
    CHECK(t_json_line(t_text()));
}

int main(void) {
    lines();
    clean();
    stream();
    numbers();
    columns();
    json();
    CHECK_DONE("cmd text");
}
