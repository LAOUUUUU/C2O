/* How long a frame takes with windows made to be slow: no test, only times. From
 * the root of the tree:
 *
 *   I="-Iuser/winserver -Iuser/lib -Iuser/lib/win -Ikernel/include"; W=user/winserver
 *   clang -O2 $I tests/host/g9/ws_bound.c $W/compose.c $W/scene.c $W/damage.c -o /tmp/ws_bound
 *   /tmp/ws_bound [SCENES]      the scenes known to be bad, then the worst of so many random ones
 *
 * What limits them: scene_choose (ws.h). Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pace.h"

enum { W = 1280, H = 800, MOST = 2048, PROGRAMS = 40, SIDE = 2048 };
static struct ws_scene s;
static struct ws_surface f[MOST];
static struct pace_surface own[MOST];
static struct ws_buffer b[MOST];
static struct win_rect r[MOST][WS_OPAQUE_MAX];
static struct ws_client *c[PROGRAMS];
static uint32_t *pixels, *px;

static double us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}
static uint32_t seed;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return n ? seed % n : 0;
}

static void clear(void) {
    memset(own, 0, sizeof own);
    s = (struct ws_scene){ 0 };
    scene_resize(&s, W, H, WIN_FX);
}
enum { OPAQUE = -1, SCALED = 100 };
/* Window i, on top of those before. kind: OPAQUE, or see-through with so many opaque
 * rectangles of r[i] (and SCALED more: shown twice as large as it is). */
static void add(int i, int programs, int32_t x, int32_t y, int32_t w, int32_t h, int kind) {
    int scaled = kind >= SCALED + OPAQUE;
    if (scaled) kind -= SCALED;
    f[i] = (struct ws_surface){ .role = WIN_ROLE_WINDOW, .client = c[i % programs], .pace_own = &own[i], .placed = 1, .px = x, .py = y };
    b[i] = (struct ws_buffer){ .w = (uint32_t)w, .h = (uint32_t)h, .stride = SIDE * 4,
                               .format = kind == OPAQUE ? WIN_XRGB8888 : WIN_ARGB8888, .at = (const uint8_t *)pixels };
    if (scaled) {
        b[i].w = (b[i].w + 1) / 2;
        b[i].h = (b[i].h + 1) / 2;
        f[i].cur.dst_w = w * WIN_FX;
        f[i].cur.dst_h = h * WIN_FX;
    }
    f[i].cur.buffer = &b[i];
    f[i].cur.scale = WIN_FX;
    if (kind > 0) f[i].cur.opaque = (struct ws_rects){ .r = r[i], .n = (uint32_t)kind };
    struct ws_change ch = { .kind = WS_NEW, .c = f[i].client, .s = &f[i] };
    scene_change(&s, &ch);
    ch.kind = WS_COMMIT;
    scene_change(&s, &ch);
}
/* The best of a few, us: the whole screen, or as 16 boxes. */
static double frame(int parts) {
    struct ws_screen to = { px, W, H, W, 0, "" };
    double best = 1e9;
    scene_choose(&s);
    for (int k = 0; k < 4; k++) {
        double t = us();
        for (int i = 0; i < parts; i++) compose_box(&s, &to, (struct ws_box){ W / parts * i, 0, W / parts * (i + 1), H });
        t = us() - t;
        if (t < best) best = t;
    }
    return best;
}

/* Tall narrow windows, up to 4 opaque pixels in each. */
static void narrow(int programs) {
    int n = 64 + (int)any(900), wmax = 1 + (int)any(120), hmin = 1 + (int)any(700), see = (int)any(101), stair = (int)any(2),
        holes = any(4) ? 0 : 1 + (int)any(8), sx = 1 + (int)any(60), sy = 1 + (int)any(5);
    for (int i = 0; i < n; i++) {
        int w = 1 + (int)any((uint32_t)wmax), h = hmin + (int)any((uint32_t)(H - hmin));
        if (w < 3) w = 3;
        if (h < 3) h = 3;
        for (int k = 0; k < holes; k++) {
            struct win_rect one = { (int)any((uint32_t)w - 1) * WIN_FX, (int)any((uint32_t)h - 1) * WIN_FX, WIN_FX, WIN_FX };
            if (k < WS_OPAQUE_MAX) r[i][k] = one;
        }
        int kind = (int)any(100) < see ? holes < WS_OPAQUE_MAX ? holes : WS_OPAQUE_MAX : OPAQUE;
        int32_t x = stair ? i * sx % (W - w) : (int)any(W), y = stair ? i * sy % (H - 1) : (int)any((uint32_t)(H - h + 1));
        add(i, programs, x, y, w, h, kind);
    }
}
/* A mixture: some layers as large as `big` says, narrow opaque strips over or
 * under them, and anything. */
static void mixture(int programs) {
    int n = 16 + (int)any(500), big = (int)any(12), step = 2 + (int)any(12), wide = 1 + (int)any(any(2) ? 4 : 60), i = 0;
    int kind = any(2) ? 0 : SCALED * (int)any(2) + (int)any(WS_OPAQUE_MAX + 1), under = (int)any(2);
    for (int k = 0; k < n; k++) for (int q = 0; q < WS_OPAQUE_MAX; q++)
        r[k][q] = (struct win_rect){ (int)any(200) * WIN_FX, (int)any(700) * WIN_FX, (1 + (int)any(8)) * WIN_FX, (1 + (int)any(90)) * WIN_FX };
    if (!under) for (; i < big; i++) add(i, programs, (int)any(W / 4), (int)any(H / 4), W / 2 + (int)any(W / 2), H / 2 + (int)any(H / 2), kind);
    for (; i < n - big; i++) {
        int h = H / 4 + (int)any(3 * H / 4);
        add(i, programs, i * step % (W - wide), (int)any((uint32_t)(H - h + 1)), wide, h, any(3) ? OPAQUE : kind);
    }
    if (under) for (; i < n; i++) add(i, programs, (int)any(W / 4), (int)any(H / 4), W / 2 + (int)any(W / 2), H / 2 + (int)any(H / 2), kind);
}

/* The scenes known to be bad. */
static const char *const name[] = { "opaque, the whole screen", "see-through, the whole screen", "see-through, enlarged, the whole screen",
                                    "opaque, half, each a pixel on", "see-through, half, each a pixel on", "half, 4 opaque rectangles each",
                                    "a pixel wide", "small, all over", "see-through, 25x400, 3 apart", "opaque strips over 8 layers",
                                    "narrow see-through, one", "narrow see-through, two",
                                    "enlarged strips over 8 layers over one" };
#define KINDS (int)(sizeof name / sizeof name[0])
static void known(int kind, int programs) {
    if (kind == 12) {                           /* pieces that are not one to one, on top of all the blending there may be */
        add(0, programs, 0, 0, W, H, OPAQUE + SCALED);
        for (int i = 1; i < 9; i++) add(i, programs, 0, 0, W, H, 0);
        for (int i = 9; i < 255; i++) add(i, programs, i * 5 % (W - 1), i % (H / 2), 1, H / 2, OPAQUE + SCALED);
        return;
    }
    if (kind >= 10) {
        seed = 1000 + (kind == 10 ? 90 : 123) * 77;
        any(40);
        narrow(programs);
        return;
    }
    if (kind == 9) {
        for (int i = 0; i < 8; i++) add(i, 8 < programs ? 8 : programs, 0, 0, W, H, 0);
        for (int i = 8; i < 260; i++) {
            add(i, programs, i * 5 % (W - 1), i % 397, 1, H - 397, OPAQUE);
            if (programs > 8) f[i].client = c[8 + i % (programs - 8)];      /* so each layer is its program's topmost window */
        }
        return;
    }
    for (int i = 0; i < MOST; i++) {
        int32_t x = i % (W / 2), y = i % (H / 2), w = W / 2, h = H / 2;
        if (kind < 3) x = y = 0, w = W, h = H;
        if (kind == 6) x = i * 5 % W, w = 1;
        if (kind == 7) x = i * 37 % W, y = i * 91 % H, w = h = 60;
        if (kind == 8) x = i * 3 % (W - 25), w = 25;
        for (int k = 0; k < WS_OPAQUE_MAX; k++)
            r[i][k] = (struct win_rect){ (k * 37 + i * 3 % 40) * WIN_FX, (k * 23 + i * 5 % 40) * WIN_FX, 2 * WIN_FX, 2 * WIN_FX };
        add(i, programs, x, y, w, h, kind == 0 || kind == 3 ? OPAQUE : kind == 2 ? SCALED : kind == 5 ? WS_OPAQUE_MAX : 0);
    }
}

int main(int argc, char **argv) {
    static const int some[] = { 1, 4, PROGRAMS };
    pixels = malloc((size_t)SIDE * SIDE * 4);
    px = malloc((size_t)W * H * 4);
    for (int i = 0; i < SIDE * SIDE; i++) pixels[i] = 0x80303030u;
    for (int i = 0; i < PROGRAMS; i++) c[i] = calloc(1, sizeof *c[i]), c[i]->pid = i + 1;
    printf("%-40s programs: 1, 4, 40; us (and in 16 boxes)\n", "");
    for (int kind = 0; kind < KINDS; kind++) {
        printf("%-40s", name[kind]);
        for (int k = 0; k < 3; k++) {
            clear();
            known(kind, some[k]);
            double whole = frame(1);
            printf(" %6.0f (%6.0f)", whole, frame(16));
        }
        printf("\n");
    }
    int scenes = argc > 1 ? atoi(argv[1]) : 3000;
    double worst = 0, sum = 0;
    for (int i = 0; i < scenes; i++) {
        clear();
        seed = 77 * (uint32_t)i + 1;
        int programs = 1 + (int)any(PROGRAMS), kind = (int)any(3), parts = any(4) ? 1 : 16;
        if (kind) mixture(programs);
        else narrow(programs);
        double t = frame(parts);
        sum += t;
        if (t > worst) worst = t, printf("random scene %d (%s, %d programs, %d boxes): %.0f us\n", i, kind ? "mixture" : "narrow", programs, parts, t);
    }
    if (scenes) printf("%d random scenes: %.0f us at most, %.0f on average\n", scenes, worst, sum / scenes);
    return 0;
}
