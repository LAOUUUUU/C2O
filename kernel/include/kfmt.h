/* printf-style formatting for the kernel. Our own code, written from the C
 * standard's description of the conversions it supports:
 * %c %s %d %i %u %x %X %p %%, flags '-' and '0', width (number or *),
 * lengths l, ll, z. %p prints 0x and 16 hex digits. */
#ifndef C2O_KFMT_H
#define C2O_KFMT_H
#include <stdarg.h>
#include <stddef.h>

typedef void (*kfmt_sink)(void *ctx, char c);

/* Format into sink; returns the number of characters produced. */
int kvfmt(kfmt_sink sink, void *ctx, const char *fmt, va_list ap);

/* Like snprintf: always terminates when n > 0, returns the full length. */
int ksnprintf(char *buf, size_t n, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
int kvsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
#endif
