/* Host tests for kernel/drivers/display_console_core.cpp (G4): the grid's
 * fit and margins, glyphs drawn from the font bits, wrap, scrolling,
 * carriage return, backspace, tabs, escape sequences skipped, UTF-8 as one
 * box, the cursor, dirty rectangles that cover every changed pixel, cells
 * kept while the frame is away, resizes, and the incremental drawing equal
 * to a fresh redraw after 3,000 random byte streams (ASan/UBSan). The panic
 * screen: every module of a real QR code read back from the pixels, the
 * quiet zone light, at several sizes. Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "display.h"
#include "qr.h"
#include "../../kernel/drivers/display_font.h"

static struct display_console con;
static struct display_console con2;

static struct display_surface make(uint32_t w, uint32_t h) {
    struct display_surface s = { 0, w, h, w * 4 };
    s.px = malloc((size_t)s.stride * h);
    memset(s.px, 0x55, (size_t)s.stride * h);
    return s;
}
static uint32_t px(const struct display_surface *s, uint32_t x, uint32_t y) {
    uint32_t v;
    memcpy(&v, s->px + (size_t)y * s->stride + (size_t)x * 4, 4);
    return v & 0xffffff;
}
static void puts_(const struct display_surface *s, const char *t) {
    while (*t) con_putc(&con, s, *t++);
}
/* The glyph of byte b drawn at cell (col, row), cursor rows excluded. */
static int cell_is(const struct display_surface *s, int col, int row, unsigned char b) {
    int g = (b >= 32 && b < 127) ? b - 32 : 95;
    for (int y = 0; y < 14; y++)
        for (int x = 0; x < 8; x++) {
            int on = display_font[g][y] & (0x80 >> x);
            uint32_t want = on ? CON_FG : CON_BG;
            if (px(s, (uint32_t)(con.x0 + col * 8 + x), (uint32_t)(con.y0 + row * 16 + y)) != want) return 0;
        }
    return 1;
}

static void test_basic(void) {
    struct display_surface s = make(200, 100);
    con_init(&con, &s);
    CHECK(con.cols == 23 && con.rows == 5 && con.scale == 1);
    CHECK(con.x0 == (200 - 23 * 8) / 2 && con.y0 == (100 - 5 * 16) / 2);
    CHECK(px(&s, 0, 0) == CON_BG && px(&s, 199, 99) == CON_BG);        /* cleared */
    CHECK(px(&s, (uint32_t)con.x0, (uint32_t)con.y0 + 15) == CON_CURSOR); /* cursor at (0, 0) */
    puts_(&s, "AB");
    CHECK(con.cell[0][0] == 'A' && con.cell[0][1] == 'B' && con.col == 2);
    CHECK(cell_is(&s, 0, 0, 'A') && cell_is(&s, 1, 0, 'B'));
    CHECK(px(&s, (uint32_t)con.x0, (uint32_t)con.y0 + 15) == CON_BG);    /* the old cursor is gone */
    CHECK(px(&s, (uint32_t)con.x0 + 16, (uint32_t)con.y0 + 15) == CON_CURSOR);
    puts_(&s, "\rC");
    CHECK(con.cell[0][0] == 'C' && cell_is(&s, 0, 0, 'C') && con.col == 1);
    puts_(&s, "\b\bD");                         /* backspace stops at column 0 */
    CHECK(con.cell[0][0] == 'D' && con.col == 1);
    puts_(&s, "\tx");
    CHECK(con.cell[0][8] == 'x' && con.col == 9);
    puts_(&s, "\x1b[31;1mE\x1b[0m\x1b(B");      /* CSI skipped; ESC + other: both dropped */
    CHECK(con.cell[0][9] == 'E' && con.cell[0][10] == 'B' && con.col == 11);
    puts_(&s, "\xc3\xa9" "F\x01\x7f");          /* UTF-8: one box; controls ignored */
    CHECK(con.cell[0][11] == 0x7f && con.cell[0][12] == 'F' && con.col == 13);
    CHECK(cell_is(&s, 11, 0, 0x80));
    puts_(&s, "\nG");
    CHECK(con.row == 1 && con.cell[1][0] == 'G' && con.col == 1);
    puts_(&s, "\x1b[1\r\nH");                   /* a control byte ends a sequence and still counts */
    CHECK(con.row == 2 && con.cell[2][0] == 'H');
    /* The cursor bar is the cell's last row: a descender above it stays. */
    CHECK(px(&s, (uint32_t)con.x0 + 8, (uint32_t)con.y0 + 2 * 16 + 15) == CON_CURSOR);
    CHECK(px(&s, (uint32_t)con.x0 + 8, (uint32_t)con.y0 + 2 * 16 + 14) == CON_BG);
    free(s.px);
}

static void test_wrap_scroll(void) {
    struct display_surface s = make(200, 100);
    con_init(&con, &s);
    for (int i = 0; i < 23; i++) con_putc(&con, &s, (char)('a' + i % 26));
    CHECK(con.row == 0 && con.col == 23 && con.wrap);     /* last column written, not wrapped yet */
    con_putc(&con, &s, 'Z');
    CHECK(con.row == 1 && con.cell[1][0] == 'Z');
    puts_(&s, "\r\nline2\r\nline3\r\nline4");
    CHECK(con.row == 4 && con.cell[0][0] == 'a');           /* five rows full */
    puts_(&s, "\r\nline5");                    /* scrolls: row 0 now holds "Z" */
    CHECK(con.row == 4 && con.cell[0][0] == 'Z' && con.cell[4][4] == '5');
    puts_(&s, "\r\nline6");                    /* and again: row 0 is "line2" */
    CHECK(con.row == 4 && con.cell[0][0] == 'l' && con.cell[0][4] == '2' && con.cell[4][4] == '6');
    CHECK(cell_is(&s, 0, 0, 'l') && cell_is(&s, 4, 0, '2') && cell_is(&s, 4, 4, '6') && cell_is(&s, 4, 1, '3'));
    free(s.px);
}

/* Incremental drawing equals a fresh redraw; dirty rectangles cover every
 * changed pixel; cells kept with no surface. */
static void test_random(void) {
    srand(17);
    for (int round = 0; round < 3000; round++) {
        uint32_t w = 40 + (uint32_t)rand() % 200, h = 40 + (uint32_t)rand() % 120;
        struct display_surface s = make(w, h), r = make(w, h);
        con_init(&con, &s);
        struct display_rect d;
        con_take_dirty(&con, &d);
        uint8_t *before = malloc((size_t)s.stride * h);
        int ok_dirty = 1;
        int n = rand() % 400;
        memcpy(before, s.px, (size_t)s.stride * h);
        for (int i = 0; i < n; i++) {
            static const char pool[] = "abcXYZ 019\r\n\n\b\t\x1b[m;\xc3\xa9\x01~";
            char ch = pool[rand() % (int)(sizeof pool - 1)];
            con_putc(&con, &s, ch);
            if (i % 16 != 15 && i != n - 1) continue;   /* the dirty rect accumulates in between */
            struct display_rect dr = { 0, 0, 0, 0 };
            int got = con_take_dirty(&con, &dr);
            for (uint32_t y = 0; y < h && ok_dirty; y++)
                for (uint32_t x = 0; x < w; x++) {
                    if (memcmp(before + (size_t)y * s.stride + x * 4, s.px + (size_t)y * s.stride + x * 4, 4) == 0) continue;
                    if (!got || x < dr.x || y < dr.y || x >= dr.x + dr.w || y >= dr.y + dr.h) { ok_dirty = 0; break; }
                }
            memcpy(before, s.px, (size_t)s.stride * h);
        }
        CHECK(ok_dirty);
        memcpy(&con2, &con, sizeof con);
        con_redraw(&con2, &r);
        CHECK(memcmp(s.px, r.px, (size_t)s.stride * h) == 0);
        /* The same bytes with the frame away, then a redraw: same pixels. */
        if (round % 10 == 0) {
            srand((unsigned)round + 99);
            struct display_surface a = make(w, h), b = make(w, h);
            con_init(&con, &a);
            memcpy(&con2, &con, sizeof con);
            for (int i = 0; i < 300; i++) {
                char ch = "hello\r\nworld\b\t"[rand() % 14];
                con_putc(&con, &a, ch);
                con_putc(&con2, 0, ch);
            }
            CHECK(con2.stale);
            con_redraw(&con2, &b);
            CHECK(memcmp(a.px, b.px, (size_t)a.stride * h) == 0);
            free(a.px);
            free(b.px);
            srand((unsigned)round * 7 + 1);
        }
        free(before);
        free(s.px);
        free(r.px);
    }
}

/* Lazy mode with a repaint in steps equals immediate drawing; a repaint
 * interrupted by new staleness says so and starts over. */
static void test_lazy(void) {
    srand(23);
    for (int round = 0; round < 400; round++) {
        uint32_t w = 40 + (uint32_t)rand() % 200, h = 40 + (uint32_t)rand() % 120;
        struct display_surface a = make(w, h), b = make(w, h);
        con_init(&con, &a);                     /* immediate */
        memcpy(&con2, &con, sizeof con);
        con2.lazy = 1;
        con_init(&con2, &b);                    /* lazy: nothing drawn yet */
        CHECK(con2.stale);
        int n = rand() % 300;
        for (int i = 0; i < n; i++) {
            static const char pool[] = "ab Z\r\n\n\b\t\x1b[1m19";
            char ch = pool[rand() % (int)(sizeof pool - 1)];
            con_putc(&con, &a, ch);
            con_putc(&con2, &b, ch);
            if (rand() % 40 == 0) {             /* a repaint mid-stream, in steps */
                uint32_t g;
                for (int st = 0, guard = 0; guard < 10000; guard++) {
                    st = con_repaint(&con2, &b, st, &g);
                    if (st == 0) break;
                    if (st < 0) st = 0;
                }
                CHECK(!con2.stale);
            }
        }
        uint32_t g;
        for (int st = 0, guard = 0; guard < 10000; guard++) {
            st = con_repaint(&con2, &b, st, &g);
            if (st == 0) break;
            if (st < 0) st = 0;
        }
        CHECK(!con2.stale && memcmp(a.px, b.px, (size_t)a.stride * h) == 0);
        struct display_rect d;
        CHECK(con_take_dirty(&con2, &d) == 1 && d.w == w && d.h == h);   /* a repaint flushes all */
        free(a.px);
        free(b.px);
    }
    /* Going stale during a repaint: the next step says -1. */
    struct display_surface s = make(200, 100);
    con2.lazy = 1;
    con_init(&con2, &s);
    uint32_t g;
    int st = con_repaint(&con2, &s, 0, &g);
    CHECK(st > 0);
    for (int i = 0; i < 10; i++) con_putc(&con2, &s, '\n');   /* scrolls: stale again */
    CHECK(con_repaint(&con2, &s, st, &g) == -1);
    con2.lazy = 0;
    free(s.px);
}

static void test_resize(void) {
    struct display_surface s = make(400, 200);
    con_init(&con, &s);
    for (int i = 0; i < 20; i++) {
        char line[16];
        snprintf(line, sizeof line, "row%02d\r\n", i);
        puts_(&s, line);
    }
    puts_(&s, "last");
    int r_before = con.row;
    struct display_surface t = make(200, 100);   /* 5 rows */
    con_resize(&con, &t);
    CHECK(con.cols == 23 && con.rows == 5 && con.row == 4);
    CHECK(con.cell[4][0] == 'l' && con.cell[3][3] == '1' && con.cell[3][4] == '9');
    CHECK(cell_is(&t, 0, 4, 'l'));
    (void)r_before;
    struct display_surface u = make(2560, 1440);   /* big screens: 16x32 cells */
    con_resize(&con, &u);
    CHECK(con.scale == 2 && con.cols == (2560 - 32) / 16 && con.rows == (1440 - 32) / 32);
    CHECK(con.cell[0][0] == 'r' && con.row == 4);   /* everything fits again: kept from the top */
    struct display_surface tiny = make(10, 10);    /* smaller than a cell: nothing drawn, no crash */
    con_resize(&con, &tiny);
    con_putc(&con, &tiny, 'q');
    free(s.px);
    free(t.px);
    free(u.px);
    free(tiny.px);
}

static void test_text(void) {
    struct display_surface s = make(100, 40);
    memset(s.px, 0, (size_t)s.stride * 40);
    con_text(&s, 90, 0, "AB", 0xFFFFFF, 0x000000, 1);       /* clipped at the right edge */
    con_text(&s, -4, 30, "W", 0xFFFFFF, 0x000000, 2);       /* and at the left and bottom */
    con_text(&s, 0, 0, 0, 0xFFFFFF, 0, 1);
    int lit = 0;
    for (uint32_t x = 90; x < 98; x++)
        for (uint32_t y = 0; y < 16; y++) lit |= px(&s, x, y) == 0xFFFFFF;
    CHECK(lit);
    free(s.px);
}

static void test_panic_screen(void) {
    static struct qr_code q;
    const char *url = "HTTPS://GETC2O.COM/PANIC#1.0123456789012345678901234567890123456789";
    struct qr_segment seg = { QR_MODE_BYTE, url, strlen(url) };
    CHECK(qr_encode(&q, &seg, 1, QR_ECC_M, 1, 40, -1) == 0);
    static const uint32_t sizes[4][2] = { { 640, 480 }, { 1280, 800 }, { 1920, 1080 }, { 320, 200 } };
    for (int k = 0; k < 4; k++) {
        struct display_surface s = make(sizes[k][0], sizes[k][1]);
        display_panic_screen(&s, &q, "C2O PANIC: scan to read the report");
        /* Find the code: the first light pixel row/column of the quiet zone. */
        uint32_t w = s.w, h = s.h;
        uint32_t qx = w, qy = h, qx1 = 0, qy1 = 0;
        uint32_t below = 16 + 16 * (w >= 800 && h >= 480 ? 2 : 1) + 8;   /* under the caption */
        for (uint32_t y = below; y < h; y++)
            for (uint32_t x = 0; x < w; x++)
                if (px(&s, x, y) == 0xFFFFFF) {
                    if (x < qx) qx = x;
                    if (y < qy) qy = y;
                    if (x > qx1) qx1 = x;
                    if (y > qy1) qy1 = y;
                }
        uint32_t side = qx1 - qx + 1;
        CHECK(side == qy1 - qy + 1);
        uint32_t m = side / (uint32_t)(q.size + 8);
        CHECK(m >= 1 && side == m * (uint32_t)(q.size + 8));
        if (k < 3) CHECK(m >= 2);
        int bad = 0;
        for (int y = 0; y < q.size; y++)
            for (int x = 0; x < q.size; x++) {
                uint32_t cx = qx + (uint32_t)(x + 4) * m + m / 2, cy = qy + (uint32_t)(y + 4) * m + m / 2;
                uint32_t want = qr_module(&q, x, y) ? 0x000000 : 0xFFFFFF;
                bad += px(&s, cx, cy) != want;
            }
        CHECK(bad == 0);
        for (uint32_t i = 0; i < 4 * m; i++) CHECK(px(&s, qx + i, qy + side / 2) == 0xFFFFFF);   /* quiet zone */
        free(s.px);
    }
}

int main(void) {
    test_basic();
    test_wrap_scroll();
    test_random();
    test_lazy();
    test_resize();
    test_text();
    test_panic_screen();
    CHECK_DONE("test_console");
}
