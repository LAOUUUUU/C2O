/* wintest_core.h. Only integers, so the pixels are the same everywhere. Our own code. */
#include "wintest_core.h"
#include "winhello_core.h"

#define CARD  0xff1c2026u
#define STEEL 0xffa8b9ccu
#define GLASS 0x99003558u                      /* 00599c at 60 %, premultiplied */

void wintest_panel(uint32_t *px, uint32_t w, uint32_t h) {
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            int card = x >= WINTEST_EDGE && x < w - WINTEST_EDGE && y >= WINTEST_EDGE && y < h - WINTEST_EDGE;
            /* lines on the card, as of a text */
            int line = card && x >= WINTEST_EDGE + 20 && y >= WINTEST_EDGE + 20 && y % 20 < 6 &&
                       y < h - WINTEST_EDGE - 14 && x < w - WINTEST_EDGE - 20 - y / 20 * 37 % 90;
            px[(uint64_t)y * w + x] = line ? STEEL : card ? CARD : GLASS;
        }
}

int wintest_ask(struct win_client *c, uint32_t window, uint64_t token) {
    struct win_frame f = { .surface = window, .want = WIN_WANT_SHOWN, .token = token };
    return win_add(c, WIN_FRAME, &f, 0, 0, 0, 0);
}
int wintest_shown(struct win_client *c, uint64_t token) {
    struct win_record ev;
    while (win_event(c, &ev, ~0ull) == 1)
        if (ev.op == WIN_FRAME_SHOWN && ev.f.frame_event.token == token) return ev.f.frame_event.flags != WIN_SHOWN_HANDED;
    return 1;
}

static int place(struct win_client *c, uint32_t window, int32_t x, int32_t y) {
    struct win_window_place p = { .surface = window, .what = WIN_PLACE_POS, .r = { x * WIN_FX, y * WIN_FX, 0, 0 } };
    return win_add(c, WIN_WINDOW_PLACE, &p, 0, 0, 0, 0);
}
/* Whatever was asked for before it is on the screen. */
static int settled(struct win_client *c, uint32_t window) {
    static uint64_t token = 100;
    struct win_commit m = { .surface = window };
    return wintest_ask(c, window, ++token) || win_add(c, WIN_COMMIT, &m, 0, 0, 0, 0) || wintest_shown(c, token);
}

int wintest_three(int32_t way, void (*frame)(const char *tag)) {
    static struct win_client c[3];
    static struct win_picture p[3];
    uint32_t w[3];
    /* 0 is winhello's picture, 1 the panel, 2 a small picture shown five times as large. */
    static const uint32_t size[3][2] = { { WINHELLO_W, WINHELLO_H }, { WINTEST_W, WINTEST_H }, { 64, 48 } };
    static const int32_t at[3][2] = { { 120, 80 }, { 560, 250 }, { 380, 390 } };
    for (int i = 0; i < 3; i++) {
        if (win_connect(&c[i], way, "c2o.wintest") || !(w[i] = win_window(&c[i])) ||
            win_picture_new(&c[i], &p[i], size[i][0], size[i][1], i == 1 ? WIN_ARGB8888 : WIN_XRGB8888) ||
            place(&c[i], w[i], at[i][0], at[i][1])) return 1;
        if (i == 0) winhello_draw(p[0].px, p[0].w, p[0].h);
        if (i == 1) wintest_panel(p[1].px, p[1].w, p[1].h);
        for (uint32_t k = 0; i == 2 && k < 64 * 48; k++) {       /* from navy to steel, darker further down */
            uint32_t x = k % 64, dark = 96 - k / 64;
            p[2].px[k] = x * 168 / 63 * dark / 96 << 16 | (63 + x * 122 / 63) * dark / 96 << 8 | (122 + x * 82 / 63) * dark / 96;
        }
        struct win_attach a = { .surface = w[i], .buffer = p[i].id, .scale = WIN_FX };
        if (i == 2) a.dst_w = 320 * WIN_FX, a.dst_h = 240 * WIN_FX;
        struct win_rects o = { .surface = w[i], .count = 1 };
        struct win_rect card = { WINTEST_EDGE * WIN_FX, WINTEST_EDGE * WIN_FX, (WINTEST_W - 2 * WINTEST_EDGE) * WIN_FX,
                                 (WINTEST_H - 2 * WINTEST_EDGE) * WIN_FX };
        struct win_piece one = { &card, sizeof card };
        if (win_add(&c[i], WIN_ATTACH, &a, 0, 0, 0, 0) || (i == 1 && win_add(&c[i], WIN_OPAQUE, &o, &one, 1, 0, 0)) ||
            settled(&c[i], w[i])) return 1;
    }
    frame("g9-three");
    struct win_window_order top = { .surface = w[0] };
    if (win_add(&c[0], WIN_WINDOW_ORDER, &top, 0, 0, 0, 0) || settled(&c[0], w[0])) return 2;
    frame("g9-three-raise");
    if (place(&c[1], w[1], 600, 330) || settled(&c[1], w[1])) return 3;
    frame("g9-three-move");
    /* A part of the lowest one, half of it hidden: in the picture that is shown,
     * which a program that does more would not write to. */
    struct win_rect part = { 100 * WIN_FX, 10 * WIN_FX, 200 * WIN_FX, 40 * WIN_FX };
    struct win_rects d = { .surface = w[1], .count = 1 };
    struct win_piece one = { &part, sizeof part };
    for (uint32_t y = 10; y < 50; y++)
        for (uint32_t x = 100; x < 300; x++) p[1].px[y * WINTEST_W + x] = STEEL;
    if (win_add(&c[1], WIN_DAMAGE, &d, &one, 1, 0, 0) || settled(&c[1], w[1])) return 4;
    frame("g9-three-part");
    /* The end of its connection may be seen a turn later than the first answer. */
    win_picture_free(&p[0]);
    win_close(&c[0]);
    if (settled(&c[1], w[1]) || settled(&c[1], w[1])) return 5;
    frame("g9-three-close");
    for (int i = 1; i < 3; i++) {
        win_picture_free(&p[i]);
        win_close(&c[i]);
    }
    return 0;
}
