/* The text demo's page (G7): see textdemo_core.h. Two columns: on the left
 * sizes, weights, the monospace font and three scripts; on the right mixed
 * directions with a selection and a caret, wrapping, alignment, ellipses and
 * tab stops. Our own code. */
#include "textdemo_core.h"

#define MARGIN 40
#define BACK 0xFF0B0D10u
#define RULE 0xFF232A35u
#define SELECT 0xFF1F3A5Fu

/* Text colours, by txt_style's index. */
enum { PRIMARY, SECONDARY, ACCENT, AMBER, CORAL, GREEN, NCOLOURS };
static const uint32_t palette[NCOLOURS] = { 0xFFECEFF4, 0xFF9AA4B2, 0xFF4FA3FF, 0xFFFFB347, 0xFFFF5D73, 0xFF7BD88F };

/* A piece of a paragraph with its own look. mono: the monospace font. */
struct piece {
    const char *text;
    uint16_t size, weight;
    uint8_t colour, mono;
};

struct opts {
    int32_t width;                 /* px; 0: the column */
    txt_align align;
    enum txt_dir dir;
    uint32_t max_lines;
    uint8_t wrap, ellipsis;
    int32_t tab;                   /* px */
    uint32_t gap;                  /* px under the block */
};

static uint32_t length(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

int textdemo_open(struct textdemo *d, const void *ui, size_t ui_len, const void *mono, size_t mono_len) {
    __builtin_memset(d, 0, sizeof *d);
    int e = txt_font_open(&d->ui, ui, ui_len, 0);
    if (!e) e = txt_font_open(&d->mono, mono, mono_len, 0);
    d->after_ui[0] = &d->mono;
    d->after_mono[0] = &d->ui;
    return e;
}

void textdemo_free(struct textdemo *d) {
    for (uint32_t i = 0; i < d->nblocks; i++) txt_layout_free(&d->block[i].l);
    d->nblocks = 0;
}

/* Lays out the pieces as one paragraph at (x, *y) and moves *y under it. */
static int add(struct textdemo *d, const gfx_allocator *al, const struct piece *pc, uint32_t n, const struct opts *o,
               uint32_t x, uint32_t *y, uint32_t column) {
    static txt_style style[TXT_MAX_STYLES];
    static txt_span span[TXT_MAX_STYLES];
    static char text[2048];
    if (d->nblocks >= TEXTDEMO_BLOCKS || n > TXT_MAX_STYLES) return TXT_ELIMIT;
    size_t len = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = length(pc[i].text);
        if (len + k > sizeof text) return TXT_ELIMIT;
        style[i] = (txt_style){ .font = pc[i].mono ? &d->mono : &d->ui, .size = (uint32_t)TXT_PX(pc[i].size),
                                .weight = pc[i].weight, .colour = pc[i].colour };
        span[i] = (txt_span){ (uint32_t)len, i };
        __builtin_memcpy(text + len, pc[i].text, k);
        len += k;
    }
    int32_t width = o->width ? o->width : (int32_t)column;
    txt_paragraph p = { .text = text, .len = len, .styles = style, .nstyles = n, .spans = span, .nspans = n,
                        .fallback = pc[0].mono ? d->after_mono : d->after_ui, .nfallback = 1,
                        .direction = o->dir, .width = TXT_PX(width), .align = o->align, .wrap = o->wrap,
                        .ellipsis = o->ellipsis, .max_lines = o->max_lines, .tab = TXT_PX(o->tab) };
    struct textdemo_block *b = &d->block[d->nblocks];
    int e = txt_layout_make(&b->l, &p, al);
    if (e) return e;
    b->x = TXT_PX(x);
    b->y = TXT_PX(*y);
    b->select_from = b->select_to = 0;
    b->caret = UINT32_MAX;
    d->nblocks++;
    *y += (uint32_t)(b->l.height / 64) + o->gap;
    return 0;
}

#define ADD(o, ...) do { \
    static const struct piece pc_[] = { __VA_ARGS__ }; \
    int e_ = add(d, al, pc_, sizeof pc_ / sizeof *pc_, &(o), x, &y, column); \
    if (e_) return e_; \
} while (0)

int textdemo_layout(struct textdemo *d, uint32_t width, uint32_t height, const gfx_allocator *al) {
    textdemo_free(d);
    d->width = width;
    d->height = height;
    uint32_t column = width > 3 * MARGIN + 200 ? (width - 3 * MARGIN) / 2 : 100;
    uint32_t x = MARGIN, y = 24;
    static const struct opts wrap = { .wrap = 1, .gap = 6 }, loose = { .wrap = 1, .gap = 14 },
                             title = { .wrap = 1, .gap = 0 };

    ADD(title, { "C2O text", 32, 600, PRIMARY, 0 });
    ADD(loose, { "Layout, a glyph cache and drawing through c2o-gfx (G7).", 13, 400, SECONDARY, 0 });

    ADD(wrap, { "Inter 11 px: The quick brown fox jumps over the lazy dog. 0123456789", 11, 400, PRIMARY, 0 });
    ADD(wrap, { "Inter 13 px: The quick brown fox jumps over the lazy dog. 0123456789", 13, 400, PRIMARY, 0 });
    ADD(wrap, { "Inter 17 px: The quick brown fox jumps over the lazy dog.", 17, 400, PRIMARY, 0 });
    ADD(loose, { "Inter 24 px: AVATAR To Type, fi ffl 1/2", 24, 400, PRIMARY, 0 });
    ADD(loose, { "Regular 400  ", 17, 400, PRIMARY, 0 }, { "Medium 500  ", 17, 500, ACCENT, 0 },
        { "Semibold 600  ", 17, 600, AMBER, 0 }, { "Bold 700", 17, 700, CORAL, 0 });

    ADD(wrap, { "JetBrains Mono", 13, 700, SECONDARY, 1 });
    static const struct opts code = { .wrap = 1, .gap = 14, .tab = 32 };
    ADD(code, { "if (a != b && c >= d) ", 13, 400, PRIMARY, 1 }, { "{ x->y = 0; }", 13, 400, GREEN, 1 },
        { "  // 0O1lI|\n\tfor (i = 0; i <= n; ++i)\t/* => <- :: */", 13, 400, SECONDARY, 1 });

    ADD(wrap, { "Crème brûlée, naïve façade, Zürich, Łódź, Tiếng Việt, "
                "e\xcc\x81 a\xcc\x88 o\xcc\x82 (marks).", 15, 400, PRIMARY, 0 });
    ADD(wrap, { "Ξεσκεπάζω την ψυχοφθόρα βδελυγμία.", 15, 400, PRIMARY, 0 });
    ADD(loose, { "Съешь же ещё этих мягких французских булок, да выпей чаю.", 15, 400, PRIMARY, 0 });
    ADD(title, { "Hamburgefonstiv", 48, 700, PRIMARY, 0 });
    ADD(title, { "gjpqy ÂÄÉÕ 48 px", 48, 400, SECONDARY, 0 });

    x = 2 * MARGIN + column;
    y = 30;
    ADD(wrap, { "Mixed directions, with a selection and a caret", 13, 600, SECONDARY, 0 });
    ADD(wrap, { "We say ", 18, 400, PRIMARY, 0 }, { "שלום עולם", 18, 400, ACCENT, 0 },
        { " (hello world) and ", 18, 400, PRIMARY, 0 }, { "مرحبا", 18, 400, AMBER, 0 },
        { " 123.", 18, 400, PRIMARY, 0 });
    { /* from inside the Latin text into the Hebrew, in the text's order */
        struct textdemo_block *b = &d->block[d->nblocks - 1];
        b->select_from = 3;       /* "say " and the first two Hebrew letters */
        b->select_to = 7 + 2 * 2;
        b->caret = 29;            /* before "lo" */
    }
    static const struct opts rtl = { .wrap = 1, .gap = 16, .dir = TXT_DIR_RTL };
    ADD(rtl, { "שלום world 123! (abc) אבגד", 18, 400, PRIMARY, 0 });

    static const struct opts para = { .wrap = 1, .gap = 12 };
    ADD(para, { "A paragraph wraps to its width. Lines break where the Unicode rules allow, spaces hang at "
                "the end, and a word too long for a line, like Donaudampfschifffahrtsgesellschaftskapitän"
                "mützenabzeichenherstellungsbetriebsvergütungsordnungsentwurf, is cut.", 13, 400, PRIMARY, 0 });
    static const struct opts centre = { .wrap = 1, .gap = 12, .align = TXT_ALIGN_CENTRE };
    ADD(centre, { "Centred: every line sits in the middle of the column, whatever its length. The column is "
                  "wide, so this sentence goes on a little to make a second and shorter line.",
                  13, 400, SECONDARY, 0 });
    static const struct opts two = { .wrap = 1, .gap = 12, .max_lines = 2, .ellipsis = 1 };
    ADD(two, { "Two lines at most: this text goes on and on, far past the room it has, and so the second "
               "line ends with an ellipsis instead of the rest of the sentence. What follows is still in the "
               "paragraph, but it is not on the screen.", 13, 400, PRIMARY, 0 });
    static const struct opts one = { .wrap = 0, .gap = 16, .ellipsis = 1 };
    ADD(one, { "One line, not wrapped: a/very/long/path/that/goes/through/many/folders/and/then/some/more/"
               "until/it/does/not/fit.txt", 13, 400, AMBER, 0 });
    static const struct opts table = { .wrap = 1, .gap = 0, .tab = 150 };
    ADD(table, { "Font\tSize\tWeight\n", 13, 600, SECONDARY, 0 },
        { "Inter\t17 px\t400\nJetBrains Mono\t13 px\t500\nSerif?\tnone yet\t-", 13, 400, PRIMARY, 0 });

    x = MARGIN;
    y = height > 34 ? height - 34 : 0;
    ADD(title, { "Esc quits", 13, 400, SECONDARY, 0 });
    return 0;
}

static gfx_paint solid(uint32_t argb) { return gfx_paint_solid(gfx_color_from_argb(argb)); }

/* A filled box given in 1/64 px. */
static void box(gfx_canvas *c, int64_t x, int64_t y, int32_t w, int32_t h, uint32_t argb) {
    gfx_paint p = solid(argb);
    gfx_fill_rect(c, (float)x / 64.0f, (float)y / 64.0f, (float)w / 64.0f, (float)h / 64.0f, &p, GFX_BLEND_SRC_OVER);
}

int textdemo_paint(const struct textdemo *d, gfx_canvas *canvas, txt_cache *cache) {
    gfx_clear(canvas, gfx_color_from_argb(BACK));
    box(canvas, TXT_PX((d->width) / 2), TXT_PX(30), 64,
        TXT_PX(d->height > 80 ? d->height - 80 : 0), RULE);
    int first = 0;
    for (uint32_t i = 0; i < d->nblocks; i++) {
        const struct textdemo_block *b = &d->block[i];
        static txt_box boxes[16];
        size_t n = txt_layout_select(&b->l, b->select_from, b->select_to, boxes, 16);
        for (size_t k = 0; k < n && k < 16; k++)
            box(canvas, (int64_t)b->x + boxes[k].x, (int64_t)b->y + boxes[k].y, boxes[k].w, boxes[k].h, SELECT);
        int e = txt_layout_draw(&b->l, cache, canvas, b->x, b->y, palette, NCOLOURS);
        if (e && !first) first = e;
        txt_caret c;
        if (b->caret != UINT32_MAX && !txt_layout_caret(&b->l, (txt_position){ b->caret, 0 }, &c))
            box(canvas, (int64_t)b->x + (c.x & ~63), (int64_t)b->y + c.top, TXT_PX(2), c.height, palette[CORAL]);
    }
    return first ? first : canvas->error ? TXT_EINVAL : 0;
}
