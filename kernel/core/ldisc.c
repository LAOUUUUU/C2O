/* The console's line discipline (ldisc.h). Our own code; the key
 * bindings follow the terminal conventions of POSIX's "General Terminal
 * Interface" (canonical mode: ERASE, KILL, INTR, EOF) and ECMA-48 for the
 * shape of escape sequences; the behaviour is our own design.
 *
 * The ring holds finished input: bytes, LD_END (a line handed over with
 * Ctrl-D, which ends a read without a '\n') and LD_EOF (end of input). */
#include "ldisc.h"

#define LD_EOF 0x100
#define LD_END 0x101

static unsigned room(const struct ldisc *ld) { return LDISC_BUF - (ld->head - ld->tail); }
static void push(struct ldisc *ld, uint16_t v) { ld->ring[ld->head++ % LDISC_BUF] = v; }

static int hand_over(struct ldisc *ld, uint16_t end) {
    unsigned need = ld->len + 1;
    if (room(ld) < need) { ld->len = 0; return -1; }
    for (unsigned i = 0; i < ld->len; i++) push(ld, (uint8_t)ld->line[i]);
    push(ld, end);
    ld->len = 0;
    return 1;
}

int ldisc_input(struct ldisc *ld, char ch, char *echo, size_t *echo_len) {
    unsigned char c = (unsigned char)ch;
    size_t e = 0;
    int ready = 0;                                       /* LDISC_* */
    int after_cr = ld->after_cr;
    ld->after_cr = c == '\r';
    *echo_len = 0;
    if (ld->esc == 1) {                                  /* the byte after ESC */
        ld->esc = (c == '[' || c == 'O') ? 2 : 0;
        return 0;
    }
    if (ld->esc == 2) {                                  /* parameters until a final byte */
        if (c >= 0x40 && c <= 0x7e) ld->esc = 0;
        return 0;
    }
    if (c == 0x1b) {
        ld->esc = 1;
        return 0;
    }
    if (c == '\n' && after_cr) return 0;
    if (c == '\r' || c == '\n') {
        int r = hand_over(ld, '\n');
        if (r < 0) echo[e++] = '\a';
        echo[e++] = '\n';
        ready = r > 0 ? LDISC_READY : 0;
    } else if (c == 0x7f || c == 0x08) {
        if (ld->len) { ld->len--; echo[e++] = '\b'; echo[e++] = ' '; echo[e++] = '\b'; }
    } else if (c == 0x15) {                              /* Ctrl-U */
        while (ld->len) {
            ld->len--;
            echo[e++] = '\b'; echo[e++] = ' '; echo[e++] = '\b';
        }
    } else if (c == 0x03) {                              /* Ctrl-C */
        ld->len = 0;
        echo[e++] = '^'; echo[e++] = 'C'; echo[e++] = '\n';
        ready = LDISC_INTR;
    } else if (c == 0x04) {                              /* Ctrl-D */
        if (ld->len) {
            int r = hand_over(ld, LD_END);
            if (r < 0) echo[e++] = '\a';
            ready = r > 0 ? LDISC_READY : 0;
        } else if (room(ld) >= 1) {
            push(ld, LD_EOF);
            ready = LDISC_READY;
        }
    } else if (c == '\t' || (c >= 0x20 && c < 0x7f)) {
        if (ld->len < LDISC_LINE - 1) {                  /* room for the '\n' */
            ld->line[ld->len++] = (char)c;
            echo[e++] = (char)c;
        } else {
            echo[e++] = '\a';
        }
    }
    *echo_len = e;
    return ready;
}

void ldisc_flush(struct ldisc *ld) { ld->tail = ld->head; }

int ldisc_ready(const struct ldisc *ld) { return ld->head != ld->tail; }

long ldisc_read(struct ldisc *ld, char *out, size_t n) {
    if (!n) return 0;
    if (ld->head == ld->tail) return -1;
    if (ld->ring[ld->tail % LDISC_BUF] == LD_EOF) {
        ld->tail++;
        return 0;
    }
    size_t got = 0;
    while (got < n && ld->tail != ld->head) {
        uint16_t v = ld->ring[ld->tail % LDISC_BUF];
        if (v == LD_EOF) break;                          /* for the next read */
        ld->tail++;
        if (v == LD_END) break;
        out[got++] = (char)v;
        if (v == '\n') break;
    }
    /* A read of n bytes that stops exactly before a line's end marker:
     * take the marker too, so the next read starts a fresh line. */
    if (got == n && ld->tail != ld->head && ld->ring[ld->tail % LDISC_BUF] == LD_END) ld->tail++;
    return (long)got;
}
