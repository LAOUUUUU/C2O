/* Host tests for the console line discipline (kernel/core/ldisc.c). Our
 * own code. */
#include "check.h"
#include <stdint.h>
#include "ldisc.h"

static struct ldisc ld;
static char echo[LDISC_ECHO_MAX + 1], all_echo[8192];
static size_t all_len;
static int readies;

static void type(const char *s) {
    for (; *s; s++) {
        size_t n = 0;
        readies += ldisc_input(&ld, *s, echo, &n);
        CHECK(n <= LDISC_ECHO_MAX);
        if (all_len + n < sizeof all_echo) { memcpy(all_echo + all_len, echo, n); all_len += n; }
    }
    all_echo[all_len] = 0;
}

static const char *rd(size_t n) {
    static char out[600];
    int ready = ldisc_ready(&ld);          /* K11b: says what a read would do */
    long r = ldisc_read(&ld, out, n);
    CHECK(ready == (r >= 0));
    if (r < 0) return "(none)";
    if (r == 0) return "(eof)";
    out[r] = 0;
    return out;
}

static void reset(void) { memset(&ld, 0, sizeof ld); all_len = 0; readies = 0; all_echo[0] = 0; }

int main(void) {
    reset();
    CHECK_STR(rd(100), "(none)");
    type("hello");
    CHECK_STR(rd(100), "(none)");          /* not finished */
    CHECK_STR(all_echo, "hello");
    type("\r");
    CHECK(readies == 1);
    CHECK_STR(all_echo, "hello\n");
    CHECK_STR(rd(100), "hello\n");
    CHECK_STR(rd(100), "(none)");

    /* one line per read, even when more are waiting */
    reset();
    type("a\nbb\r\n");
    CHECK_STR(rd(100), "a\n");
    CHECK_STR(rd(100), "bb\n");
    CHECK_STR(rd(100), "(none)");           /* CR LF is one Enter */
    type("\n\r\r");
    CHECK_STR(rd(100), "\n");               /* LF alone, then CR twice: three lines */
    CHECK_STR(rd(100), "\n");
    CHECK_STR(rd(100), "\n");
    CHECK_STR(rd(100), "(none)");
    /* escape sequences vanish whole: arrows, F-keys, Alt-x */
    reset();
    type("a\x1b[Ab\x1b[1;5Cc\x1bOPd\x1bxe\n");
    CHECK_STR(rd(100), "abcde\n");
    CHECK_STR(all_echo, "abcde\n");
    type("x\x1b[12\n~y\n");                /* inside a sequence even Enter is swallowed */
    CHECK_STR(rd(100), "xy\n");

    /* short reads take the rest of the line next time */
    reset();
    type("abcdef\n");
    CHECK_STR(rd(4), "abcd");
    CHECK_STR(rd(4), "ef\n");
    CHECK(ldisc_read(&ld, echo, 0) == 0);

    /* editing */
    reset();
    type("abx\x7f" "c\n");
    CHECK_STR(rd(100), "abc\n");
    CHECK_STR(all_echo, "abx\b \bc\n");
    type("\x08\x08z\n");                     /* backspace on an empty line does nothing */
    CHECK_STR(rd(100), "z\n");
    reset();
    type("junk\x15ok\n");
    CHECK_STR(rd(100), "ok\n");
    CHECK_STR(all_echo, "junk\b \b\b \b\b \b\b \bok\n");
    reset();
    type("drop\x03kept\n");
    CHECK_STR(rd(100), "kept\n");
    CHECK_STR(all_echo, "drop^C\nkept\n");
    /* Ctrl-C is also reported, apart from readable input, and leaves
     * finished lines alone; ldisc_flush drops those. */
    reset();
    {
        char e[LDISC_ECHO_MAX];
        size_t n;
        CHECK(ldisc_input(&ld, 'x', e, &n) == 0);
        CHECK(ldisc_input(&ld, '\n', e, &n) == LDISC_READY);
        CHECK(ldisc_input(&ld, 0x03, e, &n) == LDISC_INTR && n == 3);
        CHECK(ldisc_ready(&ld));
        CHECK(ldisc_input(&ld, 'y', e, &n) == 0);
        ldisc_flush(&ld);
        CHECK(!ldisc_ready(&ld));
        CHECK(ldisc_input(&ld, '\n', e, &n) == LDISC_READY);   /* the line being typed stays */
    }
    CHECK_STR(rd(100), "y\n");
    CHECK_STR(rd(100), "(none)");
    reset();
    type("a\x01\x1b\x80\xffz\tq\n");        /* controls and high bytes ignored, tab kept */
    CHECK_STR(rd(100), "az\tq\n");

    /* Ctrl-D */
    reset();
    type("\x04");
    CHECK(readies == 1);
    CHECK_STR(rd(100), "(eof)");
    CHECK_STR(rd(100), "(none)");           /* only once */
    type("part\x04");
    CHECK_STR(rd(100), "part");             /* no newline */
    type("next\n");
    CHECK_STR(rd(100), "next\n");           /* not glued to "part" */
    type("x\n\x04y\n");
    CHECK_STR(rd(100), "x\n");
    CHECK_STR(rd(100), "(eof)");
    CHECK_STR(rd(100), "y\n");
    reset();
    type("ab\x04");
    CHECK_STR(rd(2), "ab");                 /* exactly the line: the end marker goes too */
    type("cd\n");
    CHECK_STR(rd(100), "cd\n");

    /* a full line: extra characters ring the bell, the '\n' still fits */
    reset();
    for (int i = 0; i < LDISC_LINE + 10; i++) type("x");
    type("\n");
    char want[LDISC_LINE + 1];
    memset(want, 'x', LDISC_LINE - 1);
    want[LDISC_LINE - 1] = '\n';
    want[LDISC_LINE] = 0;
    CHECK_STR(rd(1000), want);
    CHECK(strchr(all_echo, '\a') != 0);

    /* a full buffer: lines that don't fit are dropped, the rest survive */
    reset();
    int lines = 0;
    for (int i = 0; i < 100; i++) { type("0123456789012345678901234567890123456789\n"); }
    while (strcmp(rd(1000), "(none)")) lines++;
    CHECK(lines == LDISC_BUF / 41);
    type("after\n");
    CHECK_STR(rd(100), "after\n");
    /* the ring wraps many times */
    for (int i = 0; i < 1000; i++) { type("wrap\n"); CHECK_STR(rd(100), "wrap\n"); }

    /* random bytes: never more than one line per read, echo in bounds */
    reset();
    uint64_t r = 12345;
    for (int i = 0; i < 200000; i++) {
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        char c = (char)(r % 7 == 0 ? '\n' : r % 11 == 0 ? 0x7f : r % 13 == 0 ? 0x04 : r % 17 == 0 ? 0x15 : (int)(r >> 8));
        size_t n;
        ldisc_input(&ld, c, echo, &n);
        CHECK(n <= LDISC_ECHO_MAX);
        if (r % 5 == 0) {
            char out[LDISC_LINE + 8];
            int ready = ldisc_ready(&ld);
            long got = ldisc_read(&ld, out, sizeof out);
            CHECK(ready == (got >= 0));
            CHECK(got <= LDISC_LINE);
            if (got > 0) CHECK(!memchr(out, '\n', (size_t)got - 1));
        }
        all_len = 0;
    }
    CHECK_DONE("ldisc");
}
