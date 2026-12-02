/* The paint demo on the host (G5): replays a session (the input events
 * /bin/paint printed in QEMU, and where it showed a frame) through the same
 * drawing code (user/paint_core.c, c2o-gfx) and writes each frame as a PPM
 * in QEMU's screendump format, so its SHA-256 is the golden the boot case
 * compares the screen with.
 *
 *   paint_replay W H SESSION OUTDIR
 *
 * SESSION lines: "frame TAG" (write OUTDIR/TAG-WxH.ppm: the display buffer
 * as /bin/paint flushed it), "c2o: input: ev KIND TYPE CODE VALUE" or
 * "c2o: input: ev KIND sync" (KIND keyboard, mouse or tablet); "#" starts a
 * comment. Also checks that the damage paint reports covers every pixel
 * that changed, as the screen in QEMU only gets the damage.
 * Our own code. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "paint_core.h"

static void *al_alloc(size_t n, void *u) { (void)u; return malloc(n); }
static void al_free(void *p, void *u) { (void)u; free(p); }
static const gfx_allocator AL = { al_alloc, al_free, NULL };

static int write_ppm(const char *path, const uint32_t *px, uint32_t w, uint32_t h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t i = 0; i < w * h; i++) {
        unsigned char rgb[3] = { (unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i] };
        fwrite(rgb, 1, 3, f);
    }
    return fclose(f);
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: paint_replay W H SESSION OUTDIR\n");
        return 2;
    }
    uint32_t w = (uint32_t)atoi(argv[1]), h = (uint32_t)atoi(argv[2]);
    FILE *in = fopen(argv[3], "r");
    if (!in || w < 64 || h < 64 || w > 4096 || h > 4096) {
        fprintf(stderr, "paint_replay: bad arguments\n");
        return 2;
    }
    uint32_t *canvas = calloc((size_t)w * h, 4), *out = calloc((size_t)w * h, 4);
    /* What the screen holds: only flushed damage reaches it. */
    uint32_t *screen = calloc((size_t)w * h, 4), *before = calloc((size_t)w * h, 4);
    struct paint p;
    if (paint_init(&p, w, h, canvas, out, w * 4, &AL)) {
        fprintf(stderr, "paint_replay: paint_init failed\n");
        return 1;
    }
    int frames = 0, events = 0, bad = 0;
    char line[256];
    for (;;) {
        /* Flush the damage after every line, as paint flushes after every SYNC. */
        struct c2o_rect r;
        if (paint_take_damage(&p, &r))
            for (uint32_t y = r.y; y < r.y + r.h; y++)
                memcpy(screen + (size_t)y * w + r.x, out + (size_t)y * w + r.x, (size_t)r.w * 4);
        /* Every pixel the output changed must have been in the damage. */
        if (memcmp(screen, out, (size_t)w * h * 4)) {
            fprintf(stderr, "paint_replay: a changed pixel was outside the damage (after %d events)\n", events);
            bad++;
            memcpy(screen, out, (size_t)w * h * 4);
        }
        memcpy(before, out, (size_t)w * h * 4);
        if (!fgets(line, sizeof line, in)) break;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char tag[64], kind[16], type[16];
        int code, value;
        if (sscanf(line, "frame %63s", tag) == 1) {
            char path[512];
            snprintf(path, sizeof path, "%s/%s-%ux%u.ppm", argv[4], tag, w, h);
            if (write_ppm(path, screen, w, h)) {
                fprintf(stderr, "paint_replay: can't write %s\n", path);
                return 1;
            }
            frames++;
            continue;
        }
        struct c2o_input_event e = { 0 };
        int n = sscanf(line, "c2o: input: ev %15s %15s %d %d", kind, type, &code, &value);
        uint32_t kinds = !strcmp(kind, "tablet") ? C2O_INPUT_TABLET : !strcmp(kind, "mouse") ? C2O_INPUT_MOUSE
                         : !strcmp(kind, "keyboard") ? C2O_INPUT_KEYBOARD : 0;
        if (n >= 2 && !strcmp(type, "sync")) {
            e.type = C2O_INPUT_SYNC;
        } else if (n == 4 && kinds) {
            e.type = !strcmp(type, "key") ? C2O_INPUT_KEY : !strcmp(type, "rel") ? C2O_INPUT_REL
                     : !strcmp(type, "abs") ? C2O_INPUT_ABS : 0xffff;
            e.code = (uint16_t)code;
            e.value = value;
        } else {
            fprintf(stderr, "paint_replay: bad line: %s\n", line);
            return 1;
        }
        paint_event(&p, &e, kinds);
        events++;
    }
    paint_free(&p);
    printf("paint_replay: %d events, %d frames, %u strokes%s\n", events, frames, p.strokes,
           bad ? ", DAMAGE MISSED PIXELS" : "");
    free(canvas);
    free(out);
    free(screen);
    free(before);
    fclose(in);
    return bad ? 1 : 0;
}
