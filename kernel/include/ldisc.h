/* The console's line discipline (K6): typed bytes are edited into a line
 * (echoed as they come), and only finished lines reach readers. Pure state
 * with no locks or I/O, so the host tests can drive it; tty.c wraps it.
 *
 *   Enter (CR or LF)  ends the line; readers get it with '\n'
 *   Backspace / DEL   erases the last character ("\b \b")
 *   Ctrl-U            erases the whole line
 *   Ctrl-C            drops the line, echoes "^C" and a newline, and is
 *                     reported (LDISC_INTR): tty.c signals the program in front
 *   Ctrl-D            at the start of a line: end of input (a read returns
 *                     0 once); inside a line: hands the line over as is
 *   Tab, 0x20-0x7e    added to the line (if there's room) and echoed
 *   ESC sequences     ignored whole (ESC [ ... final byte, ESC O x, ESC x),
 *                     so arrow keys don't type "[A"
 *   LF right after CR ignored (a terminal that sends CR LF for Enter)
 *   anything else     ignored
 * A read returns at most one line. Finished lines wait in a buffer of
 * LDISC_BUF entries; a line that doesn't fit is dropped (bell echoed). */
#ifndef C2O_LDISC_H
#define C2O_LDISC_H
#include <stddef.h>
#include <stdint.h>

#define LDISC_LINE 256       /* longest line, with its '\n' */
#define LDISC_BUF 2048       /* finished bytes and markers waiting for readers */
#define LDISC_ECHO_MAX (3 * LDISC_LINE)   /* most echo bytes one input byte makes (Ctrl-U) */

struct ldisc {
    char line[LDISC_LINE];
    unsigned len;            /* bytes being edited */
    uint8_t esc;             /* 0, 1 after ESC, 2 inside ESC [ or ESC O */
    uint8_t after_cr;        /* the last byte was CR */
    uint16_t ring[LDISC_BUF];   /* < 0x100 bytes; LD_EOF; LD_END */
    unsigned head, tail;     /* ring[tail % LDISC_BUF] is the oldest */
};

#define LDISC_READY 1        /* something became readable (a line or an end of input) */
#define LDISC_INTR  2        /* Ctrl-C was typed */

/* Feed one typed byte. The echo goes to echo[] (*echo_len bytes). Returns
 * LDISC_READY, LDISC_INTR or 0. */
int ldisc_input(struct ldisc *ld, char c, char *echo, size_t *echo_len);
/* Take at most one line (or what's left of it) into out, at most n bytes.
 * Returns the count, 0 for an end of input (or n == 0), or -1 if nothing
 * is ready. */
long ldisc_read(struct ldisc *ld, char *out, size_t n);
/* Drop every finished line nobody has read; the one being typed stays. */
void ldisc_flush(struct ldisc *ld);
/* K11b: 1 if a read of n > 0 bytes would return at once. */
int ldisc_ready(const struct ldisc *ld);
#endif
