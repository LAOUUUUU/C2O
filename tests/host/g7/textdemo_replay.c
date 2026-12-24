/* The text demo on the host (G7): draws the page /bin/textdemo shows, through
 * the same code (user/textdemo_core.c, c2o-text, c2o-gfx), and writes it as a
 * PPM in QEMU's screendump format, so its SHA-256 is the golden the boot case
 * compares the screen with.
 *
 *   textdemo_replay UI-FONT MONO-FONT WIDTH HEIGHT OUT.ppm
 *
 * With TEXTDEMO_BENCH=1 in the environment it also prints how long layout and
 * drawing take and what memory they use (build it with -O2 for that).
 * Our own code; the fonts are only read. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "textdemo_core.h"

static size_t live, peak;

static void *al_alloc(size_t n, void *u) {
    (void)u;
    uint64_t *p = malloc(n + 16);
    if (!p) return NULL;
    p[0] = n;
    live += n;
    if (live > peak) peak = live;
    return p + 2;
}
static void al_free(void *q, void *u) {
    (void)u;
    if (!q) return;
    uint64_t *p = (uint64_t *)q - 2;
    live -= p[0];
    free(p);
}
static const gfx_allocator AL = { al_alloc, al_free, NULL };

static double us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static void *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = n > 0 ? malloc((size_t)n) : NULL;
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        p = NULL;
    }
    fclose(f);
    *len = p ? (size_t)n : 0;
    return p;
}

static int write_ppm(const char *path, const uint32_t *px, uint32_t w, uint32_t h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        unsigned char rgb[3] = { (unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i] };
        fwrite(rgb, 1, 3, f);
    }
    return fclose(f);
}

static struct textdemo demo;

int main(int argc, char **argv) {
    if (argc != 6) {
        fprintf(stderr, "usage: textdemo_replay UI-FONT MONO-FONT WIDTH HEIGHT OUT.ppm\n");
        return 2;
    }
    size_t ui_len, mono_len;
    void *ui = slurp(argv[1], &ui_len), *mono = slurp(argv[2], &mono_len);
    uint32_t w = (uint32_t)atoi(argv[3]), h = (uint32_t)atoi(argv[4]);
    if (!ui || !mono || w < 64 || h < 64 || w > 4096 || h > 4096) {
        fprintf(stderr, "textdemo_replay: bad arguments or unreadable fonts\n");
        return 2;
    }
    uint32_t *px = calloc((size_t)w * h, 4);
    gfx_image img = { (uint8_t *)px, (int32_t)w, (int32_t)h, (int32_t)w * 4, GFX_XRGB8888 };
    gfx_canvas canvas;
    txt_cache cache;
    int e = textdemo_open(&demo, ui, ui_len, mono, mono_len);
    if (!e) e = txt_cache_init(&cache, &AL, 1u << 20);
    if (!e) e = gfx_canvas_init(&canvas, &img, &AL);
    if (!e) e = textdemo_layout(&demo, w, h, &AL);
    if (!e) e = textdemo_paint(&demo, &canvas, &cache);
    if (e) {
        fprintf(stderr, "textdemo_replay: error %d\n", e);
        return 1;
    }
    if (write_ppm(argv[5], px, w, h)) {
        fprintf(stderr, "textdemo_replay: can't write %s\n", argv[5]);
        return 1;
    }
    if (getenv("TEXTDEMO_BENCH")) {
        uint32_t paragraphs = demo.nblocks, lines = 0, glyphs = 0;
        size_t bytes = 0;
        for (uint32_t i = 0; i < demo.nblocks; i++) {
            lines += demo.block[i].l.nlines;
            glyphs += demo.block[i].l.nglyphs;
            bytes += demo.block[i].l.len;
        }
        enum { N = 50 };
        double t0 = us();
        for (int i = 0; i < N; i++) textdemo_layout(&demo, w, h, &AL);
        double t1 = us();
        for (int i = 0; i < N; i++) {
            txt_cache_clear(&cache);
            textdemo_paint(&demo, &canvas, &cache);
        }
        double t2 = us();
        for (int i = 0; i < N; i++) textdemo_paint(&demo, &canvas, &cache);
        double t3 = us();
        size_t with_layouts = live;
        textdemo_free(&demo);
        size_t layouts = with_layouts - live;
        printf("textdemo_replay: %ux%u, %u paragraphs, %zu bytes, %u lines, %u glyphs\n", w, h, paragraphs, bytes,
               lines, glyphs);
        printf("  layout %.0f us, draw with an empty cache %.0f us, with a full one %.0f us\n", (t1 - t0) / N,
               (t2 - t1) / N, (t3 - t2) / N);
        printf("  layouts %zu bytes, cache %zu bytes in %u masks (+ tables and scratch), peak %zu bytes\n", layouts,
               cache.bytes, cache.count, peak);
    } else {
        textdemo_free(&demo);
    }
    gfx_canvas_free(&canvas);
    txt_cache_free(&cache);
    free(px);
    free(ui);
    free(mono);
    return 0;
}
