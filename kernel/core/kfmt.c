/* printf-style formatter. Our own code; see kfmt.h. */
#include "kfmt.h"
#include <stdint.h>

/* Widths above this are clamped, so a bad format can't overflow. */
#define MAX_WIDTH 4096

struct out { kfmt_sink sink; void *ctx; int n; };

static void put(struct out *o, char c) { o->sink(o->ctx, c); o->n++; }

static void pad(struct out *o, char c, int count) {
    while (count-- > 0) put(o, c);
}

/* Digits of v in base, least significant first; returns how many. */
static int digits(char *tmp, uint64_t v, unsigned base, int upper) {
    const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int len = 0;
    do { tmp[len++] = set[v % base]; v /= base; } while (v);
    return len;
}

static void number(struct out *o, uint64_t v, int neg, unsigned base, int upper,
                   int width, int left, int zero, int min_digits) {
    char tmp[24];
    int len = digits(tmp, v, base, upper);
    int zeros = min_digits > len ? min_digits - len : 0;
    int total = len + zeros + neg;
    if (zero && !left && width > total) { zeros += width - total; total = width; }
    if (!left) pad(o, ' ', width - total);
    if (neg) put(o, '-');
    pad(o, '0', zeros);
    while (len) put(o, tmp[--len]);
    if (left) pad(o, ' ', width - total);
}

int kvfmt(kfmt_sink sink, void *ctx, const char *fmt, va_list ap) {
    struct out o = { sink, ctx, 0 };
    while (*fmt) {
        if (*fmt != '%') { put(&o, *fmt++); continue; }
        const char *start = fmt++;
        int left = 0, zero = 0, width = 0, lng = 0;
        for (;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zero = 1;
            else break;
        }
        if (*fmt == '*') {
            long w = va_arg(ap, int);
            if (w < 0) { left = 1; w = -w; }
            width = w > MAX_WIDTH ? MAX_WIDTH : (int)w;
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') {
                if (width <= MAX_WIDTH) width = width * 10 + (*fmt - '0');
                fmt++;
            }
            if (width > MAX_WIDTH) width = MAX_WIDTH;
        }
        if (*fmt == 'l') { lng = 1; fmt++; if (*fmt == 'l') fmt++; }
        else if (*fmt == 'z') { lng = 1; fmt++; }

        switch (*fmt) {
        case '%': put(&o, '%'); break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            if (!left) pad(&o, ' ', width - 1);
            put(&o, c);
            if (left) pad(&o, ' ', width - 1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = 0;
            while (s[len]) len++;
            if (!left) pad(&o, ' ', width - len);
            for (int i = 0; i < len; i++) put(&o, s[i]);
            if (left) pad(&o, ' ', width - len);
            break;
        }
        case 'd': case 'i': {
            int64_t v = lng ? va_arg(ap, long long) : va_arg(ap, int);
            uint64_t mag = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
            number(&o, mag, v < 0, 10, 0, width, left, zero, 1);
            break;
        }
        case 'u': case 'x': case 'X': {
            uint64_t v = lng ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned);
            unsigned base = *fmt == 'u' ? 10 : 16;
            number(&o, v, 0, base, *fmt == 'X', width, left, zero, 1);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            put(&o, '0'); put(&o, 'x');
            number(&o, v, 0, 16, 0, 0, 0, 0, 16);
            break;
        }
        default:
            /* Unknown or cut-off conversion: print it as written. */
            while (start < fmt) put(&o, *start++);
            if (*fmt) put(&o, *fmt);
            else return o.n;
            break;
        }
        fmt++;
    }
    return o.n;
}

struct bufctx { char *buf; size_t n, pos; };

static void buf_sink(void *ctx, char c) {
    struct bufctx *b = ctx;
    if (b->pos + 1 < b->n) b->buf[b->pos] = c;
    b->pos++;
}

int kvsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    struct bufctx b = { buf, n, 0 };
    int len = kvfmt(buf_sink, &b, fmt, ap);
    if (n) buf[b.pos < n ? b.pos : n - 1] = '\0';
    return len;
}

int ksnprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int len = kvsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return len;
}
