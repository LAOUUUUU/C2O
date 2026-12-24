/* winhello_core.h: the mark, from brand/c2o-mark-geometry.json's corners, with
 * 4x4 samples a pixel. Our own code. */
#include "winhello_core.h"

#define BACK  0x1c2026u        /* Twinlight's surface-3 */
#define STEEL 0xa8b9ccu
#define BLUE  0x00599cu
#define NAVY  0x003f7au
#define WHITE 0xffffffu

/* The mark's corners in 1/1000 of its units, y down. */
#define MARK_W 326733
#define MARK_H 260000
struct corner { int32_t x, y; };
#define HEX(cx) { cx, 0 }, { cx + 112583, 65000 }, { cx + 112583, 195000 }, { cx, 260000 }, \
                { cx - 112583, 195000 }, { cx - 112583, 65000 }
static const struct corner left[] = { HEX(112583) }, right[] = { HEX(214150) };
static const struct corner letter_c[] = {
    { 116567, 109000 }, { 80194, 88000 }, { 43820, 109000 }, { 43820, 151000 }, { 80194, 172000 }, { 116567, 151000 },
    { 97567, 140030 }, { 80194, 150061 }, { 62820, 140030 }, { 62820, 119970 }, { 80194, 109939 }, { 97567, 119970 },
};
static const struct corner letter_2[] = {
    { 134567, 170000 }, { 192167, 170000 }, { 192167, 151000 }, { 175075, 151000 }, { 192167, 139442 },
    { 192167, 106628 }, { 163367, 90000 }, { 139317, 103885 }, { 148817, 120340 }, { 163367, 111939 },
    { 173167, 117597 }, { 173167, 129354 }, { 134567, 155456 },
};
static const struct corner o_out[] = {
    { 242540, 88000 }, { 278913, 109000 }, { 278913, 151000 }, { 242540, 172000 }, { 206167, 151000 }, { 206167, 109000 },
};
static const struct corner o_in[] = {
    { 242540, 109939 }, { 225167, 119970 }, { 225167, 140030 }, { 242540, 150061 }, { 259913, 140030 }, { 259913, 119970 },
};
enum { IN_LEFT = 1, IN_RIGHT = 2, IN_LETTER = 4 };
#define N(a) (sizeof (a) / sizeof (a)[0])
static const struct { const struct corner *c; unsigned n, bit; } outline[] = {
    { left, N(left), IN_LEFT }, { right, N(right), IN_RIGHT }, { letter_c, N(letter_c), IN_LETTER },
    { letter_2, N(letter_2), IN_LETTER }, { o_out, N(o_out), IN_LETTER }, { o_in, N(o_in), IN_LETTER },
};

#define TALL 200                                /* the mark's height in pixels */
#define WIDE ((TALL * MARK_W + MARK_H - 1) / MARK_H)
#define S 4                                     /* samples each way */

static uint32_t colour(unsigned in) {
    int both = (in & (IN_LEFT | IN_RIGHT)) == (IN_LEFT | IN_RIGHT);
    if (in & IN_LETTER) return (in & IN_RIGHT) ? WHITE : NAVY;    /* the C is navy where it lies on steel */
    return both ? NAVY : in & IN_LEFT ? STEEL : BLUE;
}

/* The samples of row y (of TALL * S): each outline's crossings switch its bit
 * from there on. */
static void crossings(int64_t y, uint8_t flip[WIDE * S + 1]) {
    int64_t my = (2 * y + 1) * MARK_H / (2 * TALL * S);
    for (int i = 0; i <= WIDE * S; i++) flip[i] = 0;
    for (unsigned o = 0; o < N(outline); o++)
        for (unsigned i = 0; i < outline[o].n; i++) {
            struct corner a = outline[o].c[i], b = outline[o].c[(i + 1) % outline[o].n];
            if ((a.y <= my) == (b.y <= my)) continue;
            int64_t x = a.x + (my - a.y) * (b.x - a.x) / (b.y - a.y);
            /* the first sample whose middle isn't left of x */
            flip[(x * (2 * TALL * S) + MARK_H - 1) / (2 * (int64_t)MARK_H)] ^= (uint8_t)outline[o].bit;
        }
}

void winhello_draw(uint32_t *px, uint32_t w, uint32_t h) {
    for (uint64_t i = 0; i < (uint64_t)w * h; i++) px[i] = BACK;
    uint32_t *at = px + (uint64_t)((h - TALL) / 2) * w + (w - WIDE) / 2;
    for (int y = 0; y < TALL; y++, at += w) {
        static uint16_t sum[WIDE][4];           /* red, green, blue, samples */
        for (int x = 0; x < WIDE; x++) sum[x][0] = sum[x][1] = sum[x][2] = sum[x][3] = 0;
        for (int k = 0; k < S; k++) {
            uint8_t flip[WIDE * S + 1];
            unsigned in = 0;
            crossings(y * S + k, flip);
            for (int x = 0; x < WIDE * S; x++) {
                in ^= flip[x];
                if (!in) continue;
                uint32_t c = colour(in);
                uint16_t *s = sum[x / S];
                s[0] = (uint16_t)(s[0] + (c >> 16));
                s[1] = (uint16_t)(s[1] + (c >> 8 & 255));
                s[2] = (uint16_t)(s[2] + (c & 255));
                s[3]++;
            }
        }
        for (int x = 0; x < WIDE; x++) {
            uint32_t rest = S * S - sum[x][3], c = 0;
            for (int i = 0; i < 3; i++) c = c << 8 | (sum[x][i] + rest * (BACK >> (16 - 8 * i) & 255) + S * S / 2) / (S * S);
            at[x] = c;
        }
    }
}
