/* The window server's golden frames (G9): runs the server's own code over
 * fake.c's machine with a program that does what /bin/wintest does, and writes
 * what is on the screen as a PPM in QEMU's screendump format, so its SHA-256 is
 * the golden the boot case compares the screen with.
 *
 *   ws_replay WIDTH HEIGHT OUT-DIR SCRIPT
 *
 * SCRIPT is what the harness does to QEMU's keyboard, mouse and tablet
 * (tests/boot/g9/input.script); here it goes to the server's devices the way QEMU and the
 * kernel would pass it on. What the programs then say they were told is written to
 * OUT-DIR/input.log, mouse.log and type.log: the boot cases' event logs.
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
#include "seat.h"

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

/* ---- the script ---- */
enum { KEYBOARD, MOUSE, TABLET };
static char script[1 << 16];
static int tablet;                     /* the pointer that is there: else a mouse */
static FILE *told;
static void event(int dev, int type, int code, int32_t value) {
    fake_event(dev, (struct ws_input){ .time = fake.now, .type = (uint16_t)type, .code = (uint16_t)code, .value = value });
}
static void key(uint32_t code, int down) {
    event(KEYBOARD, 1, (int)code, down);
    event(KEYBOARD, 0, 0, 0);
    turn();
}
/* The keys of `type`: Shift goes down first and up last. */
static void type(const char *s) {
    for (; *s && *s != '\n'; s++) {
        uint32_t c = (uint8_t)*s, code = 1, shift = 0;
        if (*s == '\\' && s[1] == 'r') code = 28, s++;
        else for (; code < KEY_CODES && keymap_us(code, 0).types != c; code++)
                if (keymap_us(code, WIN_MOD_SHIFT).types == c) { shift = 1; break; }
        must(code < KEY_CODES, "a character without a key");
        if (shift) key(42, 1);
        key(code, 1);
        key(code, 0);
        if (shift) key(42, 0);
    }
}
static const char *after(const char *s, const char *what) {
    const char *e = strchr(s, '\n'), *p = strstr(s, what);
    return p && p < e ? p + strlen(what) : NULL;
}
/* One list of input-send-event, as harness.py sends it. */
static void events(const char *s) {
    static const struct { const char *name; int code; } buttons[] = { { "left", 0x110 }, { "right", 0x111 }, { "middle", 0x112 } },
        keys[] = { { "ctrl", 29 }, { "alt", 56 }, { "backspace", 14 }, { "x", 45 }, { "c", 46 } };
    int used[3] = { 0 };
    for (const char *p = s; (p = after(p, "\"type\":\""));) {
        if (!strncmp(p, "qcode", 5)) continue;  /* inside of a key's */
        const char *axis = after(p, "\"axis\":\""), *value = after(p, "\"value\":"), *down = after(p, "\"down\":");
        int d = !strncmp(p, "abs", 3) ? TABLET : !strncmp(p, "key", 3) ? KEYBOARD : MOUSE, found = 0;
        if (!strncmp(p, "abs", 3)) event(TABLET, 3, *axis == 'y', (int32_t)(atol(value) * 65535 / 32767));
        else if (!strncmp(p, "rel", 3)) event(MOUSE, 2, *axis == 'y', atoi(value));
        else if (!strncmp(p, "btn", 3)) {
            const char *b = after(p, "\"button\":\"");
            int on = *down == 't';
            if (tablet) d = TABLET;             /* QEMU gives a button to the pointer it moves */
            if (!strncmp(b, "wheel-", 6)) found = 1, event(d, 2, 8, !on ? 0 : b[6] == 'u' ? 1 : -1);
            for (size_t i = 0; !found && i < sizeof buttons / sizeof buttons[0]; i++)
                if (!strncmp(b, buttons[i].name, strlen(buttons[i].name))) found = 1, event(d, 1, buttons[i].code, on);
            must(found, "an unknown button");
        } else {
            const char *q = after(p, "\"qcode\",\"data\":\"");
            for (size_t i = 0; q && !found && i < sizeof keys / sizeof keys[0]; i++)
                if (!strncmp(q, keys[i].name, strlen(keys[i].name)) && q[strlen(keys[i].name)] == '"') found = 1, event(d, 1, keys[i].code, *down == 't');
            must(found, "an unknown key");
        }
        used[d] = 1;
    }
    for (int d = 0; d < 3; d++)
        if (used[d]) event(d, 0, 0, 0);
    turn();
}
static void step(const char *name) {
    char head[40];
    snprintf(head, sizeof head, "\n[%s]\n", name);
    const char *s = strstr(script, head);
    must(s != NULL, "no such step in the script");
    for (s += strlen(head); *s && !(*s == '[' && s[1] != '{'); s = strchr(s, '\n') + 1) {
        if (!strncmp(s, "sleep ", 6)) {
            for (double t = atof(s + 6); t > 0; t -= 0.01) {
                fake.now += 10000000;
                turn();
            }
        } else if (!strncmp(s, "type ", 5)) type(s + 5);
        else if (*s == '[') events(s);
    }
}
static void say(const char *line) { fprintf(told, "%s\n", line); }

static double us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static int32_t way[2], life;
static void serve(int w, int h) {
    fake_reset(w, h);
    fake.sleeps = 1;
    fake.ninputs = 3;
    sys_channel_create(way);
    life = fake_pipe();
    must(ws_open(&ws, &fake_sys, way[0], life) == WS_OK, "no server");
    fake.turn = turn;
}
static void over(void) {
    turn();
    ws_close(&ws);
    sys_close(way[0]);
    sys_close(way[1]);
    sys_close(life);
    must(!fake_left(), "something was not given back");
    fake_reset(0, 0);
}

int main(int argc, char **argv) {
    int w = argc == 5 ? atoi(argv[1]) : 0, h = argc == 5 ? atoi(argv[2]) : 0;
    if (w < WINHELLO_W || h < WINHELLO_H || w > 4096 || h > 4096) {
        fprintf(stderr, "usage: ws_replay WIDTH HEIGHT OUT-DIR SCRIPT\n");
        return 2;
    }
    dir = argv[3];
    FILE *f = fopen(argv[4], "rb");
    must(f && fread(script, 1, sizeof script - 1, f) > 0 && !fclose(f), "can't read the script");
    serve(w, h);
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
    over();
    static const char *const which[] = { "input", "mouse", "type" };
    static const struct wintest_io io = { step, say, frame };
    for (int i = 0; i < 3; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.log", dir, which[i]);
        must((told = fopen(path, "w")) != NULL, "can't write the log");
        tablet = i != 1;
        serve(w, h);
        int r = wintest_input(way[1], which[i], &io);
        if (r) fprintf(stderr, "%s: %d\n", which[i], r);
        must(!r && !fclose(told), "the pointer and the keyboard");
        over();
    }
    return 0;
}
