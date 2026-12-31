/* What c2o-cmd's host tests share: an output that keeps what each fd got,
 * and checks how it was written. Our own code. */
#ifndef CMD_TEST_H
#define CMD_TEST_H
#include "check.h"
#include <stdlib.h>
#include "internal.h"

static char got[3][1 << 16];
static size_t got_n[3];
static int writes, half_lines;                 /* writes that didn't end a line (the buffer was full, or a flush) */
static const char *typed = "";                 /* what fd 0 gives, a few bytes at a time */
static int person;                             /* is fd 0 a terminal? */

static int full;                               /* fd 1 takes nothing */
static int t_write(int fd, const void *b, size_t n) {
    CHECK(fd == 1 || fd == 2);
    if (fd == 1 && full) return -1;
    CHECK(n > 0 && got_n[fd] + n < sizeof got[fd]);
    if (fd < 1 || fd > 2 || got_n[fd] + n >= sizeof got[fd]) return -1;
    memcpy(got[fd] + got_n[fd], b, n);
    got_n[fd] += n;
    got[fd][got_n[fd]] = 0;
    writes++;
    half_lines += ((const char *)b)[n - 1] != '\n';
    return 0;
}
static long t_read(int fd, void *b, size_t n) {
    CHECK(fd == 0);
    size_t l = strlen(typed);
    if (l > 3) l = 3;
    if (l > n) l = n;
    memcpy(b, typed, l);
    typed += l;
    return (long)l;
}
static int t_terminal(int fd) { return fd == 0 && person; }
static const struct cmd_io t_io = { t_write, t_read, t_terminal };
static struct cmd_out t_out = { .io = &t_io, .fd = 1 };

static void t_clear(void) {
    cmd_flush(&t_out);
    got_n[1] = got_n[2] = 0;
    got[1][0] = got[2][0] = 0;
    writes = half_lines = 0;
}
/* What fd 1 got since t_clear. */
__attribute__((unused)) static const char *t_text(void) { cmd_flush(&t_out); return got[1]; }

/* Whatever a terminal could obey, checked apart from the library's own
 * decoder: 1 if s is plain. lines: line ends and tabs are allowed. */
__attribute__((unused)) static int t_plain(const char *s, size_t n, int lines) {
    const unsigned char *p = (const unsigned char *)s, *e = p + n;
    while (p < e) {
        unsigned c = *p;
        if (c < 0x20 || c == 0x7f) {
            if (!lines || (c != '\n' && c != '\t')) return 0;
            p++;
            continue;
        }
        if (c < 0x80) { p++; continue; }
        int l = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
        if (!l || e - p < l) return 0;
        unsigned v = l == 2 ? c & 31 : l == 3 ? c & 15 : c & 7;
        for (int i = 1; i < l; i++) {
            if ((p[i] & 0xc0) != 0x80) return 0;
            v = v << 6 | (p[i] & 63);
        }
        if ((l == 3 && v < 0x800) || (l == 4 && (v < 0x10000 || v > 0x10ffff)) || (v >= 0xd800 && v < 0xe000)) return 0;
        if (v < 0xa0 || v == 0x61c || (v >= 0x200b && v <= 0x200f) || (v >= 0x2028 && v <= 0x202e) ||
            (v >= 0x2060 && v <= 0x206f) || v == 0xfeff || v == 0xad || v == 0x115f || v == 0x180e || v == 0x3164 ||
            (v >= 0xfff9 && v <= 0xfffb) || (v >= 0xe0000 && v <= 0xe007f)) return 0;
        p += l;
    }
    return 1;
}

/* A small reader of one JSON value, for the checks: past it, or 0. */
__attribute__((unused)) static const char *t_json(const char *s, int depth) {
    if (depth > 20) return 0;
    if (*s == '{' || *s == '[') {
        char end = *s == '{' ? '}' : ']';
        s++;
        if (*s == end) return s + 1;
        for (;;) {
            if (end == '}') {
                if (*s != '"' || !(s = t_json(s, depth + 1)) || *s++ != ':') return 0;
            }
            if (!(s = t_json(s, depth + 1))) return 0;
            if (*s == end) return s + 1;
            if (*s++ != ',') return 0;
        }
    }
    if (*s == '"') {
        for (s++; *s != '"'; s++) {
            if ((unsigned char)*s < 0x20) return 0;
            if (*s != '\\') continue;
            s++;
            if (*s == 'u') {
                for (int i = 1; i <= 4; i++) if (!strchr("0123456789abcdefABCDEF", s[i]) || !s[i]) return 0;
                s += 4;
            } else if (!*s || !strchr("\"\\/bfnrt", *s)) return 0;
        }
        return s + 1;
    }
    static const char *const word[] = { "true", "false", "null" };
    for (int i = 0; i < 3; i++) if (!strncmp(s, word[i], strlen(word[i]))) return s + strlen(word[i]);
    if (*s < '0' || *s > '9') return 0;
    if (*s == '0' && s[1] >= '0' && s[1] <= '9') return 0;
    while (*s >= '0' && *s <= '9') s++;
    return s;
}
__attribute__((unused)) static int t_json_line(const char *s) { return (s = t_json(s, 0)) && !strcmp(s, "\n"); }
#endif
