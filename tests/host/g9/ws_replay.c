/* The window server's golden frames (G9): runs the server's own code over
 * fake.c's machine with a program that does what /bin/wintest does, and writes
 * what is on the screen as a PPM in QEMU's screendump format, so its SHA-256 is
 * the golden the boot case compares the screen with.
 *
 *   ws_replay WIDTH HEIGHT OUT-DIR
 *
 * With WS_BENCH=1 in the environment it also times a full screen of opaque
 * pixels (build it with -O2 for that). Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "fake.h"
#include "win_client.h"
#include "winhello_core.h"
#include "wintest_core.h"

static struct ws ws;
static struct win_client c;
static int turn(void) { return ws_turn(&ws); }

static void must(int ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "ws_replay: %s\n", what);
    exit(1);
}

static void write_frame(const char *dir, const char *tag) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, tag);
    FILE *f = fopen(path, "wb");
    must(f != NULL, "can't write the frame");
    fprintf(f, "P6\n%d %d\n255\n", fake.w, fake.h);
    for (size_t i = 0; i < (size_t)fake.w * (size_t)fake.h; i++) {
        uint32_t p = fake.shown[i];
        unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
        fwrite(rgb, 1, 3, f);
    }
    must(!fclose(f), "can't write the frame");
}

/* A window with this picture, on the screen when it returns. */
static void show(struct win_picture *p, uint32_t w, uint32_t h) {
    uint32_t window = win_window(&c);
    must(!win_picture_new(&c, p, w, h, WIN_XRGB8888), "no picture");
    winhello_draw(p->px, p->w, p->h);
    must(!wintest_ask(&c, window, 1) && !win_show(&c, window, p, 0) && !wintest_shown(&c, 1), "no window");
}

static const char *dir;
static void frame(const char *tag) { write_frame(dir, tag); }

static double us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

int main(int argc, char **argv) {
    int32_t way[2];
    int w = argc == 4 ? atoi(argv[1]) : 0, h = argc == 4 ? atoi(argv[2]) : 0;
    if (w < WINHELLO_W || h < WINHELLO_H || w > 4096 || h > 4096) {
        fprintf(stderr, "usage: ws_replay WIDTH HEIGHT OUT-DIR\n");
        return 2;
    }
    dir = argv[3];
    fake_reset(w, h);
    fake.sleeps = 1;
    sys_channel_create(way);
    int32_t life = fake_pipe();
    must(ws_open(&ws, &fake_sys, way[0], life) == WS_OK, "no server");
    fake.turn = turn;
    must(win_connect(&c, way[1], "c2o.wintest") == 0, "can't connect");
    struct win_picture p, all;
    show(&p, WINHELLO_W, WINHELLO_H);
    frame("g9-first");
    if (getenv("WS_BENCH")) {
        show(&all, (uint32_t)w, (uint32_t)h);
        double t = us();
        for (int i = 0; i < 200; i++) compose_box(&ws.scene, &ws.screen, (struct ws_box){ 0, 0, w, h });
        printf("ws_replay: a full screen of %dx%d takes %.0f us to compose\n", w, h, (us() - t) / 200);
        win_picture_free(&all);
    }
    win_picture_free(&p);
    win_close(&c);
    turn();
    must(!wintest_three(way[1], frame), "the three windows");
    turn();
    ws_close(&ws);
    sys_close(way[0]);
    sys_close(way[1]);
    sys_close(life);
    must(!fake_left(), "something was not given back");
    fake_reset(0, 0);
    return 0;
}
