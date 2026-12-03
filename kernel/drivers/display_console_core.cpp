// The text console's core (G4): a cell grid drawn straight into a
// surface with our own 8x16 font (display_font.h), plus the panic screen.
// Pure: no locks, no allocation, no library calls; built into the kernel
// and into tests/host/test_console.c and console_replay.c, so a serial log
// replayed on the host gives the frame the screen shows. Our own code.
#include "display.h"
#include "display_font.h"
extern "C" {
#include "qr.h"   // no C++ guards of its own
}

namespace {

constexpr int MARGIN = 8;
constexpr int BOX = 95;                    // display_font index of the box glyph

inline uint32_t *row_ptr(const display_surface *s, uint32_t y) {
    return reinterpret_cast<uint32_t *>(s->px + static_cast<uint64_t>(y) * s->stride);
}

int cell_w(const display_console *c) { return FONT_W * c->scale; }
int cell_h(const display_console *c) { return FONT_H * c->scale; }

void add_dirty(display_console *c, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    display_rect &d = c->dirty;
    if (!d.w) {
        d = { static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(w), static_cast<uint32_t>(h) };
        return;
    }
    int x0 = static_cast<int>(d.x) < x ? static_cast<int>(d.x) : x;
    int y0 = static_cast<int>(d.y) < y ? static_cast<int>(d.y) : y;
    int x1 = static_cast<int>(d.x + d.w) > x + w ? static_cast<int>(d.x + d.w) : x + w;
    int y1 = static_cast<int>(d.y + d.h) > y + h ? static_cast<int>(d.y + d.h) : y + h;
    d = { static_cast<uint32_t>(x0), static_cast<uint32_t>(y0), static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0) };
}

int glyph_of(uint8_t b) { return b >= 32 && b < 127 ? b - 32 : BOX; }

// One glyph at pixel (x, y), clipped to the surface.
void glyph(const display_surface *s, int x, int y, int g, uint32_t fg, uint32_t bg, int scale) {
    for (int gy = 0; gy < FONT_H * scale; gy++) {
        int py = y + gy;
        if (py < 0 || py >= static_cast<int>(s->h)) continue;
        uint32_t *p = row_ptr(s, static_cast<uint32_t>(py));
        uint8_t bits = display_font[g][gy / scale];
        for (int gx = 0; gx < FONT_W * scale; gx++) {
            int pxl = x + gx;
            if (pxl < 0 || pxl >= static_cast<int>(s->w)) continue;
            p[pxl] = bits & (0x80 >> (gx / scale)) ? fg : bg;
        }
    }
}

void draw_cell(display_console *c, const display_surface *s, int col, int row) {
    if (!s) return;
    int x = c->x0 + col * cell_w(c), y = c->y0 + row * cell_h(c);
    glyph(s, x, y, glyph_of(c->cell[row][col]), CON_FG, CON_BG, c->scale);
    add_dirty(c, x, y, cell_w(c), cell_h(c));
}

// The cursor: a bar over the cell's last font row (descenders end a row
// above it). At the end of a full line (wrap pending) it sits under the
// last column.
void cursor(display_console *c, const display_surface *s, bool on) {
    if (!s || !c->cols) return;
    int col = c->col < c->cols ? c->col : c->cols - 1;
    if (!on) {
        draw_cell(c, s, col, c->row);
        return;
    }
    int x = c->x0 + col * cell_w(c), y = c->y0 + (FONT_H - 1) * c->scale + c->row * cell_h(c);
    display_fill(s, { static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(cell_w(c)),
                      static_cast<uint32_t>(c->scale) },
                 CON_CURSOR);
    add_dirty(c, x, y, cell_w(c), c->scale);
}

void fit(display_console *c, const display_surface *s) {
    c->scale = s && s->w >= 2560 && s->h >= 1440 ? 2 : 1;
    int w = s ? static_cast<int>(s->w) : 0, h = s ? static_cast<int>(s->h) : 0;
    int cols = (w - 2 * MARGIN * c->scale) / cell_w(c), rows = (h - 2 * MARGIN * c->scale) / cell_h(c);
    if (cols > CON_MAX_COLS) cols = CON_MAX_COLS;
    if (rows > CON_MAX_ROWS) rows = CON_MAX_ROWS;
    if (cols < 1 || rows < 1) cols = rows = 0;
    c->cols = static_cast<uint16_t>(cols);
    c->rows = static_cast<uint16_t>(rows);
    c->x0 = (w - cols * cell_w(c)) / 2;
    c->y0 = (h - rows * cell_h(c)) / 2;
}

void newline(display_console *c, const display_surface *s) {
    c->col = 0;
    c->wrap = 0;
    if (c->row + 1 < c->rows) {
        c->row++;
        return;
    }
    // Scroll: cells up one row, pixels up one text row, the last row cleared.
    for (int r = 0; r + 1 < c->rows; r++)
        for (int k = 0; k < c->cols; k++) c->cell[r][k] = c->cell[r + 1][k];
    for (int k = 0; k < c->cols; k++) c->cell[c->rows - 1][k] = ' ';
    if (!s || c->lazy) {                             // lazy: con_repaint moves the pixels later
        c->stale = 1;
        c->gen++;
        return;
    }
    int ch = cell_h(c), x = c->x0, wpx = c->cols * cell_w(c);
    for (int r = 0; r + 1 < c->rows; r++)
        for (int y = 0; y < ch; y++) {
            uint32_t *dst = row_ptr(s, static_cast<uint32_t>(c->y0 + r * ch + y)) + x;
            const uint32_t *src = row_ptr(s, static_cast<uint32_t>(c->y0 + (r + 1) * ch + y)) + x;
            for (int i = 0; i < wpx; i++) dst[i] = src[i];
        }
    display_fill(s, { static_cast<uint32_t>(x), static_cast<uint32_t>(c->y0 + (c->rows - 1) * ch),
                      static_cast<uint32_t>(wpx), static_cast<uint32_t>(ch) },
                 CON_BG);
    add_dirty(c, x, c->y0, wpx, c->rows * ch);
}

}  // namespace

extern "C" void con_redraw(struct display_console *c, const struct display_surface *s) {
    c->stale = 0;
    if (!s) {
        c->stale = 1;
        return;
    }
    display_fill(s, { 0, 0, s->w, s->h }, CON_BG);
    for (int r = 0; r < c->rows; r++)
        for (int k = 0; k < c->cols; k++)
            if (c->cell[r][k] != ' ') draw_cell(c, s, k, r);
    add_dirty(c, 0, 0, static_cast<int>(s->w), static_cast<int>(s->h));
    cursor(c, s, true);
}

static void go_stale(display_console *c) {
    c->stale = 1;
    c->gen++;
}

extern "C" void con_init(struct display_console *c, const struct display_surface *s) {
    c->col = c->row = 0;
    c->state = c->wrap = 0;
    c->dirty = { 0, 0, 0, 0 };
    for (int r = 0; r < CON_MAX_ROWS; r++)
        for (int k = 0; k < CON_MAX_COLS; k++) c->cell[r][k] = ' ';
    fit(c, s);
    if (c->lazy) go_stale(c);
    else con_redraw(c, s);
}

extern "C" void con_resize(struct display_console *c, const struct display_surface *s) {
    int old_rows = c->rows, old_cols = c->cols, keep_to = c->row;
    fit(c, s);
    if (!old_rows) {                                 // nothing was shown before
        c->row = c->col = 0;
        c->wrap = 0;
        if (c->lazy) go_stale(c);
        else con_redraw(c, s);
        return;
    }
    int shift = keep_to - (c->rows - 1);
    if (shift < 0) shift = 0;
    for (int r = 0; r < CON_MAX_ROWS; r++)
        for (int k = 0; k < CON_MAX_COLS; k++) {
            int from = r + shift;
            bool keep = r < c->rows && k < c->cols && k < old_cols && from <= keep_to && from < old_rows;
            c->cell[r][k] = keep ? c->cell[from][k] : ' ';
        }
    c->row = static_cast<uint16_t>(c->rows ? keep_to - shift : 0);
    if (c->col >= c->cols) {
        c->col = c->cols;
        c->wrap = c->cols != 0;
    }
    if (c->lazy) go_stale(c);
    else con_redraw(c, s);
}

extern "C" void con_putc(struct display_console *c, const struct display_surface *s, char ch) {
    uint8_t b = static_cast<uint8_t>(ch);
    if (c->state == 1) {                             // after ESC
        c->state = b == '[' ? 2 : 0;
        return;
    }
    if (c->state == 2) {                             // CSI: parameters, then a final byte
        if (b >= 0x20 && b <= 0x3f) return;
        c->state = 0;
        if (b >= 0x20) return;                       // the final byte
        // A control byte ends the sequence and still counts (a lost \n
        // would put two lines on one).
    }
    if (b == 0x1b) {
        c->state = 1;
        return;
    }
    if (!c->cols) return;
    if (b >= 0x80 && b < 0xc0) return;               // UTF-8 continuation: the lead shows the box
    bool printable = (b >= 0x20 && b < 0x7f) || b >= 0xc0;
    if (!printable && b != '\r' && b != '\n' && b != '\b' && b != '\t') return;
    if (!s) c->stale = 1;
    if (c->stale) s = nullptr;                       // nothing is drawn until a repaint
    cursor(c, s, false);
    switch (b) {
    case '\r': c->col = 0; c->wrap = 0; break;
    case '\n': newline(c, s); break;
    case '\b':
        if (c->wrap) c->wrap = 0, c->col = static_cast<uint16_t>(c->cols - 1);
        else if (c->col) c->col--;
        break;
    case '\t':
        if (c->wrap) newline(c, s);
        c->col = static_cast<uint16_t>((c->col / 8 + 1) * 8);
        if (c->col >= c->cols) {
            c->col = c->cols;
            c->wrap = 1;
        }
        break;
    default:
        if (c->wrap) newline(c, s);
        c->cell[c->row][c->col] = b >= 0x80 ? 0x7f : b;
        draw_cell(c, s, c->col, c->row);
        if (c->col + 1 < c->cols) c->col++;
        else c->col = c->cols, c->wrap = 1;
    }
    cursor(c, s, true);
}

extern "C" int con_repaint(struct display_console *c, const struct display_surface *s, int step, uint32_t *gen) {
    if (!s || !s->px) return 0;
    int ch = cell_h(c), cw = cell_w(c);
    int tw = c->cols * cw, th = c->rows * ch;
    if (step == 0) {                                 // the margins around the grid
        *gen = c->gen;
        c->stale = 0;
        uint32_t w = s->w, h = s->h, x0 = static_cast<uint32_t>(c->x0), y0 = static_cast<uint32_t>(c->y0);
        display_fill(s, { 0, 0, w, y0 }, CON_BG);
        display_fill(s, { 0, y0 + static_cast<uint32_t>(th), w, h - y0 - static_cast<uint32_t>(th) }, CON_BG);
        display_fill(s, { 0, y0, x0, static_cast<uint32_t>(th) }, CON_BG);
        display_fill(s, { x0 + static_cast<uint32_t>(tw), y0, w - x0 - static_cast<uint32_t>(tw), static_cast<uint32_t>(th) },
                     CON_BG);
        return 1;
    }
    if (c->gen != *gen) return -1;                   // stale again: start over
    if (step <= c->rows) {                           // one text row
        int r = step - 1;
        display_fill(s, { static_cast<uint32_t>(c->x0), static_cast<uint32_t>(c->y0 + r * ch), static_cast<uint32_t>(tw),
                          static_cast<uint32_t>(ch) },
                     CON_BG);
        for (int k = 0; k < c->cols; k++)
            if (c->cell[r][k] != ' ') draw_cell(c, s, k, r);
        return step + 1;
    }
    cursor(c, s, true);
    add_dirty(c, 0, 0, static_cast<int>(s->w), static_cast<int>(s->h));
    return 0;
}

extern "C" int con_take_dirty(struct display_console *c, struct display_rect *r) {
    if (!c->dirty.w) return 0;
    *r = c->dirty;
    c->dirty = { 0, 0, 0, 0 };
    return 1;
}

extern "C" void con_text(const struct display_surface *s, int x, int y, const char *t, uint32_t fg, uint32_t bg,
                         int scale) {
    if (!s || !s->px || !t || scale < 1) return;
    for (; *t; t++, x += FONT_W * scale) glyph(s, x, y, glyph_of(static_cast<uint8_t>(*t)), fg, bg, scale);
}

// The panic screen: black, the caption in white at twice the size (once on
// small screens), then the code: dark modules black, light ones and the
// quiet zone white, the largest whole module size that fits under the
// caption, centred.
extern "C" void display_panic_screen(const struct display_surface *s, const struct qr_code *q, const char *caption) {
    if (!s || !s->px || !s->w || !s->h) return;
    display_fill(s, { 0, 0, s->w, s->h }, 0x000000);
    int scale = s->w >= 800 && s->h >= 480 ? 2 : 1;
    int top = 16;
    con_text(s, 16, top, caption, 0xFFFFFF, 0x000000, scale);
    if (!q || q->size <= 0) return;
    int y0 = top + FONT_H * scale + 16;
    int side_mod = q->size + 8;
    int room_w = static_cast<int>(s->w) - 32, room_h = static_cast<int>(s->h) - y0 - 16;
    int room = room_w < room_h ? room_w : room_h;
    int m = room / side_mod;
    if (m > 8) m = 8;
    if (m < 1) m = 1;
    int side = side_mod * m;
    int x = (static_cast<int>(s->w) - side) / 2;
    int y = y0 + (room_h > side ? (room_h - side) / 2 : 0);
    if (x < 0) x = 0;
    display_fill(s, { static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(side),
                      static_cast<uint32_t>(side) },
                 0xFFFFFF);
    for (int my = 0; my < q->size; my++)
        for (int mx = 0; mx < q->size; mx++)
            if (qr_module(q, mx, my))
                display_fill(s, { static_cast<uint32_t>(x + (mx + 4) * m), static_cast<uint32_t>(y + (my + 4) * m),
                                  static_cast<uint32_t>(m), static_cast<uint32_t>(m) },
                             0x000000);
}
