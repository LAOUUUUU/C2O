/* Host tests for kernel/drivers/display_draw.cpp and display_find_run
 * (G1): clipping, fills, the test pattern, the C2O mark against an
 * independent floating-point reference of the brand polygons, the boot
 * frame at the golden sizes, odd sizes and strides under ASan, and the
 * carve-out's run finder. With a folder argument it also writes the frames
 * as PPM files (QEMU's screendump format) for the golden-hash check.
 * Our own code. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "check.h"
#include "display.h"
#include "../../kernel/drivers/display_mark.h"

static uint32_t px(const struct display_surface *s, uint32_t x, uint32_t y) {
    uint32_t v;
    memcpy(&v, s->px + (size_t)y * s->stride + (size_t)x * 4, 4);
    return v & 0xffffff;
}

static struct display_surface make(uint32_t w, uint32_t h, uint32_t stride, uint8_t fill) {
    struct display_surface s = { 0, w, h, stride };
    s.px = malloc((size_t)stride * h + 1);
    memset(s.px, fill, (size_t)stride * h + 1);
    return s;
}

static void write_ppm(const struct display_surface *s, const char *dir, const char *what) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%ux%u.ppm", dir, what, s->w, s->h);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%u %u\n255\n", s->w, s->h);
    for (uint32_t y = 0; y < s->h; y++)
        for (uint32_t x = 0; x < s->w; x++) {
            uint32_t v = px(s, x, y);
            unsigned char rgb[3] = { (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v };
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
}

static void test_clip_fill(void) {
    struct display_surface s = make(10, 8, 48, 0xEE);
    struct display_rect r = { 8, 6, 5, 5 };
    CHECK(display_clip(&s, &r) == 1);
    CHECK(r.x == 8 && r.y == 6 && r.w == 2 && r.h == 2);
    r = (struct display_rect){ 10, 0, 1, 1 };
    CHECK(display_clip(&s, &r) == 0);
    r = (struct display_rect){ 0, 8, 1, 1 };
    CHECK(display_clip(&s, &r) == 0);
    r = (struct display_rect){ 3, 3, 0, 4 };
    CHECK(display_clip(&s, &r) == 0);
    r = (struct display_rect){ 0xfffffff0u, 0, 0x20, 1 };   /* x + w wraps */
    CHECK(display_clip(&s, &r) == 0);
    r = (struct display_rect){ 2, 1, 0xffffffffu, 0xffffffffu };
    CHECK(display_clip(&s, &r) == 1 && r.w == 8 && r.h == 7);

    display_fill(&s, (struct display_rect){ 0, 0, 10, 8 }, 0x123456);
    display_fill(&s, (struct display_rect){ 8, 6, 100, 100 }, 0xABCDEF);
    CHECK(px(&s, 0, 0) == 0x123456 && px(&s, 7, 5) == 0x123456);
    CHECK(px(&s, 8, 6) == 0xABCDEF && px(&s, 9, 7) == 0xABCDEF);
    /* Padding past each row and the byte after the buffer stay untouched. */
    int pad_ok = 1;
    for (uint32_t y = 0; y < 8; y++)
        for (uint32_t b = 40; b < 48; b++) pad_ok &= s.px[y * 48 + b] == 0xEE;
    CHECK(pad_ok);
    CHECK(s.px[48 * 8] == 0xEE);
    free(s.px);
}

static void test_pattern(void) {
    struct display_surface s = make(640, 480, 640 * 4, 0);
    display_test_pattern(&s);
    /* Border and corner marks. */
    CHECK(px(&s, 320, 0) == 0xFFFFFF && px(&s, 0, 240) == 0xFFFFFF);
    CHECK(px(&s, 1, 1) == 0xFF0000);         /* top left red */
    CHECK(px(&s, 638, 1) == 0x00FF00);       /* top right green */
    CHECK(px(&s, 1, 478) == 0x0000FF);       /* bottom left blue */
    CHECK(px(&s, 638, 478) == 0xFFFF00);     /* bottom right yellow */
    /* Eight bars in the top half. */
    static const uint32_t bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
                                      0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    for (int i = 0; i < 8; i++) CHECK(px(&s, (uint32_t)(i * 80 + 40), 120) == bars[i]);
    /* Ramps: red, green, blue rows; 0 at the left, 255 at the right edge. */
    CHECK(px(&s, 1, 250) == 0x000000 && px(&s, 638, 250) == 0xFE0000);
    CHECK(px(&s, 639 / 2, 250) == (uint32_t)((639 / 2 * 255 / 639) << 16));
    CHECK(px(&s, 638, 290) == 0x00FE00 && px(&s, 638, 330) == 0x0000FE);
    /* The bottom quarter encodes each pixel's own coordinates (x low, x
     * high, y low), so any stride or offset mistake changes the hash. */
    int coded = 1;
    for (uint32_t y = 360; y < 479; y++)
        for (uint32_t x = 1; x < 639; x++) {
            if ((x < 5 || x > 634) && y > 474) continue;   /* corner marks */
            coded &= px(&s, x, y) == display_rgb(x & 0xff, x >> 8, y & 0xff);
        }
    CHECK(coded);
    free(s.px);
}

/* An independent reference: the region at a point by floating-point ray
 * casting over the brand polygons (topmost region in paint order wins). */
static uint32_t ref_colour(const struct mark *m, double u, double v) {
    for (int r = m->nregions - 1; r >= 0; r--) {
        const struct mark_region *g = &m->regions[r];
        int in = 0;
        for (int k = 0; k < g->rings; k++) {
            const struct mark_ring *ring = &m->rings[g->first + k];
            for (int i = 0, j = ring->count - 1; i < ring->count; j = i++) {
                double xi = m->pts[ring->first + i][0] / 1000.0, yi = m->pts[ring->first + i][1] / 1000.0;
                double xj = m->pts[ring->first + j][0] / 1000.0, yj = m->pts[ring->first + j][1] / 1000.0;
                if ((yi > v) != (yj > v) && u < xj + (v - yj) * (xi - xj) / (yi - yj)) in = !in;
            }
        }
        if (in) return g->rgb;
    }
    return TWIN_BLACK;
}

/* Every pixel whose 3x3 neighbourhood is one flat colour must be the colour
 * the reference finds at its centre. Returns the pixels checked. */
static int check_against_ref(const struct display_surface *s, const struct mark *m, int cx, int cy, int height,
                             int *bad) {
    double scale = (double)m->h / 1000.0 / height;            /* mark units per pixel */
    double left = cx - (double)height * m->w / m->h / 2.0, top = cy - height / 2.0;
    int checked = 0;
    for (uint32_t y = 1; y + 1 < s->h; y++)
        for (uint32_t x = 1; x + 1 < s->w; x++) {
            uint32_t c = px(s, x, y);
            int flat = 1;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) flat &= px(s, x + dx, y + dy) == c;
            if (!flat) continue;
            checked++;
            if (ref_colour(m, (x + 0.5 - left) * scale, (y + 0.5 - top) * scale) != c) (*bad)++;
        }
    return checked;
}

static void test_mark(void) {
    struct display_surface s = make(400, 300, 1600, 0);
    display_fill(&s, (struct display_rect){ 0, 0, 400, 300 }, TWIN_BLACK);
    display_c2o_mark(&s, 200, 150, 260);
    int bad = 0;
    int checked = check_against_ref(&s, &mark_full, 200, 150, 260, &bad);
    CHECK(checked > 100000 && bad == 0);
    /* One pixel of each region, in mark units = pixels here (height 260). */
    int left = 200 - 326733 / 2000, top = 150 - 130;
    CHECK(px(&s, (uint32_t)(left + 20), (uint32_t)(top + 130)) == TWIN_STEEL);   /* back hexagon only */
    CHECK(px(&s, (uint32_t)(left + 305), (uint32_t)(top + 130)) == TWIN_BLUE);   /* front only */
    CHECK(px(&s, (uint32_t)(left + 163), (uint32_t)(top + 60)) == TWIN_OVERLAP); /* above the 2 */
    CHECK(px(&s, (uint32_t)(left + 242), (uint32_t)(top + 130)) == TWIN_BLUE);   /* the O's hole */
    CHECK(px(&s, 5, 5) == TWIN_BLACK && px(&s, 395, 295) == TWIN_BLACK);
    uint32_t seen = 0;
    for (uint32_t y = 0; y < 300; y++)
        for (uint32_t x = 0; x < 400; x++) {
            uint32_t v = px(&s, x, y);
            seen |= (v == TWIN_STEEL) << 0 | (v == TWIN_BLUE) << 1 | (v == TWIN_OVERLAP) << 2 | (v == TWIN_WHITE) << 3;
        }
    CHECK(seen == 15);
    free(s.px);

    /* Under 96 pixels wide: the small mark (narrower for the same height). */
    for (int h = 70; h <= 80; h++) {
        struct display_surface t = make(200, 120, 800, 0);
        display_c2o_mark(&t, 100, 60, h);
        uint32_t x0 = 200, x1 = 0;
        for (uint32_t y = 0; y < 120; y++)
            for (uint32_t x = 0; x < 200; x++)
                if (px(&t, x, y)) { if (x < x0) x0 = x; if (x > x1) x1 = x; }
        int small = (int64_t)h * mark_full.w / mark_full.h < 96;
        const struct mark *m = small ? &mark_small : &mark_full;
        int want = (int)((int64_t)h * m->w / m->h);
        CHECK((int)(x1 - x0 + 1) >= want - 1 && (int)(x1 - x0 + 1) <= want + 2);
        int b2 = 0;
        check_against_ref(&t, m, 100, 60, h, &b2);
        CHECK(b2 == 0);
        free(t.px);
    }

    /* Partly off-screen, tiny and huge marks never write outside. */
    struct display_surface t = make(37, 23, 37 * 4 + 12, 0x5A);
    display_c2o_mark(&t, -10, 5, 60);
    display_c2o_mark(&t, 40, 30, 2000);
    display_c2o_mark(&t, 18, 11, 0);
    display_c2o_mark(&t, 18, 11, -5);
    display_c2o_mark(&t, 18, 11, 4);
    display_c2o_mark(&t, 18, 11, 100000);
    int pad = 1;
    for (uint32_t y = 0; y < 23; y++)
        for (uint32_t b = 37 * 4; b < 37 * 4 + 12; b++) pad &= t.px[y * (37 * 4 + 12) + b] == 0x5A;
    CHECK(pad);
    free(t.px);
}

static uint64_t fnv(const struct display_surface *s) {
    uint64_t h = 1469598103934665603ull;
    for (uint32_t y = 0; y < s->h; y++)
        for (uint32_t x = 0; x < s->w; x++) { h ^= px(s, x, y); h *= 1099511628211ull; }
    return h;
}

static void test_frames(const char *dir) {
    static const uint32_t sizes[3][2] = { { 640, 480 }, { 1280, 800 }, { 1920, 1080 } };
    for (int i = 0; i < 3; i++) {
        uint32_t w = sizes[i][0], h = sizes[i][1];
        struct display_surface s = make(w, h, w * 4, 0x77);
        display_boot_frame(&s);
        CHECK(px(&s, 0, 0) == TWIN_BLACK && px(&s, w - 1, h - 1) == TWIN_BLACK);
        uint32_t side = w < h ? w : h, mh = side / 3;   /* the mark: a third of the short side */
        CHECK(px(&s, w / 2, h / 2 - mh * 70 / 260) == TWIN_OVERLAP);   /* above the 2 */
        /* Same frame into a padded stride: same pixels. */
        struct display_surface p = make(w, h, w * 4 + 64, 0x77);
        display_boot_frame(&p);
        CHECK(fnv(&s) == fnv(&p));
        if (dir) write_ppm(&s, dir, "boot");
        display_test_pattern(&s);
        if (dir) write_ppm(&s, dir, "pattern");
        free(s.px);
        free(p.px);
    }
    /* The resize test's extra size, and the damage test's frame: the boot
     * frame with the test pattern showing only in the three rectangles the
     * guest flushed (virtio-gpu transfers only damaged rectangles). */
    struct display_surface s = make(1024, 768, 1024 * 4, 0);
    display_boot_frame(&s);
    if (dir) write_ppm(&s, dir, "boot");
    free(s.px);
    struct display_surface boot = make(1280, 800, 1280 * 4, 0), pat = make(1280, 800, 1280 * 4, 0);
    display_boot_frame(&boot);
    display_test_pattern(&pat);
    static const struct display_rect rects[3] = { { 40, 30, 100, 80 }, { 600, 400, 200, 100 },
                                                  { 1200, 700, 80, 100 } };
    for (int i = 0; i < 3; i++)
        for (uint32_t y = rects[i].y; y < rects[i].y + rects[i].h; y++)
            memcpy(boot.px + y * boot.stride + rects[i].x * 4, pat.px + y * pat.stride + rects[i].x * 4,
                   rects[i].w * 4);
    CHECK(px(&boot, 40, 30) == 0xFFFFFF && px(&boot, 39, 30) == TWIN_BLACK);
    if (dir) write_ppm(&boot, dir, "damage");
    free(boot.px);
    free(pat.px);
    /* Odd sizes, including the minimum, all under ASan. */
    for (uint32_t w = 1; w < 40; w += 7)
        for (uint32_t h = 1; h < 40; h += 5) {
            struct display_surface s = make(w, h, w * 4, 0);
            display_boot_frame(&s);
            display_test_pattern(&s);
            free(s.px);
        }
}

static void test_find_run(void) {
    const uint64_t B = 4u << 20;
    uint64_t first = 0;
    uint64_t a[] = { 10 * B, 12 * B, 11 * B, 30 * B };
    CHECK(display_find_run(a, 4, 3, B, &first) == 0 && first == 10 * B);
    CHECK(display_find_run(a, 4, 4, B, &first) == -1);
    CHECK(display_find_run(a, 4, 1, B, &first) == 0 && first == 10 * B);
    uint64_t b[] = { 50 * B, 49 * B, 7 * B, 48 * B, 8 * B };
    CHECK(display_find_run(b, 5, 3, B, &first) == 0 && first == 48 * B);
    CHECK(display_find_run(b, 5, 2, B, &first) == 0 && (first == 48 * B || first == 7 * B));
    uint64_t c[] = { 5 * B, 5 * B, 6 * B };   /* a duplicate doesn't count twice */
    CHECK(display_find_run(c, 3, 3, B, &first) == -1);
    uint64_t d[] = { ~0ull - B + 1, 0 };     /* no wrap past 2^64 */
    CHECK(display_find_run(d, 2, 2, B, &first) == -1);
    CHECK(display_find_run(a, 0, 1, B, &first) == -1);
    CHECK(display_find_run(a, 4, 0, B, &first) == -1);
    /* Random sets against a brute-force answer. */
    srand(7);
    for (int round = 0; round < 20000; round++) {
        uint64_t v[16];
        int n = 1 + rand() % 16, k = 1 + rand() % 5;
        for (int i = 0; i < n; i++) v[i] = (uint64_t)(rand() % 24) * B;
        int want = -1;
        for (int i = 0; i < n && want; i++) {
            int ok = 1;
            for (int j = 1; j < k && ok; j++) {
                int found = 0;
                for (int m = 0; m < n; m++) found |= v[m] == v[i] + (uint64_t)j * B;
                ok = found;
            }
            if (ok) want = 0;
        }
        int got = display_find_run(v, n, k, B, &first);
        CHECK(got == want);
        if (got == 0) {
            int all = 1;
            for (int j = 0; j < k; j++) {
                int found = 0;
                for (int m = 0; m < n; m++) found |= v[m] == first + (uint64_t)j * B;
                all &= found;
            }
            CHECK(all);
        }
    }
}

int main(int argc, char **argv) {
    test_clip_fill();
    test_pattern();
    test_mark();
    test_frames(argc > 1 ? argv[1] : 0);
    test_find_run();
    CHECK_DONE("test_display");
}
