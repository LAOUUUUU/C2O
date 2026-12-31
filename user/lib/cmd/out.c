/* Output for c2o-cmd: lines, text from outside made harmless, numbers,
 * columns. UTF-8 from RFC 3629. Our own code. */
#include "internal.h"

/* Once an answer has a gap, nothing more of it is written: a reader would
 * take what is left for the whole. */
static void send(struct cmd_out *o, size_t n) {
    if (!n || (o->fd == 1 && o->failed)) return;
    if (o->io->write(o->fd, o->buf, n) && o->fd == 1) o->failed = 1;
}
void cmd_flush(struct cmd_out *o) {
    send(o, o->used);
    o->used = 0;
}

void cmd_to(struct cmd_out *o, int fd) {
    if (o->fd != fd) cmd_flush(o);
    o->fd = fd;
}

/* The buffer is full: out goes everything up to the last line's end, or all
 * of it when there is none. */
static void make_room(struct cmd_out *o) {
    size_t n = o->used, left = 0;
    while (n && o->buf[n - 1] != '\n') n--;
    if (!n) n = o->used;
    send(o, n);
    for (; n < o->used; n++) o->buf[left++] = o->buf[n];
    o->used = left;
}
void cmd_put_n(struct cmd_out *o, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (o->used == sizeof o->buf) make_room(o);
        o->buf[o->used++] = s[i];
    }
}
void cmd_put(struct cmd_out *o, const char *s) { cmd_put_n(o, s, c_len(s)); }

/* ---- text from outside ---- */

int cmd_utf8(const uint8_t *p, size_t n, uint32_t *cp) {
    uint32_t c = p[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    int len = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (!len) return -1;
    uint32_t v = c & (0x7fu >> len);
    for (int i = 1; i < len; i++) {
        if ((size_t)i == n) return 0;
        uint32_t lo = 0x80, hi = 0xbf;            /* the second byte rules out long forms, surrogates, past the end */
        if (i == 1) {
            if (c == 0xe0) lo = 0xa0;
            if (c == 0xed) hi = 0x9f;
            if (c == 0xf0) lo = 0x90;
            if (c == 0xf4) hi = 0x8f;
        }
        if (p[i] < lo || p[i] > hi) return -1;
        v = v << 6 | (p[i] & 0x3f);
    }
    *cp = v;
    return len;
}

int cmd_hidden(uint32_t c) {
    return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x61c || (c >= 0x200b && c <= 0x200f) ||
           (c >= 0x2028 && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0xfeff ||
           c == 0xad || c == 0x115f || c == 0x180e || c == 0x3164 || (c >= 0xfff9 && c <= 0xfffb) ||
           (c >= 0xe0000 && c <= 0xe007f);
}

static const char hex[] = "0123456789abcdef";

/* \x1b for a byte, \u{202e} for a character past ASCII: its length. */
static size_t mark(char out[12], uint32_t v, int byte) {
    size_t n = 0;
    out[n++] = '\\';
    out[n++] = byte ? 'x' : 'u';
    if (!byte) out[n++] = '{';
    int at = byte ? 4 : 16;
    while (!byte && at && !(v >> at)) at -= 4;
    for (; at >= 0; at -= 4) out[n++] = hex[v >> at & 15];
    if (!byte) out[n++] = '}';
    return n;
}

/* Shows p[0..n) and says how many bytes it took: all, or all but the
 * beginning of a character that more bytes could finish. o = 0: only adds
 * the columns up. */
static size_t show(struct cmd_out *o, const uint8_t *p, size_t n, int lines, size_t *width) {
    size_t i = 0;
    while (i < n) {
        uint32_t c;
        char m[12];
        int len = cmd_utf8(p + i, n - i, &c);
        if (!len) break;
        if (lines && len == 1) {
            if (c == '\r') {
                if (i + 1 == n) break;
                if (p[i + 1] == '\n') {          /* the line's end follows: that is enough */
                    i++;
                    continue;
                }
            }
            if (c == '\n' || c == '\t') {
                cmd_put_n(o, (const char *)p + i++, 1);
                continue;
            }
        }
        if (len < 0 || cmd_hidden(c)) {
            size_t k = mark(m, len < 0 ? p[i] : c, len < 0 || c < 0x80);
            if (o) cmd_put_n(o, m, k);
            *width += k;
        } else {
            if (o) cmd_put_n(o, (const char *)p + i, (size_t)len);
            ++*width;
        }
        i += len < 0 ? 1 : (size_t)len;
    }
    return i;
}

/* What is left once nothing more comes: bytes on their own. */
static size_t rest(struct cmd_out *o, const uint8_t *p, size_t n) {
    char m[12];
    for (size_t i = 0; i < n; i++) {
        size_t k = mark(m, p[i], 1);
        if (o) cmd_put_n(o, m, k);
    }
    return 4 * n;
}

static size_t text(struct cmd_out *o, const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    size_t n = c_len(s), width = 0, did = show(o, p, n, 0, &width);
    return width + rest(o, p + did, n - did);
}
void cmd_text(struct cmd_out *o, const char *s) { text(o, s); }
size_t cmd_width(const char *s) { return text(0, s); }

void cmd_clean_more(struct cmd_clean *c, struct cmd_out *o, const void *b, size_t n) {
    const uint8_t *p = b;
    size_t width = 0;
    /* What was kept, with one byte more at a time until it is decided. */
    while (c->n && n) {
        c->held[c->n++] = *p++;
        n--;
        size_t did = show(o, c->held, c->n, 1, &width);
        c->n = (uint8_t)(c->n - did);
        for (size_t i = 0; i < c->n; i++) c->held[i] = c->held[did + i];
    }
    if (!n) return;
    size_t did = show(o, p, n, 1, &width);
    for (; did < n; did++) c->held[c->n++] = p[did];        /* at most 3 bytes */
}
void cmd_clean_end(struct cmd_clean *c, struct cmd_out *o) {
    rest(o, c->held, c->n);
    c->n = 0;
}

/* ---- numbers ---- */

char *cmd_dec(char out[CMD_NUM], uint64_t v) {
    char t[CMD_NUM];
    int n = 0, i = 0;
    do t[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) out[i++] = t[--n];
    out[i] = 0;
    return out;
}
void cmd_num(struct cmd_out *o, uint64_t v) {
    char b[CMD_NUM];
    cmd_put(o, cmd_dec(b, v));
}

char *cmd_size(char out[CMD_NUM], uint64_t v) {
    static const char unit[] = "kMGTPE";
    uint64_t div = 1000, tenth, whole;
    if (v < div) {
        size_t n = c_len(cmd_dec(out, v));
        out[n++] = ' ', out[n++] = 'B', out[n] = 0;
        return out;
    }
    int u = 0;
    while (u < 5 && v / div >= 1000) div *= 1000, u++;
    whole = v / div + (v % div >= div / 2);
    if (whole >= 1000 && u < 5) div *= 1000, u++, whole = 1;      /* 999.6 kB is 1.0 MB */
    tenth = v / (div / 10) + (v % (div / 10) >= div / 20);
    size_t n;
    if (tenth < 100) {
        cmd_dec(out, tenth / 10);
        n = 1;
        out[n++] = '.', out[n++] = (char)('0' + tenth % 10);
    } else {
        n = c_len(cmd_dec(out, whole));
    }
    out[n++] = ' ', out[n++] = unit[u], out[n++] = 'B', out[n] = 0;
    return out;
}

int cmd_number(const char *s, uint64_t max, uint64_t *out) {
    uint64_t v = 0;
    if (!*s) return -1;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        uint64_t d = (uint64_t)(*s - '0');
        if (v > (max - d) / 10 || d > max) return -1;
        v = v * 10 + d;
    }
    *out = v;
    return 0;
}

/* ---- columns ---- */

void cmd_row(struct cmd_out *o, struct cmd_col *col, int n, const char *const *cell) {
    int last = -1;                                /* nothing behind the last cell that says something */
    for (int i = 0; i < n; i++) {
        size_t w = cmd_width(cell[i]), h = cmd_width(col[i].head);
        if (h > col[i].width) col[i].width = h;
        if (w > col[i].width) col[i].width = w;
        if (w) last = i;
    }
    if (!o) return;
    for (int i = 0; i <= last; i++) {
        size_t w = cmd_width(cell[i]), blank = col[i].width - w;
        if (i) cmd_put(o, "  ");
        for (size_t k = 0; col[i].right && k < blank; k++) cmd_put(o, " ");
        cmd_text(o, cell[i]);
        for (size_t k = 0; !col[i].right && i < last && k < blank; k++) cmd_put(o, " ");
    }
    cmd_put(o, "\n");
}

void cmd_heads(struct cmd_out *o, struct cmd_col *col, int n) {
    const char *cell[16];
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) cell[i] = col[i].head;
    cmd_row(o, col, n, cell);
}
