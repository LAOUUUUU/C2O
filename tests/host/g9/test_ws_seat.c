/* The pointer and the keyboard (user/winserver/seat.c, keymap.c, cursor.c, and their
 * lines in main.c), through the real server: devices with events, programs that get
 * packets. First each rule by itself, then 200,000 random events and changes of the
 * windows against a model that says who has to hear of what. An argument sets how
 * many. Our own code. */
#include <stdarg.h>
#include "ws_prog.h"
#include "input.h"
#include "seat.h"

#define MS 1000000ull
#define KBD 0
#define MOUSE 1
#define TABLET 2
#define KBD2 3
#define RIGHT_BTN 0x111

/* ---- devices ---- */
static void ev(int dev, uint16_t type, uint16_t code, int32_t value) {
    fake_event(dev, (struct ws_input){ .time = fake.now, .device = (uint16_t)dev, .type = type, .code = code, .value = value });
}
static void sync_(int dev) { ev(dev, 0, 0, 0); }
static void dropped(int dev) { fake_event(dev, (struct ws_input){ .time = fake.now, .dropped = 1 }); }
static void key(int code, int value) { ev(KBD, 1, (uint16_t)code, value); sync_(KBD); }
static void tap(int code) { key(code, 1); key(code, 0); }
static void button(int code, int value) { ev(MOUSE, 1, (uint16_t)code, value); sync_(MOUSE); }
static void by(int32_t dx, int32_t dy) { ev(MOUSE, 2, 0, dx); ev(MOUSE, 2, 1, dy); sync_(MOUSE); }
/* The tablet's number for a pixel, as QEMU and the kernel round it. */
static int32_t abs_of(int32_t px, int32_t size) { return (int32_t)((int64_t)(px * 32767 / size) * 65535 / 32767); }
static void to(int32_t x, int32_t y) {
    ev(TABLET, 3, 0, abs_of(x, fake.w));
    ev(TABLET, 3, 1, abs_of(y, fake.h));
    sync_(TABLET);
}

/* ---- what a program hears ---- */
static uint32_t serial_of[8];          /* the last serial, by pid % 8 */
/* And its last presses and keys: what the model knows of them. */
static struct { uint32_t serial[16], n, press[9]; uint64_t time[16]; } acts[8];
static void acted(int pid, uint32_t serial) {
    acts[pid % 8].serial[acts[pid % 8].n % 16] = serial;
    acts[pid % 8].time[acts[pid % 8].n++ % 16] = fake.now;
}
static struct { uint32_t press, key, enter; } last;      /* the last serials of each kind */
static int with_times;                 /* heard() says of each event when it was, as "~ns" */
static uint64_t last_time;             /* the last pointer event's */
/* p's input events since the last call, as one line. Serials only go up. */
static const char *heard(struct prog *p) {
    static char line[1 << 16];
    size_t n = 0;
    int32_t fds[WIN_PACKET_FDS];
    line[0] = 0;
    for (;;) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)p->in, sizeof p->in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        long r = sys_channel_read(p->ch, &m, 0);
        if (r == C2O_EPIPE) snprintf(line + n, sizeof line - n, "CLOSED ");
        if (r) return line;
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, p->in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        while (win_next(&rd, &rec) == WIN_C_OK) {
            const union win_fixed *f = &rec.f;
            char *at = line + n;
            size_t left = sizeof line - n;
            uint32_t serial = 0;
            uint64_t time = 0;
            int k = 0;
            if (left < 200) abort();
#define U(v) ((double)(v) / WIN_FX)
            switch (rec.op) {
            case WIN_FOCUS:
                serial = f->focus.serial;
                k = snprintf(at, left, "%s%u:%x ", f->focus.in ? "in" : "out", f->focus.surface, f->focus.mods);
                break;
            case WIN_POINTER:
                serial = f->pointer.serial;
                time = f->pointer.time;
                if (f->pointer.what == WIN_PTR_ENTER) last.enter = serial;
                k = snprintf(at, left, "%s%u@%g,%g:%x ", f->pointer.what == WIN_PTR_ENTER ? "enter" : f->pointer.what == WIN_PTR_MOVE ? "move" : "leave",
                             f->pointer.surface, U(f->pointer.x), U(f->pointer.y), f->pointer.buttons);
                break;
            case WIN_BUTTON:
                serial = f->button.serial;
                time = f->button.time;
                if (f->button.down) last.press = serial, acted(p->pid, serial), acts[p->pid % 8].press[f->button.button] = serial;
                k = snprintf(at, left, "%s%u#%ux%u@%g,%g:%x ", f->button.down ? "press" : "release", f->button.surface, f->button.button,
                             f->button.clicks, U(f->button.x), U(f->button.y), f->button.mods);
                break;
            case WIN_SCROLL:
                serial = f->scroll.serial;
                time = f->scroll.time;
                CHECK(f->scroll.phase == WIN_SCROLL_WHEEL && !f->scroll.inverted);
                k = snprintf(at, left, "wheel%u(%d,%d)=%g,%g:%x ", f->scroll.surface, f->scroll.steps_x, f->scroll.steps_y,
                             U(f->scroll.dx), U(f->scroll.dy), f->scroll.mods);
                break;
            case WIN_KEY:
                serial = f->key.serial;
                time = f->key.time;
                if (f->key.state == WIN_KEY_DOWN) last.key = serial, acted(p->pid, serial);
                CHECK(f->key.sym_latin == f->key.sym);
                k = snprintf(at, left, "%s%u#%u'%.*s'%c%c:%x ", f->key.state == WIN_KEY_DOWN ? "down" : f->key.state == WIN_KEY_UP ? "up" : "again",
                             f->key.surface, f->key.code, (int)f->key.text_len, (const char *)rec.tail,
                             f->key.sym ? (int)f->key.sym : '~', f->key.sym_shift ? (int)f->key.sym_shift : '~', f->key.mods);
                break;
            case WIN_MODIFIERS:
                serial = f->modifiers.serial;
                k = snprintf(at, left, "mods%u:%x ", f->modifiers.surface, f->modifiers.mods);
                break;
            case WIN_CAPTURE_LOST: k = snprintf(at, left, "lost%u ", f->id.id); break;
            case WIN_FATAL: k = snprintf(at, left, "FATAL%u ", f->fatal.code); break;
            }
            n += (size_t)k;
            if (time && rec.op != WIN_KEY) last_time = time;
            if (time && with_times) n += (size_t)snprintf(line + n, sizeof line - n, "~%llu ", (unsigned long long)time);
            if (serial) {
                CHECK(serial > serial_of[p->pid % 8]);
                serial_of[p->pid % 8] = serial;
            }
        }
        for (uint64_t i = 0; i < m.nfds; i++) sys_close(fds[i]);
    }
}
#define HEARS(p, want) do { CHECK(turn()); CHECK_STR(heard(p), want); } while (0)
#define ALSO(p, want) CHECK_STR(heard(p), want)

/* ---- two programs side by side: A's window 1 at 20,10, B's at 100,30; 60x40 each ---- */
static void put_at(struct prog *p, uint32_t s, int32_t x, int32_t y) {
    PUT(p, WIN_WINDOW_PLACE, window_place, .surface = s, .what = WIN_PLACE_POS, .r = { x * WIN_FX, y * WIN_FX, 0, 0 });
}
static void show_at(struct prog *p, uint32_t s, uint32_t w, uint32_t h, int32_t x, int32_t y) {
    window(p, s);
    picture(p, s, w, h);
    put_at(p, s, x, y);
    attach(p, s, s);
    commit(p, s);
}
static void two(void) {
    up_with(4, W, H);
    __builtin_memset(serial_of, 0, sizeof serial_of);
    in(&A, 101);
    in(&B, 102);
    show_at(&A, 1, 60, 40, 20, 10);
    go(&A);
    if (!only_keys) {
        HEARS(&A, "");                          /* there is a pointer: nobody types before a press */
        seat_focus(&ws, &ws.client[0]->surface[0]);
    }
    HEARS(&A, "in1:0 ");
    show_at(&B, 1, 60, 40, 100, 30);
    go(&B);
    HEARS(&B, "");
}
static void two_down(void) {
    end(&A);
    end(&B);
    CHECK(turn());
    down();
}
static const struct win_state *page(int i) { return ws.client[i]->state; }     /* A is 0, B 1 */

/* ---- the pointer ---- */
static void test_pointer(void) {
    two();
    CHECK(shows((const struct want[]){ { 1, 20, 10, 60, 40 }, { 1, 100, 30, 60, 40 } }, 2));      /* and no pointer: none was used */
    to(25, 13);
    HEARS(&A, "enter1@5,3:0 ");
    CHECK(page(0)->flags == (WIN_STATE_POINTER | WIN_STATE_FOCUSED) && page(0)->x == 25 * WIN_FX && page(0)->y == 13 * WIN_FX);
    CHECK(page(0)->pointer_surface == 1 && page(1)->seq == 0);     /* B knows nothing */
    uint32_t seq = page(0)->seq;
    HEARS(&A, "");
    CHECK(page(0)->seq == seq && !(seq & 1));   /* it moves only with news */
    by(1, -1);
    by(2, -1);
    HEARS(&A, "move1@8,1:0 ");                  /* one for a turn */
    by(-9, 0);                                  /* off its left edge by one */
    HEARS(&A, "leave1@8,1:0 ");                 /* the last place it was told: where it went is not its business */
    CHECK(page(0)->flags == WIN_STATE_FOCUSED && !page(0)->x && !page(0)->y && !page(0)->pointer_surface);
    by(1, 0);
    HEARS(&A, "enter1@0,1:0 ");
    to(159, 69);                                /* B's last pixel */
    HEARS(&A, "leave1@0,1:0 ");
    ALSO(&B, "enter1@59,39:0 ");
    CHECK(page(1)->flags == WIN_STATE_POINTER && !page(1)->keys[0] && page(1)->focus_surface == 0);
    by(1, 0);
    HEARS(&B, "leave1@59,39:0 ");
    by(-1000000, -1000000);                     /* it stays on the screen */
    CHECK(turn() && ws.seat->x == 0 && ws.seat->y == 0);
    by(INT32_MAX, INT32_MAX);
    CHECK(turn() && ws.seat->x == W - 1 && ws.seat->y == H - 1);
    ev(TABLET, 3, 0, 65535);                    /* the last pixel both ways */
    ev(TABLET, 3, 1, 0);
    sync_(TABLET);
    CHECK(turn() && ws.seat->x == W - 1 && ws.seat->y == 0);
    for (int32_t x = 0; x < W; x++) {
        to(x, 100);
        CHECK(turn() && ws.seat->x == x);
    }
    to(50, 100);
    CHECK(turn());
    ev(TABLET, 3, 0, 70000);                    /* nonsense */
    ev(TABLET, 3, 1, -1);
    ev(TABLET, 3, 7, 3);
    ev(TABLET, 9, 0, 3);
    sync_(TABLET);
    CHECK(turn() && ws.seat->x == 50 && ws.seat->y == 100);

    /* A window that moves, comes or goes under a pointer that rests. */
    to(110, 50);
    HEARS(&B, "enter1@10,20:0 ");
    put_at(&B, 1, 105, 30);
    go(&B);
    HEARS(&B, "move1@5,20:0 ");
    put_at(&A, 1, 90, 30);                      /* under B's: nothing changes */
    go(&A);
    HEARS(&A, "");
    ALSO(&B, "");
    PUT(&A, WIN_WINDOW_ORDER, window_order, .surface = 1);
    go(&A);
    HEARS(&A, "enter1@20,20:0 ");
    ALSO(&B, "leave1@5,20:0 ");
    /* What isn't in the input area isn't there. */
    struct win_rect r = { 0, 0, 20 * WIN_FX, 40 * WIN_FX };
    CHECK(!win_put(&A.w, WIN_INPUT_AREA, &(struct win_rects){ .surface = 1, .count = 1 }, &(struct win_piece){ &r, sizeof r }, 1, 0, 0));
    commit(&A, 1);
    go(&A);
    HEARS(&A, "leave1@20,20:0 ");
    ALSO(&B, "enter1@5,20:0 ");
    PUT(&B, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&B);
    HEARS(&B, "");                              /* its id names nothing any more */
    CHECK(page(1)->flags == 0 && !page(1)->x);
    two_down();

    /* The first thing a tablet says may be where the pointer is anyway. */
    two();
    to(W / 2, H / 2);
    CHECK(turn() && ws.seat->seen && !box_empty(ws.seat->cursor.at));
    /* Places left of a window at a scale where they aren't whole: rounded down, as the others. */
    ws.scene.scale = 384;
    to(30, 20);
    HEARS(&A, "enter1@6.66406,6.66406:0 ");
    button(BTN_LEFT, 1);
    to(19, 9);
    HEARS(&A, "press1#1x1@6.66406,6.66406:0 move1@-0.667969,-0.667969:2 ");
    button(BTN_LEFT, 0);
    HEARS(&A, "release1#1x1@-0.667969,-0.667969:0 leave1@-0.667969,-0.667969:0 ");
    two_down();
}

/* ---- buttons ---- */
static void test_buttons(void) {
    two();
    to(110, 40);
    HEARS(&B, "enter1@10,10:0 ");
    button(BTN_LEFT, 1);
    HEARS(&B, "in1:0 press1#1x1@10,10:0 ");     /* the keyboard follows the press */
    ALSO(&A, "out1:0 ");
    CHECK(page(1)->buttons == 1u << WIN_BTN_LEFT && page(1)->flags == 3 && page(0)->seq && !page(0)->flags);
    to(30, 20);                                 /* over A's: still B's while it is held */
    HEARS(&B, "move1@-70,-10:2 ");
    ALSO(&A, "");
    CHECK(turn() && turn());                    /* nothing left to look at */
    button(RIGHT_BTN, 1);
    HEARS(&B, "press1#2x1@-70,-10:0 ");         /* A keeps no focus from that */
    CHECK(page(1)->buttons == (1u << WIN_BTN_LEFT | 1u << WIN_BTN_RIGHT));
    ALSO(&A, "");
    CHECK(seat_focused(&ws)->client->pid == 102);
    button(BTN_LEFT, 0);
    HEARS(&B, "release1#1x1@-70,-10:0 ");
    button(RIGHT_BTN, 0);
    HEARS(&B, "release1#2x1@-70,-10:0 leave1@-70,-10:0 ");
    ALSO(&A, "enter1@10,10:0 ");
    /* A press on the desktop is nobody's, nor is what the pointer then passes. */
    to(5, 5);
    HEARS(&A, "leave1@10,10:0 ");
    button(BTN_LEFT, 1);
    to(30, 20);
    HEARS(&A, "");
    CHECK(seat_focused(&ws)->client->pid == 102);
    button(BTN_LEFT, 0);
    HEARS(&A, "enter1@10,10:0 ");
    /* A press and a move in one turn: the press is where the pointer was. */
    button(BTN_LEFT, 1);
    by(100, 0);
    button(BTN_LEFT, 0);
    HEARS(&A, "in1:0 press1#1x1@10,10:0 move1@110,10:2 release1#1x1@110,10:0 leave1@110,10:0 ");
    two_down();
}

/* One turn takes the devices one after the other: the mouse's events here are all its
 * own, in order. */
static void test_order_in_a_turn(void) {
    two();
    to(30, 20);
    HEARS(&A, "enter1@10,10:0 ");
    button(BTN_LEFT, 1);
    by(100, 0);
    button(BTN_LEFT, 0);
    by(0, 100);
    HEARS(&A, "press1#1x1@10,10:0 move1@110,10:2 release1#1x1@110,10:0 leave1@110,10:0 ");
    ALSO(&B, "");
    /* A move without its SYNC happens with the press, and one without either waits. */
    to(30, 20);
    HEARS(&A, "enter1@10,10:0 ");
    ev(MOUSE, 2, 0, 5);
    HEARS(&A, "");
    ev(MOUSE, 1, BTN_LEFT, 1);
    HEARS(&A, "move1@15,10:0 press1#1x1@15,10:0 ");
    /* The window it is held on goes: nobody hears of the rest. */
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&A);
    to(110, 40);
    HEARS(&A, "");
    ALSO(&B, "");                               /* nobody pressed on it: it doesn't get the keyboard */
    button(RIGHT_BTN, 1);
    button(BTN_LEFT, 0);
    HEARS(&B, "");
    button(RIGHT_BTN, 0);
    HEARS(&B, "enter1@10,10:0 ");
    two_down();
}

static void click_at(int32_t x, int32_t y, int code, const char *want) {
    to(x, y);
    CHECK(turn());
    heard(&A);
    button(code, 1);
    button(code, 0);
    CHECK(turn());
    const char *l = heard(&A), *n = strchr(l, 'x');
    CHECK(n != NULL);
    CHECK(n && !strncmp(n + 1, want, strlen(want)) && strstr(n + 1, "release") && !strncmp(strchr(n + 1, 'x') + 1, want, strlen(want)));
}
static void test_clicks(void) {
    two();
    click_at(30, 20, BTN_LEFT, "1@");
    fake.now += 400 * MS;
    click_at(34, 16, BTN_LEFT, "2@");           /* as late and as far off as may be */
    click_at(30, 20, BTN_LEFT, "3@");
    fake.now += 401 * MS;
    click_at(30, 20, BTN_LEFT, "1@");
    click_at(35, 20, BTN_LEFT, "1@");           /* 5 units off */
    click_at(35, 25, BTN_LEFT, "1@");
    click_at(35, 25, RIGHT_BTN, "1@");
    click_at(35, 25, BTN_LEFT, "1@");           /* another button came between */
    click_at(35, 25, BTN_LEFT, "2@");
    window(&A, 2);                              /* another window there */
    attach(&A, 2, 1);
    commit(&A, 2);
    put_at(&A, 2, 20, 10);
    go(&A);
    CHECK(turn());
    click_at(35, 25, BTN_LEFT, "1@");
    click_at(35, 25, BTN_LEFT, "2@");
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 2);
    go(&A);
    CHECK(turn());
    window(&A, 3);                              /* a new one, perhaps in the same place in memory */
    attach(&A, 3, 1);
    commit(&A, 3);
    put_at(&A, 3, 20, 10);
    go(&A);
    CHECK(turn());
    click_at(35, 25, BTN_LEFT, "1@");
    two_down();
}

static void test_wheel(void) {
    two();
    to(110, 40);
    CHECK(turn());
    heard(&B);
    ev(MOUSE, 2, 8, 1);                         /* away from the hand: up */
    sync_(MOUSE);
    HEARS(&B, "wheel1(0,-120)=0,-48:0 ");       /* the keyboard is A's, the wheel is where the pointer is */
    ALSO(&A, "");
    ev(MOUSE, 2, 8, -1);
    ev(MOUSE, 2, 11, -30);                      /* the same in 1/120: it counts once */
    ev(MOUSE, 2, 6, 2);
    ev(MOUSE, 1, 0x150, 1);                     /* QEMU's button for a notch: none of ours */
    ev(MOUSE, 1, 0x150, 0);
    sync_(MOUSE);
    HEARS(&B, "wheel1(240,30)=96,12:0 ");
    ev(MOUSE, 2, 12, 7);
    HEARS(&B, "");
    sync_(MOUSE);
    HEARS(&B, "wheel1(7,0)=2.79688,0:0 ");
    ev(MOUSE, 2, 8, INT32_MIN);
    ev(MOUSE, 2, 8, INT32_MIN);
    sync_(MOUSE);
    HEARS(&B, "wheel1(0,12000)=0,4800:0 ");
    key(KEY_LEFTSHIFT, 1);
    CHECK(turn());
    ev(MOUSE, 2, 8, -1);
    sync_(MOUSE);
    HEARS(&B, "wheel1(0,120)=0,48:0 ");         /* no word of the Shift: the keyboard is A's */
    /* While a button is held it is the holder's; on the desktop nobody's. */
    button(BTN_LEFT, 1);
    to(30, 20);
    CHECK(turn());
    heard(&A), heard(&B);
    ev(MOUSE, 2, 8, -1);
    sync_(MOUSE);
    HEARS(&B, "wheel1(0,120)=0,48:1 ");
    button(BTN_LEFT, 0);
    to(5, 5);
    CHECK(turn());
    heard(&A), heard(&B);
    ev(MOUSE, 2, 8, -1);
    sync_(MOUSE);
    HEARS(&A, "");
    ALSO(&B, "");
    two_down();
}

/* ---- the keyboard ---- */
static void test_keys(void) {
    two();
    tap(KEY_A);
    HEARS(&A, "down1#30'a'aA:0 up1#30''aA:0 ");
    ALSO(&B, "");
    key(KEY_LEFTSHIFT, 1);
    HEARS(&A, "down1#42''~~:1 mods1:1 ");
    key(KEY_RIGHTSHIFT, 1);
    HEARS(&A, "down1#54''~~:1 ");
    key(KEY_LEFTSHIFT, 0);
    HEARS(&A, "up1#42''~~:1 ");
    tap(KEY_1);
    HEARS(&A, "down1#2'!'1!:1 up1#2''1!:1 ");
    key(KEY_RIGHTSHIFT, 0);
    HEARS(&A, "up1#54''~~:0 mods1:0 ");
    key(KEY_CAPSLOCK, 1);
    HEARS(&A, "down1#58''~~:10 mods1:10 ");
    key(KEY_CAPSLOCK, 0);
    tap(KEY_A);
    tap(KEY_1);
    HEARS(&A, "up1#58''~~:10 down1#30'A'aA:10 up1#30''aA:10 down1#2'1'1!:10 up1#2''1!:10 ");
    tap(KEY_CAPSLOCK);
    CHECK(turn());
    heard(&A);
    /* Shortcuts type nothing. */
    int mod[][2] = { { KEY_LEFTCTRL, 2 }, { KEY_RIGHTALT, 4 }, { KEY_LEFTMETA, 8 } };
    for (int i = 0; i < 3; i++) {
        char want[80];
        key(mod[i][0], 1);
        CHECK(turn());
        heard(&A);
        tap(KEY_Q);
        snprintf(want, sizeof want, "down1#16''qQ:%x up1#16''qQ:%x ", mod[i][1], mod[i][1]);
        HEARS(&A, want);
        key(mod[i][0], 0);
        CHECK(turn());
        heard(&A);
    }
    tap(KEY_ENTER);
    HEARS(&A, "down1#28''~~:0 up1#28''~~:0 ");
    tap(71);                                    /* the keypad's 7, without and with Num Lock */
    HEARS(&A, "down1#71''~~:0 up1#71''~~:0 ");
    tap(KEY_NUMLOCK);
    CHECK(turn());
    heard(&A);
    tap(71);
    HEARS(&A, "down1#71'7'77:20 up1#71''77:20 ");
    /* The state page has the keys it was told of, for A alone. */
    key(KEY_Q, 1);
    HEARS(&A, "down1#16'q'qQ:20 ");
    CHECK(page(0)->keys[2] == 1 && page(0)->mods == WIN_MOD_NUM && page(0)->focus_surface == 1);
    CHECK(page(1)->seq == 0);
    /* One key on two keyboards is one key. */
    ev(KBD2, 1, KEY_Q, 1);
    sync_(KBD2);
    HEARS(&A, "");
    key(KEY_Q, 0);
    HEARS(&A, "");
    ev(KBD2, 1, KEY_Q, 0);
    HEARS(&A, "up1#16''qQ:20 ");
    /* What it says twice, its own repeats, and what no keyboard has. */
    key(KEY_Q, 0);
    key(KEY_Q, 2);
    key(KEY_Q, 7);
    key(BTN_TOUCH, 1);
    key(0x300, 1);
    key(0xffff, 1);
    HEARS(&A, "");
    key(0x2ff, 1);
    HEARS(&A, "down1#767''~~:20 ");
    two_down();
}

/* Every character a key types is the console's (kernel/drivers/input_core.cpp, which was
 * compared with QEMU's keys), whatever is held. */
int input_key_char(uint16_t code, uint32_t mods, uint32_t leds);
static void test_keymap(void) {
    int types = 0;
    for (uint32_t code = 0; code < KEY_CODES; code++)
        for (uint32_t mods = 0; mods < 64; mods++) {
            int c = input_key_char((uint16_t)code, (mods & WIN_MOD_SHIFT ? INPUT_MOD_LSHIFT : 0) | (mods & WIN_MOD_CTRL ? INPUT_MOD_LCTRL : 0) |
                                   (mods & WIN_MOD_ALT ? INPUT_MOD_LALT : 0),
                                   (mods & WIN_MOD_CAPS ? INPUT_LED_CAPS : 0) | (mods & WIN_MOD_NUM ? INPUT_LED_NUM : 0));
            struct keymap_key k = keymap_us(code, mods);
            if (code == 86) c = mods & WIN_MOD_SHIFT ? '|' : '\\';     /* the console doesn't have that key */
            if (c < ' ' || c > '~' || (mods & (WIN_MOD_CTRL | WIN_MOD_ALT | WIN_MOD_SUPER))) c = 0;
            CHECK(k.types == (uint32_t)c);
            CHECK(k.sym == keymap_us(code, mods & WIN_MOD_NUM).types && k.sym_shift == keymap_us(code, (mods & WIN_MOD_NUM) | WIN_MOD_SHIFT).types);
            types += c != 0;
        }
    CHECK(types > 400);
}

static void test_repeat(void) {
    two();
    key(KEY_A, 1);
    HEARS(&A, "down1#30'a'aA:0 ");
    CHECK(turn() && fake.deadline == ws.now + 400 * MS - (ws.now - fake.now));
    fake.now += 399 * MS;
    HEARS(&A, "");
    fake.now += 1 * MS;
    HEARS(&A, "again1#30'a'aA:0 ");
    fake.now += 32 * MS;
    HEARS(&A, "");
    fake.now += 1 * MS;
    HEARS(&A, "again1#30'a'aA:0 ");
    fake.now += 3000 * MS;                      /* however late: one */
    HEARS(&A, "again1#30'a'aA:0 ");
    HEARS(&A, "");
    key(KEY_LEFTSHIFT, 1);                      /* goes on, with what it types now */
    CHECK(turn());
    heard(&A);
    fake.now += 33 * MS;
    HEARS(&A, "again1#30'A'aA:1 ");
    key(KEY_Q, 1);                              /* the last key repeats */
    CHECK(turn());
    heard(&A);
    fake.now += 400 * MS;
    HEARS(&A, "again1#16'Q'qQ:1 ");
    key(KEY_A, 0);
    CHECK(turn());
    heard(&A);
    fake.now += 400 * MS;
    HEARS(&A, "again1#16'Q'qQ:1 ");
    key(KEY_Q, 0);
    CHECK(turn());
    heard(&A);
    fake.now += 4000 * MS;
    HEARS(&A, "");
    CHECK(turn() && fake.deadline == WS_NEVER);
    /* Neither a modifier nor a lock, nor a key for a program that reads nothing. */
    key(KEY_CAPSLOCK, 1);
    CHECK(turn());
    heard(&A);
    fake.now += 4000 * MS;
    HEARS(&A, "");
    key(KEY_A, 1);
    for (int i = 0; i < 3000; i++) {
        fake.now += 33 * MS;
        CHECK(turn());
    }
    CHECK(ws.nclients == 2 && fake_queued(A.ch) == C2O_CHAN_QUEUE_MSGS);
    two_down();
}

/* ---- the focus ---- */
static void click_window(int32_t x, int32_t y) {
    to(x, y);
    CHECK(turn());
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
}
static void test_focus(void) {
    two();
    key(KEY_LEFTSHIFT, 1);
    key(KEY_A, 1);
    CHECK(turn());
    heard(&A);
    click_window(110, 40);
    ALSO(&A, "out1:0 ");                        /* that means every key is up: no UPs */
    ALSO(&B, "enter1@10,10:0 in1:1 press1#1x1@10,10:1 release1#1x1@10,10:1 ");
    for (int i = 0; i < 12; i++) CHECK(!page(0)->keys[i] && !page(1)->keys[i]);
    CHECK(page(0)->mods == 0 && page(1)->mods == WIN_MOD_SHIFT);
    /* The key still held repeats for nobody, and its end is nobody's. */
    fake.now += 1000 * MS;
    HEARS(&B, "");
    key(KEY_A, 0);
    HEARS(&B, "");
    key(KEY_A, 1);
    HEARS(&B, "down1#30'A'aA:1 ");
    key(KEY_LEFTSHIFT, 0);
    HEARS(&B, "mods1:0 ");
    ALSO(&A, "");
    /* A window that says it never takes the keyboard. */
    PUT(&A, WIN_WINDOW_SET, window_set, .surface = 1, .what = WIN_SET_FLAGS, .flags = WIN_F_NO_FOCUS);
    go(&A);
    click_window(30, 20);
    CHECK(seat_focused(&ws)->client->pid == 102);
    ALSO(&A, "enter1@10,10:0 press1#1x1@10,10:0 release1#1x1@10,10:0 ");
    ALSO(&B, "leave1@10,10:0 ");
    /* One that isn't on the screen any more has no keyboard; the topmost that may gets it. */
    attach(&B, 1, 0);
    commit(&B, 1);
    go(&B);
    HEARS(&B, "out1:0 ");
    CHECK(!seat_focused(&ws));
    tap(KEY_Q);
    HEARS(&A, "");
    ALSO(&B, "");
    PUT(&A, WIN_WINDOW_SET, window_set, .surface = 1, .what = WIN_SET_FLAGS);
    go(&A);
    HEARS(&A, "");                              /* nobody chose it */
    click_window(30, 20);
    CHECK(seat_focused(&ws)->client->pid == 101);
    /* A program that ends. */
    end(&A);
    attach(&B, 1, 1);
    commit(&B, 1);
    go(&B);
    HEARS(&B, "");
    CHECK(ws.nclients == 1 && !seat_focused(&ws));
    begin(&A, 101);
    two_down();
}

/* ---- what goes wrong with devices ---- */
static void test_devices(void) {
    two();
    key(KEY_LEFTCTRL, 1);
    ev(KBD2, 1, KEY_A, 1);
    CHECK(turn());
    heard(&A);
    /* Events were lost: nothing of that keyboard is down any more, and the lights are
     * looked up. The other devices keep theirs. */
    fake.locks = WIN_MOD_CAPS;
    dropped(KBD);
    HEARS(&A, "up1#29''~~:0 mods1:0 mods1:10 ");
    key(KEY_LEFTCTRL, 0);                       /* late */
    HEARS(&A, "");
    fake_unplug(KBD2);
    HEARS(&A, "up1#30''aA:10 ");
    int32_t n = fake.waited;
    CHECK(turn() && fake.waited == n - 1);      /* nobody waits for it any more: it would never be quiet */
    /* A mouse that goes with its button down; and one whose move was cut in two. */
    to(30, 20);
    CHECK(turn());
    heard(&A);
    button(BTN_LEFT, 1);
    HEARS(&A, "press1#1x1@10,10:10 ");
    ev(MOUSE, 2, 0, 50);
    ev(MOUSE, 2, 8, 1);
    dropped(MOUSE);
    HEARS(&A, "release1#1x1@10,10:10 ");
    button(BTN_LEFT, 1);
    ev(MOUSE, 2, 0, 5);
    fake_unplug(MOUSE);
    HEARS(&A, "press1#1x2@10,10:10 release1#1x2@10,10:10 ");   /* seen once all it had is read */
    fake_unplug(TABLET);
    CHECK(turn() && turn());
    CHECK(ws.seat->dev[TABLET].fd == -1 && ws.nclients == 2);
    two_down();

    /* More than one turn takes. */
    two();
    by(-1000, 0);
    CHECK(turn());
    for (int i = 0; i < 300; i++) by(1, 0);
    CHECK(turn() && ws.seat->x == SEAT_ROUNDS * SEAT_AT_ONCE / 3);
    CHECK(turn() && ws.seat->x == 300);
    /* The lights as they are at the start. */
    two_down();
    fake_reset(W, H);
    int32_t e[2];
    sys_channel_create(e);
    life = fake_pipe();
    fake.ninputs = 1;
    fake.locks = WIN_MOD_NUM;
    CHECK(ws_open(&ws, &fake_sys, e[0], life) == WS_OK && turn() && ws.seat->mods == WIN_MOD_NUM);
    way = e[1];
    down();
    /* Nobody would notice that the loop hangs: then it doesn't start. */
    fake_reset(W, H);
    sys_channel_create(e);
    life = fake_pipe();
    fake.ninputs = 2;
    fake.no_watch = 1;
    CHECK(ws_open(&ws, &fake_sys, e[0], life) == WS_BAD && !ws.seat->ndev);
    fake.ninputs = 0;
    way = e[1];
    down();
}

/* ---- the way out ---- */
static void test_leaving(void) {
    two();
    key(KEY_LEFTCTRL, 1);
    key(KEY_RIGHTALT, 1);
    CHECK(turn());
    heard(&A);
    key(KEY_BACKSPACE, 1);
    HEARS(&A, "");                              /* no program hears of it */
    CHECK(turn() && fake.deadline <= ws.now + 1000 * MS && fake.deadline > ws.now + 999 * MS);
    fake.now += 999 * MS;
    CHECK(turn());
    key(KEY_BACKSPACE, 0);
    fake.now += 1 * MS;
    HEARS(&A, "");                              /* let go in time */
    fake.now += 5000 * MS;
    CHECK(turn());
    /* Letting go of one of the others, or a keyboard that loses events or goes. */
    for (int i = 0; i < 3; i++) {
        key(KEY_BACKSPACE, 1);
        CHECK(turn());
        if (i == 0) key(KEY_RIGHTALT, 0);
        if (i == 1) key(KEY_LEFTCTRL, 0);
        if (i == 2) dropped(KBD);
        fake.now += 5000 * MS;
        CHECK(turn());
        key(KEY_BACKSPACE, 0);
        key(KEY_LEFTCTRL, 1);
        key(KEY_RIGHTALT, 1);
        CHECK(turn());
    }
    heard(&A);
    /* Without Ctrl or Alt it is a key like others. */
    key(KEY_RIGHTALT, 0);
    CHECK(turn());
    heard(&A);
    tap(KEY_BACKSPACE);
    HEARS(&A, "down1#14''~~:2 up1#14''~~:2 ");
    /* Held for a second, whoever has the pointer and however busy programs are. */
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    CHECK(turn());
    PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 1, .serial = 1, .on = 1);
    go(&A);
    key(KEY_LEFTALT, 1);
    CHECK(turn());
    ev(KBD2, 1, KEY_BACKSPACE, 1);              /* on another keyboard even */
    CHECK(turn());
    fake.now += 1000 * MS;
    fake.clock_step = (int)(3 * MS);            /* each turn runs out of time */
    CHECK(!turn() && ws.stop == SEAT_LEFT);
    fake.clock_step = 0;
    ws.stop = 0;
    ws.seat->leave_at = 0;
    two_down();
}

/* ---- capture ---- */
static void capture(struct prog *p, uint32_t s, uint32_t serial, uint32_t on) {
    PUT(p, WIN_POINTER_CAPTURE, serial_req, .id = s, .serial = serial, .on = on);
    go(p);
}
static void test_capture(void) {
    two();
    to(30, 20);
    CHECK(turn());
    heard(&A);
    capture(&A, 1, last.enter, 1);              /* being entered isn't the user's doing */
    CHECK(turn() && !ws.seat->capture);
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    uint32_t s = last.press;
    capture(&A, 1, s + 100, 1);
    CHECK(turn() && !ws.seat->capture);
    capture(&B, 1, s, 1);                       /* B has had nothing */
    CHECK(turn() && !ws.seat->capture);
    fake.now += 2000 * MS;
    capture(&A, 1, s, 1);
    CHECK(turn() && !ws.seat->capture);         /* too long ago */
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    fake.now += 1999 * MS;
    capture(&A, 1, last.press, 1);
    CHECK(turn() && ws.seat->capture);
    to(110, 40);                                /* over B's */
    HEARS(&A, "move1@90,30:0 ");
    ALSO(&B, "");
    CHECK(page(0)->flags & WIN_STATE_POINTER && !page(1)->flags);
    capture(&A, 1, last.press, 0);
    HEARS(&A, "leave1@90,30:0 ");               /* it asked: nothing was lost */
    ALSO(&B, "enter1@10,10:0 ");
    /* A program without the pointer can't take it, nor end another one's. */
    capture(&A, 1, last.press, 1);
    CHECK(turn() && !ws.seat->capture);
    /* A press on anything else ends it, and isn't the program's. */
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    CHECK(turn());
    heard(&A), heard(&B);
    capture(&A, 1, last.press, 1);
    CHECK(turn() && ws.seat->capture);
    to(110, 40);
    CHECK(turn());
    heard(&A);
    button(BTN_LEFT, 1);
    HEARS(&A, "lost1 leave1@90,30:0 out1:0 ");
    ALSO(&B, "enter1@10,10:0 in1:0 press1#1x1@10,10:0 ");
    CHECK(!ws.seat->capture);
    button(BTN_LEFT, 0);
    /* A press on its own window goes to the one that captured. A window that is gone
     * has nothing. */
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    CHECK(turn() && turn());
    heard(&A), heard(&B);
    capture(&A, 1, last.press, 1);              /* also while it is held */
    CHECK(turn() && ws.seat->capture);
    button(BTN_LEFT, 0);
    to(110, 40);
    HEARS(&A, "release1#1x1@10,10:0 move1@90,30:0 ");
    ALSO(&B, "");
    /* The serial of a button still held is good, however old; that of a key while it is new. */
    capture(&A, 1, last.press, 0);
    to(30, 20);
    CHECK(turn() && turn());
    button(BTN_LEFT, 1);
    CHECK(turn());
    heard(&A), heard(&B);
    fake.now += 5000 * MS;
    capture(&A, 1, last.press, 1);
    CHECK(turn() && ws.seat->capture);
    button(BTN_LEFT, 0);
    capture(&A, 1, last.press, 0);
    CHECK(turn() && !ws.seat->capture);
    tap(KEY_Q);
    CHECK(turn());
    heard(&A);
    capture(&A, 1, last.key, 1);
    CHECK(turn() && ws.seat->capture && !ws.scene.pointed.f);
    to(110, 40);
    HEARS(&A, "move1@90,30:0 ");
    attach(&A, 1, 0);
    commit(&A, 1);
    go(&A);
    HEARS(&A, "out1:0 lost1 leave1@90,30:0 ");
    ALSO(&B, "enter1@10,10:0 ");
    two_down();
}

/* ---- the calls for the window rules and popups ---- */
static char calls[256];
static void g_move(struct ws *w, void *u, int32_t x, int32_t y) {
    CHECK(w == &ws);
    snprintf(calls + strlen(calls), sizeof calls - strlen(calls), "%s%d,%d ", (const char *)u, x, y);
}
static void g_end(struct ws *w, void *u, int taken) {
    CHECK(w == &ws && (!taken) == !w->seat->grabbed);
    snprintf(calls + strlen(calls), sizeof calls - strlen(calls), "%send%d ", (const char *)u, taken);
}
#define CALLED(want) do { CHECK_STR(calls, want); calls[0] = 0; } while (0)
static char g1[] = "g", g2[] = "h";
static void test_grab(void) {
    two();
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    CHECK(turn() && turn());
    heard(&A);
    CHECK(seat_held(&ws, ws.client[0], last.press) && !seat_held(&ws, ws.client[1], last.press) && !seat_held(&ws, ws.client[0], 0));
    CHECK(!seat_held(&ws, ws.client[0], last.press + 1) && seat_recent(&ws, ws.client[0], last.press) && seat_recent(&ws, ws.client[0], 0));
    CHECK(!seat_recent(&ws, ws.client[1], 0));
    seat_grab(&ws, &(struct ws_grab){ .move = g_move, .end = g_end, .u = g1, .cursor = WIN_CUR_MOVE });
    CHECK(!seat_held(&ws, ws.client[0], last.press));
    HEARS(&A, "lost1 leave1@10,10:2 ");
    CALLED("g30,20 ");
    CHECK(ws.seat->cursor.shape == WIN_CUR_MOVE);
    CHECK(turn());
    CALLED("");                                 /* only news */
    CHECK(!ws.scene.pointed.f);
    by(0, 3);
    CHECK(turn());
    CALLED("g30,23 ");
    to(110, 40);
    button(RIGHT_BTN, 1);
    CHECK(turn());
    CALLED("g110,40 ");
    ALSO(&B, "");
    button(BTN_LEFT, 0);
    CHECK(turn());
    CALLED("");
    by(1, 1);
    button(RIGHT_BTN, 0);                       /* the last button: the last place comes before the end */
    HEARS(&B, "enter1@11,11:0 ");
    CALLED("g111,41 gend0 ");
    CHECK(ws.seat->cursor.shape == WIN_CUR_ARROW);
    /* A new grab ends the old one; seat_release says nothing, and only to its own. */
    seat_grab(&ws, &(struct ws_grab){ .end = g_end, .u = g1 });
    seat_grab(&ws, &(struct ws_grab){ .move = g_move, .end = g_end, .u = g2 });
    CALLED("gend1 ");
    seat_release(&ws, g1);
    HEARS(&B, "leave1@11,11:0 ");
    CALLED("h111,41 ");
    seat_release(&ws, g2);
    HEARS(&B, "enter1@11,11:0 ");
    CALLED("");
    /* Only for a window (later: a popup). A button already held is its own too. */
    button(BTN_LEFT, 1);
    CHECK(turn());
    heard(&A), heard(&B);
    struct ws_surface *a = &ws.client[0]->surface[0];
    seat_grab(&ws, &(struct ws_grab){ .to = a, .end = g_end, .u = g1 });
    HEARS(&B, "lost1 leave1@11,11:2 ");
    to(30, 20);
    HEARS(&A, "enter1@10,10:2 ");
    button(BTN_LEFT, 0);
    HEARS(&A, "release1#1x1@10,10:0 ");
    CALLED("");                                 /* it lasts */
    tap(KEY_A);
    seat_focus(&ws, a);
    tap(KEY_A);
    CHECK(turn());
    heard(&A), heard(&B);
    capture(&A, 1, last.key, 1);                /* and nobody captures meanwhile */
    CHECK(turn() && seat_recent(&ws, ws.client[0], last.key) && !ws.seat->capture);
    button(BTN_LEFT, 1);
    to(110, 40);
    CHECK(turn() && turn());
    CHECK_STR(strstr(heard(&A), "press"), "press1#1x1@10,10:0 leave1@10,10:2 ");
    button(BTN_LEFT, 0);
    HEARS(&A, "release1#1x1@90,30:0 ");         /* it got the press */
    ALSO(&B, "");
    button(BTN_LEFT, 1);                        /* outside: nobody's */
    button(BTN_LEFT, 0);
    HEARS(&B, "in1:0 ");                        /* main.c, as long as there are no popups */
    ALSO(&A, "out1:0 ");
    window(&A, 2);                              /* a window it owns isn't a popup on it */
    PUT(&A, WIN_WINDOW_OWNER, window_owner, .surface = 2, .owner = 1);
    attach(&A, 2, 1);
    commit(&A, 2);
    put_at(&A, 2, 90, 30);
    go(&A);
    HEARS(&A, "");
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 2);
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&A);
    HEARS(&B, "enter1@10,10:0 ");
    CHECK(!ws.seat->grabbed);
    CALLED("");
    two_down();
}

/* The parts of a frame, as frame.c will say them: 4 rows on top of the content. */
static uint32_t hits(void *u, const struct ws_surface *f, int32_t x, int32_t y) {
    (void)u;
    if (y - f->at.y0 >= 4) return WS_ON_CONTENT;
    return x - f->at.x0 < 4 ? WS_ON_CLOSE : x - f->at.x0 > 50 ? WS_ON_EDGE + (WIN_EDGE_TOP | WIN_EDGE_RIGHT) : WS_ON_BAR;
}
static void test_parts(void) {
    two();
    ws.scene.frame.hit = hits;
    ws.scene.frame.u = 0;
    to(110, 40);
    CHECK(turn());
    ALSO(&B, "enter1@10,10:0 ");
    CHECK(ws.scene.pointed.f && ws.scene.pointed.part == WS_ON_CONTENT && !ws.scene.pointed.down);
    to(101, 31);
    HEARS(&B, "leave1@10,10:0 ");
    CHECK(ws.scene.pointed.f->client->pid == 102 && ws.scene.pointed.part == WS_ON_CLOSE && !ws.scene.pointed.down);
    CHECK(fake.last_box.x1 - fake.last_box.x0 >= 60);   /* the window is drawn again */
    button(BTN_LEFT, 1);
    HEARS(&B, "in1:0 ");                        /* the press is the server's, the focus follows */
    CHECK(ws.scene.pointed.down && ws.scene.pointed.part == WS_ON_CLOSE);
    to(110, 31);
    HEARS(&B, "");
    CHECK(!ws.scene.pointed.f && !ws.scene.pointed.down);
    to(110, 40);                                /* not even its content while it is held */
    HEARS(&B, "");
    CHECK(!ws.scene.pointed.f);
    to(102, 32);
    CHECK(turn() && ws.scene.pointed.down && ws.scene.pointed.part == WS_ON_CLOSE);
    button(BTN_LEFT, 0);
    HEARS(&B, "");
    CHECK(ws.scene.pointed.f && !ws.scene.pointed.down);
    /* Another button on it presses nothing. Leaving it draws the window again. */
    button(RIGHT_BTN, 1);
    CHECK(turn() && !ws.scene.pointed.down);
    button(RIGHT_BTN, 0);
    CHECK(turn() && ws.scene.pointed.f);
    fake.last_box = (struct ws_box){ 0 };
    to(102, 36);
    CHECK(turn() && ws.scene.pointed.part == WS_ON_CONTENT);
    int wide = 0;
    for (int i = 0; i < 2; i++) {
        wide |= fake.last_box.x1 - fake.last_box.x0 >= 60;
        CHECK(turn());
    }
    CHECK(wide);
    /* A press on the program's own frame isn't on its content: a capture ends. */
    heard(&B);
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&B);
    PUT(&B, WIN_POINTER_CAPTURE, serial_req, .id = 1, .serial = last.press, .on = 1);
    go(&B);
    CHECK(turn() && ws.seat->capture);
    to(110, 31);
    CHECK(turn());
    heard(&B);
    button(BTN_LEFT, 1);
    HEARS(&B, "lost1 leave1@10,1:0 ");
    button(BTN_LEFT, 0);
    /* The window goes while its control is held, and another comes there. */
    to(102, 32);
    CHECK(turn());
    button(BTN_LEFT, 1);
    CHECK(turn() && ws.scene.pointed.down);
    PUT(&B, WIN_SURFACE_DESTROY, id, .id = 1);
    window(&B, 2);
    attach(&B, 2, 1);
    commit(&B, 2);
    put_at(&B, 2, 100, 30);
    go(&B);
    CHECK(turn() && !ws.scene.pointed.f && !ws.scene.pointed.down);
    button(BTN_LEFT, 0);
    CHECK(turn() && ws.scene.pointed.f && !ws.scene.pointed.down);
    to(155, 31);
    CHECK(turn() && ws.seat->cursor.shape == WIN_CUR_SIZE_UP);
    PUT(&B, WIN_SURFACE_DESTROY, id, .id = 2);
    go(&B);
    CHECK(turn() && !ws.scene.pointed.f);
    /* Its program goes, and everything it had. */
    to(21, 11);
    CHECK(turn() && ws.scene.pointed.part == WS_ON_CLOSE);
    end(&A);
    CHECK(turn() && turn() && !ws.scene.pointed.f);
    in(&A, 101);
    two_down();
}

/* ---- the pointer's picture ---- */
static uint32_t at_px(int32_t x, int32_t y) { return fake.shown[(size_t)y * (size_t)fake.w + (size_t)x]; }
/* What is on the screen is what drawing everything gives. */
static int all_drawn(void) {
    size_t n = (size_t)ws.screen.stride * (size_t)ws.screen.h;
    struct ws_screen all = ws.screen;
    int same = 1;
    all.px = malloc(n * 4);
    compose_box(&ws.scene, &all, (struct ws_box){ 0, 0, all.w, all.h });
    for (int32_t y = 0; y < all.h; y++)
        same &= !memcmp(all.px + (size_t)y * (size_t)all.stride, fake.shown + (size_t)y * (size_t)all.w, (size_t)all.w * 4);
    free(all.px);
    return same;
}
static void shape(struct prog *p, uint32_t s, uint32_t c) {
    PUT(p, WIN_CURSOR, cursor, .surface = s, .shape = c);
    go(p);
    CHECK(turn());
}
static void cursor_picture(struct prog *p, uint32_t s, uint32_t b, uint32_t scale, int32_t x, int32_t y) {
    PUT(p, WIN_CURSOR_IMAGE, cursor_image, .surface = s, .buffer = b, .scale = scale, .hot_x = x * WIN_FX, .hot_y = y * WIN_FX);
    go(p);
    CHECK(turn());
}
static void test_cursor(void) {
    two();
    to(5, 100);
    CHECK(turn() && all_drawn());
    CHECK(at_px(7, 105) == 0xf2f4f7 && at_px(4, 98) != 0xf2f4f7 && at_px(40, 100) == 0);      /* the arrow, its tip at 5,100 */
    to(200, 150);
    CHECK(turn() && all_drawn() && at_px(7, 105) == 0 && at_px(202, 155) == 0xf2f4f7);
    /* A window's shape while the pointer is on it. */
    to(110, 40);
    shape(&B, 1, WIN_CUR_NONE);
    CHECK(all_drawn() && at_px(112, 45) == pixel(1, 12, 15));
    for (uint32_t c = WIN_CUR_ARROW; c < WIN_CUR_COUNT; c++) {
        shape(&B, 1, c);
        CHECK(ws.seat->cursor.shape == c && all_drawn());
        int lit = 0, dark = 0;
        for (int i = 0; i < CURSOR_GRID * CURSOR_GRID; i++) {
            lit += ws.seat->cursor.fill[i] == 255;
            dark += ws.seat->cursor.all[i] == 255;
            CHECK(ws.seat->cursor.fill[i] <= ws.seat->cursor.all[i]);
        }
        CHECK(lit > 10 && dark > lit + 20);
        int cut = 0;
        for (int i = 0; i < CURSOR_GRID; i++)
            cut |= !(ws.seat->cursor.all[i] < 255 && ws.seat->cursor.all[(CURSOR_GRID - 1) * CURSOR_GRID + i] < 255 &&
                  ws.seat->cursor.all[i * CURSOR_GRID] < 255 && ws.seat->cursor.all[i * CURSOR_GRID + CURSOR_GRID - 1] < 255);
        CHECK(!cut);
        if (cut) fprintf(stderr, "shape %u\n", c);
    }
    /* The upright ones are those lying down, turned; the two for corners mirror each other. */
    static uint8_t lying[CURSOR_GRID][CURSOR_GRID], falling[CURSOR_GRID][CURSOR_GRID];
    int turned = 1, mirrored = 1;
    shape(&B, 1, WIN_CUR_SIZE_H);
    memcpy(lying, ws.seat->cursor.fill, sizeof lying);
    shape(&B, 1, WIN_CUR_SIZE_V);
    for (int i = 0; i < CURSOR_GRID * CURSOR_GRID; i++) turned &= ws.seat->cursor.fill[i] == lying[i % CURSOR_GRID][i / CURSOR_GRID];
    CHECK(turned && lying[11][15] == 255 && !lying[15][11]);
    shape(&B, 1, WIN_CUR_SIZE_DOWN);
    memcpy(falling, ws.seat->cursor.fill, sizeof falling);
    shape(&B, 1, WIN_CUR_SIZE_UP);
    for (int y = 0; y < 23; y++)
        for (int x = 0; x < 23; x++) mirrored &= ws.seat->cursor.fill[y * CURSOR_GRID + x] == falling[y][22 - x];
    CHECK(mirrored && falling[8][8] == 255);
    /* Larger ones, and no larger than there is room for. */
    ws.settings.pointer_scale = 2 * WIN_FX;
    shape(&B, 1, WIN_CUR_ARROW);
    CHECK(ws.seat->cursor.size == 2 * CURSOR_GRID && all_drawn() && at_px(114, 50) == 0xf2f4f7);
    ws.settings.pointer_scale = WIN_SCALE_MAX;
    shape(&B, 1, WIN_CUR_HELP);
    CHECK(ws.seat->cursor.size <= CURSOR_PX && all_drawn());
    ws.settings.pointer_scale = WIN_FX;
    /* A line of a shape fills whole pixels. */
    shape(&B, 1, WIN_CUR_CROSS);
    CHECK(at_px(110, 36) == 0xf2f4f7 && at_px(109, 36) != 0xf2f4f7 && at_px(111, 36) != 0xf2f4f7 && at_px(106, 40) == 0xf2f4f7);
    to(30, 20);                                 /* A never said: an arrow */
    CHECK(turn() && ws.seat->cursor.shape == WIN_CUR_ARROW);

    /* A program's own picture, its hot spot at the pointer. */
    to(110, 40);
    CHECK(turn());
    picture(&B, 5, 10, 8);
    cursor_picture(&B, 1, 5, WIN_FX, 3, 2);
    CHECK(all_drawn() && at_px(107, 38) == pixel(5, 0, 0) && at_px(116, 45) == pixel(5, 9, 7) && at_px(117, 45) == pixel(1, 17, 15));
    picture(&B, 8, 10, 8);                      /* another of the same size */
    cursor_picture(&B, 1, 8, WIN_FX, 3, 2);
    CHECK(all_drawn() && at_px(107, 38) == pixel(8, 0, 0));
    cursor_picture(&B, 1, 5, 2 * WIN_FX, 0, 0);
    CHECK(all_drawn() && at_px(110, 40) == pixel(5, 1, 1) && at_px(114, 43) == pixel(5, 9, 7) && at_px(115, 43) == pixel(1, 15, 13));
    cursor_picture(&B, 1, 5, WIN_FX, 1000, -1000);                      /* never far from the pointer */
    CHECK(all_drawn() && at_px(109, 40) == pixel(5, 9, 0));
    to(30, 20);
    CHECK(turn() && at_px(109, 40) == pixel(1, 9, 10) && !ws.seat->cursor.s);
    to(110, 40);
    CHECK(turn() && ws.seat->cursor.s);
    PUT(&B, WIN_BUFFER_DESTROY, id, .id = 5);   /* it goes: the shape is back */
    go(&B);
    CHECK(turn() && !ws.seat->cursor.s && ws.seat->cursor.shape == WIN_CUR_CROSS && all_drawn());
    picture(&B, 9, 129, 8);                     /* one that would hide what others show */
    cursor_picture(&B, 1, 9, WIN_FX, 0, 0);
    CHECK(!ws.seat->cursor.s && all_drawn());
    cursor_picture(&B, 1, 9, 258, 0, 0);
    CHECK(ws.seat->cursor.s && all_drawn());
    /* See-through. */
    long bytes = 128, fd = sys_shm_create((uint64_t)bytes, 0), at = sys_mmap(0, (uint64_t)bytes, 3, C2O_MAP_SHARED, fd, 0);
    *(uint32_t *)at = 0x80402000;
    ((uint32_t *)at)[16] = 0x10ffffff;
    sys_munmap((uint64_t)at, (uint64_t)bytes);
    pool(&B, 10, (int32_t)fd, (uint64_t)bytes);
    PUT(&B, WIN_BUFFER_CREATE, buffer_create, .id = 10, .pool = 10, .w = 1, .h_px = 1, .stride = 4, .format = WIN_ARGB8888);
    PUT(&B, WIN_BUFFER_CREATE, buffer_create, .id = 11, .pool = 10, .w = 1, .h_px = 1, .stride = 4, .format = WIN_A8);
    PUT(&B, WIN_BUFFER_CREATE, buffer_create, .id = 12, .pool = 10, .offset = 64, .w = 1, .h_px = 1, .stride = 4, .format = WIN_ARGB8888);
    cursor_picture(&B, 1, 11, WIN_FX, 0, 0);    /* a mask has no colour */
    CHECK(!ws.seat->cursor.s && all_drawn());
    cursor_picture(&B, 1, 12, WIN_FX, 0, 0);    /* more colour than its alpha allows: it ends at white */
    CHECK(at_px(110, 40) == 0xffffff);
    cursor_picture(&B, 1, 10, WIN_FX, 0, 0);
    uint32_t d = pixel(1, 10, 10), v = at_px(110, 40);
    CHECK((v >> 16) == 0x40 + ((d >> 16) * 127 + 127) / 255 && (v >> 8 & 255) == 0x20 + ((d >> 8 & 255) * 127 + 127) / 255);
    PUT(&B, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&B);
    CHECK(turn() && !ws.seat->cursor.s && all_drawn());
    /* Another size of the screen: it stays on it. */
    to(W - 1, H - 1);
    CHECK(turn());
    fake.w = 100;
    fake.h = 80;
    fake.generation++;
    window(&A, 9);                              /* something to show, so that it is noticed */
    attach(&A, 9, 1);
    commit(&A, 9);
    go(&A);
    CHECK(turn() && turn() && turn());
    CHECK(ws.seat->x == 99 && ws.seat->y == 79 && all_drawn());
    two_down();
}

/* ---- found by the review of G9.4 ---- */
static void test_spying(void) {
    two();
    to(110, 40);
    CHECK(turn() && turn());
    heard(&A), heard(&B);
    /* B only has the pointer: what is typed into A is nothing it could see, not even that
     * a Shift is held, or when. */
    uint32_t seq = page(1)->seq;
    static const int codes[] = { KEY_LEFTSHIFT, KEY_LEFTCTRL, KEY_LEFTALT, KEY_LEFTMETA, KEY_CAPSLOCK, KEY_NUMLOCK, KEY_A };
    for (int i = 0; i < 14; i++) {
        key(codes[i % 7], i < 7);
        CHECK(turn());
        CHECK(page(1)->mods == 0 && page(1)->seq == seq && page(0)->mods != 0);
        CHECK_STR(heard(&B), "");
        heard(&A);
    }
    key(KEY_LEFTSHIFT, 1);
    CHECK(turn());
    ev(MOUSE, 2, 8, -1);
    sync_(MOUSE);
    HEARS(&B, "wheel1(0,120)=0,48:0 ");
    /* With a press the user means it. Its end says nothing more, if the keyboard is another's. */
    PUT(&B, WIN_WINDOW_SET, window_set, .surface = 1, .what = WIN_SET_FLAGS, .flags = WIN_F_NO_FOCUS);
    go(&B);
    CHECK(turn());
    button(BTN_LEFT, 1);
    HEARS(&B, "press1#1x1@10,10:31 ");
    CHECK(page(1)->mods == 0);
    button(BTN_LEFT, 0);
    HEARS(&B, "release1#1x1@10,10:0 ");
    two_down();
}

/* The time in an event is the pointer's or now, never that of what was typed elsewhere. */
static void test_times(void) {
    two();
    to(110, 40);
    uint64_t t = fake.now;
    fake.now += 5 * MS;
    tap(KEY_A);
    HEARS(&B, "enter1@10,10:0 ");
    CHECK(last_time == t);
    fake.now += 100 * MS;
    tap(KEY_A);
    CHECK(turn());
    ALSO(&B, "");
    fake.now += 3 * MS;
    put_at(&B, 1, 101, 30);
    go(&B);
    HEARS(&B, "move1@9,10:0 ");
    CHECK(last_time == fake.now);
    /* A mouse that goes with its button down lets go of it now. */
    button(BTN_LEFT, 1);
    CHECK(turn());
    heard(&B);
    fake.now += 7 * MS;
    ev(KBD2, 1, KEY_Q, 1);
    CHECK(turn());
    heard(&B);
    fake.now += 7 * MS;
    fake_unplug(MOUSE);
    HEARS(&B, "release1#1x1@9,10:0 ");
    CHECK(last_time == fake.now);
    two_down();
}

/* A program that asks for the pointer right after it was pressed on: that something is typed elsewhere
 * meanwhile refuses nothing, or it would know. Going to the front is another matter (seat_recent). */
static void test_capture_quiet(void) {
    two();
    PUT(&B, WIN_WINDOW_SET, window_set, .surface = 1, .what = WIN_SET_FLAGS, .flags = WIN_F_NO_FOCUS);
    go(&B);
    to(110, 40);
    CHECK(turn());
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&B);
    tap(KEY_A);
    CHECK(turn() && !seat_recent(&ws, ws.client[1], last.press));
    heard(&A);
    capture(&B, 1, last.press, 1);
    CHECK(turn() && ws.seat->capture);
    capture(&B, 1, last.press, 0);
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);                        /* but a press does */
    button(BTN_LEFT, 0);
    to(110, 40);
    CHECK(turn() && turn());
    uint32_t mine = last.press;
    heard(&A), heard(&B);
    capture(&B, 1, mine, 1);
    CHECK(turn() && !ws.seat->capture);
    two_down();
}

/* A window without a pixel that is opaque, shown dw x dh. */
static void clear_at(struct prog *p, uint32_t s, uint32_t w, uint32_t h, int32_t x, int32_t y, int32_t dw, int32_t dh) {
    uint64_t bytes = (uint64_t)w * 4 * h;
    window(p, s);
    pool(p, s, (int32_t)sys_shm_create(bytes, 0), bytes);
    PUT(p, WIN_BUFFER_CREATE, buffer_create, .id = s, .pool = s, .w = w, .h_px = h, .stride = w * 4, .format = WIN_ARGB8888);
    put_at(p, s, x, y);
    PUT(p, WIN_ATTACH, attach, .surface = s, .buffer = s, .scale = WIN_FX, .dst_w = dw * WIN_FX, .dst_h = dh * WIN_FX);
    commit(p, s);
}
/* What others put on the screen can leave a window out of the picture, but not take the
 * keyboard or a capture from it. */
static void test_left_out(void) {
    static struct prog X[4];
    for (int pointer = 0; pointer < 2; pointer++) {
        only_keys = !pointer;
        up_with(4, W, H);
        memset(serial_of, 0, sizeof serial_of);
        in(&A, 101);
        clear_at(&A, 1, 60, 40, 20, 10, 0, 0);
        go(&A);
        CHECK(turn());
        to(30, 20);
        CHECK(turn());
        button(BTN_LEFT, 1);
        button(BTN_LEFT, 0);
        CHECK(turn());
        heard(&A);
        PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 1, .serial = last.press, .on = 1);
        go(&A);
        CHECK(turn() && ws.seat->capture && ws.seat->focus == ws.seat->capture);
        for (int i = 0; i < 4; i++) {
            in(&X[i], 104 + i);
            clear_at(&X[i], 1, 8, 8, 0, 0, W, H);
            go(&X[i]);
            CHECK(turn());
        }
        CHECK(turn() && scene_left_out(ws.seat->focus) && ws.seat->focus->client->pid == 101);
        tap(KEY_A);
        CHECK(turn());
        CHECK(strstr(heard(&A), "down1#30") != NULL && ws.seat->capture);
        /* Nor does it keep the program from asking. */
        PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 1, .serial = last.key);
        show_at(&A, 2, 20, 20, 25, 15);
        go(&A);
        CHECK(turn() && turn());
        button(BTN_LEFT, 1);
        button(BTN_LEFT, 0);
        CHECK(turn());
        heard(&A);
        PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 1, .serial = last.press, .on = 1);
        go(&A);
        CHECK(turn() && scene_left_out(&ws.client[0]->surface[0]) && ws.seat->capture == &ws.client[0]->surface[0]);
        CHECK(chosen());
        /* On a larger screen there is room again. */
        fake.w = 2 * W;
        fake.h = 2 * H;
        fake.generation++;
        commit(&A, 2);
        put_at(&A, 2, 26, 15);
        go(&A);
        CHECK(turn() && turn() && turn());
        CHECK(chosen() && !scene_left_out(&ws.client[0]->surface[0]));
        for (int i = 0; i < 4; i++) end(&X[i]);
        end(&A);
        CHECK(turn());
        down();
    }
    only_keys = 0;
}

/* Two devices in one turn: what came first counts first. */
static void test_order_across(void) {
    two();
    to(110, 40);
    ev(TABLET, 1, BTN_LEFT, 1);
    sync_(TABLET);
    ev(TABLET, 1, BTN_LEFT, 0);
    sync_(TABLET);
    fake.now += 10 * MS;
    tap(KEY_A);                                 /* the keyboard is the earlier device */
    HEARS(&B, "enter1@10,10:0 in1:0 press1#1x1@10,10:0 release1#1x1@10,10:0 down1#30'a'aA:0 up1#30''aA:0 ");
    ALSO(&A, "out1:0 ");
    ev(KBD2, 1, KEY_Q, 1);                      /* and this one the last of them */
    ev(KBD2, 1, KEY_Q, 0);
    fake.now += 10 * MS;
    by(-80, -20);
    button(BTN_LEFT, 1);
    HEARS(&B, "down1#16'q'qQ:0 up1#16''qQ:0 leave1@10,10:0 out1:0 ");
    ALSO(&A, "enter1@10,10:0 in1:0 press1#1x1@10,10:0 ");
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    /* More than is read at once, side by side. */
    for (int i = 0; i < 120; i++) {
        fake.now += MS;
        tap(KEY_A);
        fake.now += MS;
        button(BTN_LEFT, 1);
        button(BTN_LEFT, 0);
    }
    CHECK(turn());
    const char *l = heard(&A);
    int same = 1;
    for (int i = 0; i < 120; i++) {
        const char *k = strstr(l, "down1#30"), *b = strstr(l, "press1#1");
        same &= k && b && k < b;
        l = b ? strstr(b, "release1#1") + 5 : l;
    }
    CHECK(same && !strstr(l, "down"));
    /* More than one read gives of one device (the kernel's has an end): the click is after them, and still
     * before the key. */
    to(25, 15);
    for (int i = 0; i < 40; i++) {
        fake.now += MS;
        by(i % 2 ? 1 : -1, 0);
    }
    by(85, 25);
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    fake.now += 10 * MS;
    tap(KEY_Q);
    CHECK(turn());
    CHECK(!strstr(heard(&A), "down") && strstr(heard(&B), "release1#1x1@10,10:0 down1#16'q'qQ:0 "));
    /* All the kernel keeps of one. */
    by(-85, -25);
    CHECK(turn());
    heard(&B);
    for (int i = 0; i < 169; i++) by(i % 2 ? 1 : -1, 0);
    button(BTN_LEFT, 1);
    fake.now += MS;
    tap(KEY_A);
    CHECK(turn());
    CHECK(strstr(heard(&A), "press1#1x1@4,5:0 down1#30'a'aA:0 ") && !strstr(heard(&B), "down"));
    to(30, 20);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    /* What came after the wait is for the next turn, which follows at once: another device,
     * already read, may have had something before it. */
    fake.now += 1000 * MS;
    fake_event(KBD, (struct ws_input){ .time = fake.now + 1000, .type = 1, .code = KEY_A, .value = 1 });
    HEARS(&A, "");
    fake.now += 500;
    ev(MOUSE, 1, BTN_LEFT, 1);
    HEARS(&A, "press1#1x1@10,10:0 down1#30'a'aA:0 ");
    CHECK(fake.deadline == 0);
    two_down();
}

/* The keyboard when its window goes. */
static void test_focus_gone(void) {
    two();
    clear_at(&B, 2, 1, 1, 0, 0, 0, 0);
    go(&B);
    CHECK(turn());
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&A);
    HEARS(&B, "");
    tap(KEY_A);
    HEARS(&B, "");
    CHECK(!seat_focused(&ws));
    two_down();
    /* Without a pointer nobody could give it to another one. */
    only_keys = 1;
    two();
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&A);
    HEARS(&B, "in1:0 ");
    two_down();
    only_keys = 0;
    /* Nor once the last pointer is unplugged. */
    two();
    fake_unplug(MOUSE);
    CHECK(turn());
    PUT(&A, WIN_SURFACE_DESTROY, id, .id = 1);
    go(&A);
    HEARS(&B, "");
    fake_unplug(TABLET);
    HEARS(&B, "in1:0 ");
    /* The last keyboard: the desktop ends, or there would be no way out. */
    fake_unplug(KBD2);
    CHECK(turn());
    fake_unplug(KBD);
    CHECK(!turn() && ws.stop == WS_BAD);
    ws.stop = 0;
    two_down();
    /* Where there never was one, a mouse that goes ends nothing. */
    int32_t e[2];
    fake_reset(W, H);
    fake.ninputs = 1;
    fake.no_keyboard = 1;
    sys_channel_create(e);
    life = fake_pipe();
    CHECK(ws_open(&ws, &fake_sys, e[0], life) == WS_OK);
    way = e[1];
    fake_unplug(0);
    CHECK(turn() && turn());
    down();
}

/* "The user just did that" is over once the user does something elsewhere. */
static void test_recent(void) {
    two();
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    CHECK(seat_recent(&ws, ws.client[0], last.press) && seat_recent(&ws, ws.client[0], 0));
    to(110, 40);
    CHECK(turn() && seat_recent(&ws, ws.client[0], 0));     /* a move isn't anything yet */
    button(BTN_LEFT, 1);
    CHECK(turn());
    CHECK(!seat_recent(&ws, ws.client[0], last.press) && !seat_recent(&ws, ws.client[0], 0) && seat_recent(&ws, ws.client[1], 0));
    button(BTN_LEFT, 0);
    tap(KEY_A);
    CHECK(turn() && seat_recent(&ws, ws.client[1], 0));
    to(5, 5);
    CHECK(turn());
    button(BTN_LEFT, 1);                        /* on the desktop */
    CHECK(turn() && !seat_recent(&ws, ws.client[1], 0));
    button(BTN_LEFT, 0);
    tap(KEY_A);
    CHECK(turn() && seat_recent(&ws, ws.client[1], 0));
    seat_focus(&ws, 0);
    tap(KEY_A);                                 /* a key for nobody */
    CHECK(turn() && !seat_recent(&ws, ws.client[1], 0));
    two_down();
}

static void caps_then_a(void) { tap(KEY_CAPSLOCK); tap(KEY_A); }
/* The lights are the kernel's as of now, with presses that are still in the queues. */
static void test_locks(void) {
    two();
    CHECK(ws.seat->mods == 0);
    tap(KEY_CAPSLOCK);
    dropped(KBD);
    tap(KEY_CAPSLOCK);
    tap(KEY_CAPSLOCK);
    CHECK(turn());
    CHECK(fake.locks == WIN_MOD_CAPS && ws.seat->mods == WIN_MOD_CAPS && page(0)->mods == WIN_MOD_CAPS);
    heard(&A);
    /* Two keyboards: each press counts, also while the other one's is held. */
    key(KEY_CAPSLOCK, 1);
    HEARS(&A, "down1#58''~~:0 mods1:0 ");
    ev(KBD2, 1, KEY_CAPSLOCK, 1);
    HEARS(&A, "mods1:10 ");
    ev(KBD2, 1, KEY_CAPSLOCK, 1);               /* a repeat of the machine around us: the kernel counts it too */
    HEARS(&A, "mods1:0 ");
    CHECK(fake.locks == 0);
    key(KEY_CAPSLOCK, 0);
    ev(KBD2, 1, KEY_CAPSLOCK, 0);
    ev(MOUSE, 1, KEY_CAPSLOCK, 1);              /* no keyboard: no light */
    fake.now += MS;
    tap(KEY_A);
    CHECK(turn() && fake.locks == 0 && ws.seat->mods == 0);
    CHECK(strstr(heard(&A), "down1#30'a'aA:0 ") != NULL);
    /* Whatever the kernel may have counted that we don't know of: the next press puts it right. */
    fake.locks = WIN_MOD_NUM;
    tap(KEY_CAPSLOCK);
    CHECK(turn() && ws.seat->mods == (WIN_MOD_CAPS | WIN_MOD_NUM));
    two_down();
    /* Pressed when all was read, but before the lights were looked up; and pressed after the turn began,
     * so that it was read but is for the next one. Neither may count twice. */
    for (int i = 0; i < 2; i++) {
        two();
        dropped(KBD);
        if (!i) fake.asked = caps_then_a;
        else for (int k = 0; k < 4; k++)
            fake_event(KBD, (struct ws_input){ .time = fake.now + 1000 * MS, .type = 1, .code = k < 2 ? KEY_CAPSLOCK : KEY_A, .value = !(k & 1) });
        HEARS(&A, "");
        CHECK(ws.seat->mods == 0);
        HEARS(&A, "down1#58''~~:10 mods1:10 up1#58''~~:10 down1#30'A'aA:10 up1#30''aA:10 ");
        CHECK(fake.locks == WIN_MOD_CAPS && ws.seat->mods == WIN_MOD_CAPS);
        two_down();
    }
    /* Pressed before the first look. */
    int32_t e[2];
    fake_reset(W, H);
    fake.ninputs = 4;
    sys_channel_create(e);
    life = fake_pipe();
    CHECK(ws_open(&ws, &fake_sys, e[0], life) == WS_OK);
    way = e[1];
    tap(KEY_CAPSLOCK);
    CHECK(turn() && ws.seat->mods == WIN_MOD_CAPS);
    down();
}

/* The wheel over another window ends a capture too. */
static void test_capture_wheel(void) {
    two();
    to(30, 20);
    CHECK(turn());
    button(BTN_LEFT, 1);
    button(BTN_LEFT, 0);
    CHECK(turn());
    heard(&A);
    capture(&A, 1, last.press, 1);
    CHECK(turn() && ws.seat->capture);
    button(BTN_LEFT, 1);                        /* nor does a second button, wherever: the first is its own */
    to(110, 40);
    CHECK(turn() && turn());
    heard(&A);
    button(RIGHT_BTN, 1);
    HEARS(&A, "press1#2x1@90,30:0 ");
    CHECK(ws.seat->capture);
    button(RIGHT_BTN, 0);
    button(BTN_LEFT, 0);
    to(30, 20);
    CHECK(turn() && turn());
    heard(&A);
    capture(&B, 1, 1, 0);                       /* another program's word doesn't end it */
    CHECK(turn() && ws.seat->capture);
    ev(MOUSE, 2, 8, -1);                        /* over its own: goes on */
    sync_(MOUSE);
    HEARS(&A, "wheel1(0,120)=0,48:0 ");
    to(110, 40);
    CHECK(turn());
    heard(&A);
    ev(MOUSE, 2, 8, -1);
    sync_(MOUSE);
    HEARS(&A, "lost1 leave1@90,30:0 ");
    ALSO(&B, "enter1@10,10:0 wheel1(0,120)=0,48:0 ");
    CHECK(!(page(0)->flags & WIN_STATE_POINTER) && (page(1)->flags & WIN_STATE_POINTER) && !ws.seat->stale);
    two_down();
}

/* ---- 200,000 events and changes against a model ----
 * Written from docs/modules/window-server.md, not from seat.c. The model has its own
 * list of windows, asks nobody what is at a place, and says for every turn what each
 * of three programs hears, word for word. */
#define MP 3
#define MWIN 5
#define SW 96
#define SH 64
static uint32_t seed = 20261224;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
static struct prog mp[MP];
struct mwin {
    int alive, shown, nofocus;
    uint32_t id;
    int x, y, w, h;
    int nareas;                        /* -1: all of it */
    struct { int x, y, w, h; } area[2];
};
static struct mwin win[MP][MWIN];
static struct mwin *order[MP * MWIN];  /* the topmost first */
static int norder, bars;
static uint32_t next_id[MP];
static char hears[MP][8192];
static size_t said[MP];                /* where the last thing said to each begins, if it is a move */
static int moved[MP];
static uint32_t presses, presses_at[MP];       /* of all; and how many there were at each one's last press or key */
static uint32_t fresh[MP];             /* how many more presses and keys it gets in this turn */
static long wheel_ends, went_on;       /* captures ended by the wheel; asks refused as the user has pressed elsewhere */

static struct {
    uint64_t t, at;                    /* when what is said happened; when the pointer moved and nobody was told, or 0 */
    int x, y, seen, held[4][KEY_CODES], down[KEY_CODES], gone[4];
    int dx, dy, ax, ay, wheel[2], fine[2];
    int button[9], new[9];             /* new: pressed in this turn */
    struct mwin *on, *hold, *capture, *focus;
    int ox, oy;
    int holding;
    int grab;                          /* 0: none, 1: the server's, 2: for `to` */
    struct mwin *to;
    int caps, num, tm, told[KEY_CODES], got[9];        /* tm: the modifiers focus was told */
    int repeat;
    uint64_t repeat_at;
    struct { struct mwin *w; int button, n, x, y; uint64_t time; } click;
} M;

static int prog_of(const struct mwin *w) { return (int)((w - &win[0][0]) / MWIN); }
static void say(struct mwin *w, int is_move, const char *f, ...) {
    va_list ap;
    int p = prog_of(w);
    size_t n = strlen(hears[p]);
    if (is_move && moved[p] == (int)w->id) n = said[p];    /* only the last of several moves */
    va_start(ap, f);
    vsnprintf(hears[p] + n, sizeof hears[p] - n, f, ap);
    va_end(ap);
    /* What happens at a place or with a key says when it was: M.t. */
    if (!strncmp(f, "enter", 5) || !strncmp(f, "leave", 5) || !strncmp(f, "move", 4) || !strncmp(f, "press", 5) || !strncmp(f, "release", 7) ||
        !strncmp(f, "wheel", 5) || !strncmp(f, "again", 5) || f[0] == '%') {
        size_t e = strlen(hears[p]);
        snprintf(hears[p] + e, sizeof hears[p] - e, "~%llu ", (unsigned long long)M.t);
    }
    fresh[p] += !strncmp(f, "press", 5) || (f[0] == '%' && !strncmp(hears[p] + n, "down", 4));
    said[p] = n;
    moved[p] = is_move ? (int)w->id : 0;
}

static struct mwin *under(int x, int y, int *bar) {
    *bar = 0;
    for (int i = 0; i < norder; i++) {
        struct mwin *w = order[i];
        int rx = x - w->x, ry = y - w->y, hit = w->nareas < 0;
        if (!w->shown || rx < 0 || ry < 0 || rx >= w->w || ry >= w->h) continue;
        if (bars && ry < 4) {
            *bar = 1;
            return w;
        }
        for (int k = 0; k < w->nareas; k++)
            hit |= rx >= w->area[k].x && ry >= w->area[k].y && rx < w->area[k].x + w->area[k].w && ry < w->area[k].y + w->area[k].h;
        if (hit) return w;
    }
    return 0;
}
static int m_mods(void) {
    int *d = M.down;
    return (d[42] || d[54] ? 1 : 0) | (d[29] || d[97] ? 2 : 0) | (d[56] || d[100] ? 4 : 0) | (d[125] || d[126] ? 8 : 0) | (M.caps ? 16 : 0) | (M.num ? 32 : 0);
}
static int m_buttons(void) {
    int b = 0;
    for (int i = 1; i <= 8; i++) b |= M.button[i] << i;
    return b;
}
/* Everybody is told where the pointer is now. */
static struct mwin *settle(void) {
    int bar;
    struct mwin *at = under(M.x, M.y, &bar), *mine = bar ? 0 : at, *who = mine;
    M.at = 0;
    if (!M.seen) return 0;
    if (M.capture) who = M.capture;
    if (M.holding) who = M.hold;
    if (M.grab == 1) who = 0;
    if (M.grab == 2) who = mine == M.to ? mine : 0;
    if (M.on != who && M.on) say(M.on, 0, "leave%u@%d,%d:%x ", M.on->id, M.ox, M.oy, m_buttons());      /* never where it is now */
    if (who && who != M.on) say(who, 0, "enter%u@%d,%d:%x ", who->id, M.x - who->x, M.y - who->y, m_buttons());
    else if (who && (M.ox != M.x - who->x || M.oy != M.y - who->y)) say(who, 1, "move%u@%d,%d:%x ", who->id, M.x - who->x, M.y - who->y, m_buttons());
    if (who) M.ox = M.x - who->x, M.oy = M.y - who->y;
    M.on = who;
    return at;
}
static int on_screen(const struct mwin *w) { return w->shown && w->x < SW && w->y < SH && w->x + w->w > 0 && w->y + w->h > 0; }
static void m_focus(struct mwin *w) {
    if (w == M.focus) return;
    if (M.focus) say(M.focus, 0, "out%u:0 ", M.focus->id);
    if (w) say(w, 0, "in%u:%x ", w->id, m_mods());
    M.focus = w;
    M.repeat = 0;
    M.tm = m_mods();
    memset(M.told, 0, sizeof M.told);
}
static void m_tell(void) {
    if (M.focus && m_mods() != M.tm) say(M.focus, 0, "mods%u:%x ", M.focus->id, m_mods());
    M.tm = m_mods();
}
static void m_lost(void) {
    if (M.holding && M.hold) say(M.hold, 0, "lost%u ", M.hold->id);
    if (M.capture && !(M.holding && M.hold == M.capture)) say(M.capture, 0, "lost%u ", M.capture->id);
    M.hold = M.capture = 0;
    memset(M.got, 0, sizeof M.got);
}
static void m_move(int dev, uint64_t time) {
    int x = M.x, y = M.y, news;
    if (dev == MOUSE) {
        news = M.dx || M.dy;
        x += M.dx, y += M.dy;
        M.dx = M.dy = 0;
    } else {
        news = dev == TABLET && (M.ax >= 0 || M.ay >= 0);
        if (news && M.ax >= 0) x = M.ax;
        if (news && M.ay >= 0) y = M.ay;
        if (news) M.ax = M.ay = -1;
    }
    if (!news) return;
    x = x < 0 ? 0 : x >= SW ? SW - 1 : x;
    y = y < 0 ? 0 : y >= SH ? SH - 1 : y;
    if (!M.seen || x != M.x || y != M.y) M.at = time;
    M.x = x;
    M.y = y;
    M.seen = 1;
}
/* Anything the user does elsewhere ends a capture. */
static struct mwin *m_elsewhere(struct mwin *at, int wheel) {
    int bar;
    under(M.x, M.y, &bar);
    if (M.holding || !M.capture || (at && !bar && prog_of(at) == prog_of(M.capture))) return at;
    m_lost();
    wheel_ends += wheel;
    return settle();
}
static void m_press(int b, uint64_t time) {
    int first = !M.holding || M.grab == 2;
    struct mwin *at = settle();
    at = m_elsewhere(at, 0);
    presses++;
    M.button[b] = 1;
    if (M.grab == 1) return;
    int same = M.click.n && M.click.w == at && M.click.button == b && time - M.click.time <= 400 * MS &&
               abs(M.click.x - M.x) <= 4 && abs(M.click.y - M.y) <= 4;
    M.click.n = same ? M.click.n + 1 : 1;
    M.click.w = at, M.click.button = b, M.click.time = time, M.click.x = M.x, M.click.y = M.y;
    if (first) {
        if (at && !at->nofocus && on_screen(at)) m_focus(at);
        M.holding = 0;
        settle();
        M.holding = 1;
        M.hold = M.on;
    }
    if (!M.hold) return;
    M.got[b] = M.new[b] = 1;
    presses_at[prog_of(M.hold)] = presses;
    say(M.hold, 0, "press%u#%dx%d@%d,%d:%x ", M.hold->id, b, M.click.n, M.x - M.hold->x, M.y - M.hold->y, m_mods());
}
static void m_release(int b) {
    settle();
    M.button[b] = 0;
    struct mwin *w = M.grab == 2 && M.on ? M.on : M.got[b] ? M.hold : 0;
    if (w) say(w, 0, "release%u#%dx%d@%d,%d:%x ", w->id, b, M.click.button == b && M.click.n ? M.click.n : 1, M.x - w->x, M.y - w->y,
               M.focus && prog_of(M.focus) == prog_of(w) ? m_mods() : 0);
    M.got[b] = 0;
    if (m_buttons()) return;
    M.holding = 0;
    M.hold = 0;
    if (M.grab == 1) M.grab = 0;
}
static void m_key(int code, int down) {
    static const char plain[] = "..1234567890-=..qwertyuiop[]..asdfghjkl;'`.\\zxcvbnm,./", shifted[] = "..!@#$%^&*()_+..QWERTYUIOP{}..ASDFGHJKL:\"~.|ZXCVBNM<>?";
    M.down[code] = down;
    if (down && M.focus) presses_at[prog_of(M.focus)] = presses;
    int m = m_mods(), c = code < 54 && plain[code] != '.' ? plain[code] : code == 52 ? '.' : 0, s = c ? shifted[code] : 0;
    if (code == 52) s = '>';
    int up = (m & 1) != (c >= 'a' && c <= 'z' && (m & 16) ? 1 : 0);
    if (!down && M.repeat == code) M.repeat = 0;
    if (M.focus && (down || M.told[code])) {
        char t[2] = { (char)(m & 14 || !down ? 0 : up ? s : c), 0 };
        say(M.focus, 0, "%s%u#%d'%s'%c%c:%x ", down ? "down" : "up", M.focus->id, code, t, c ? c : '~', s ? s : '~', m);
        M.told[code] = down;
        if (down && !strchr("\x1d\x2a\x36\x38\x3a\x45\x46\x61\x64\x7d\x7e", code)) M.repeat = code, M.repeat_at = ws.now + 400 * MS;
    }
    m_tell();
}
static void m_changed(int dev, int code, int down, uint64_t time) {
    int was = 0, now = 0;
    M.t = time;
    for (int i = 0; i < 4; i++) was |= M.held[i][code];
    M.held[dev][code] = down;
    for (int i = 0; i < 4; i++) now |= M.held[i][code];
    if (was == now) return;
    if (code < 0x100) {
        m_key(code, down);
        return;
    }
    m_move(dev, time);
    if (down) m_press(code - 0x10f, time);
    else m_release(code - 0x10f);
}
static void m_all_up(int dev, uint64_t time) {
    if (dev == MOUSE) M.dx = M.dy = M.wheel[0] = M.wheel[1] = M.fine[0] = M.fine[1] = 0;
    if (dev == TABLET) M.ax = M.ay = -1;
    for (int c = 0; c < KEY_CODES; c++)
        if (M.held[dev][c]) m_changed(dev, c, 0, time);
}
/* Once everything is read, the kernel's lights are the truth. */
static void m_locks(void) {
    M.caps = (fake.locks & WIN_MOD_CAPS) != 0;
    M.num = (fake.locks & WIN_MOD_NUM) != 0;
    m_tell();
}
static void m_sync(int dev, uint64_t time) {
    int s[2];
    M.t = time;
    m_move(dev, time);
    if (dev != MOUSE) return;
    for (int i = 0; i < 2; i++) s[i] = M.fine[i] ? M.fine[i] : M.wheel[i] * 120;
    M.wheel[0] = M.wheel[1] = M.fine[0] = M.fine[1] = 0;
    if (!s[0] && !s[1]) return;
    m_elsewhere(settle(), 1);
    if (M.on) say(M.on, 0, "wheel%u(%d,%d)=%g,%g:%x ", M.on->id, s[0], -s[1], (double)(s[0] * 48 * 256 / 120) / 256,
                  (double)(-s[1] * 48 * 256 / 120) / 256, M.focus && prog_of(M.focus) == prog_of(M.on) ? m_mods() : 0);
}

/* One random thing a device does, told to the server, and to the model in the turn. */
struct mev { int what, a, b; uint64_t time; };        /* 1: changed, 2: rel, 3: abs, 4: sync, 5: dropped, 6: unplugged */
static struct mev mev[4][64];
static int nmev[4];
static void device_does(int dev) {
    static const int keys[] = { 30, 16, 2, 42, 54, 29, 100, 58, 69, 28, 103, 52, 41, 43 };
    struct mev *e = &mev[dev][nmev[dev]];
    if (M.gone[dev] || nmev[dev] > 24) return;
    fake.now += any(3) * MS;                    /* often at the same time as another device's */
    for (int i = nmev[dev]; i < 64; i++) mev[dev][i].time = fake.now;
    if (!any(300)) {
        fake.locks = any(4) * WIN_MOD_CAPS;
        dropped(dev);
        e->what = 5;
        nmev[dev]++;
        return;
    }
    if (dev == KBD || dev == KBD2) {
        *e = (struct mev){ 1, keys[any(14)], (int)any(2), fake.now };
        ev(dev, 1, (uint16_t)e->a, e->b);
    } else if (any(3) == 0) {
        *e = (struct mev){ 1, 0x110 + (int)any(any(4) ? 2 : 8), (int)any(2), fake.now };
        ev(dev, 1, (uint16_t)e->a, e->b);
    } else if (dev == TABLET) {
        for (int i = 0; i < 2; i++) {
            int px = (int)any(i ? SH : SW);
            mev[dev][nmev[dev]++] = (struct mev){ 3, i, px, fake.now };
            ev(dev, 3, (uint16_t)i, abs_of(px, i ? SH : SW));
        }
        e = &mev[dev][nmev[dev]];
    } else {
        static const int code[] = { 0, 1, 0, 1, 0, 1, 8, 6, 11, 12 };
        *e = (struct mev){ 2, code[any(10)], (int)any(31) - 15, fake.now };
        ev(dev, 2, (uint16_t)e->a, e->b);
    }
    if (e->what && e != &mev[dev][nmev[dev]]) return;
    if (e->what) nmev[dev]++, e++;
    if (any(6)) {
        e->what = 4;
        sync_(dev);
        nmev[dev]++;
    }
}
static void model_event(int d, const struct mev *e) {
    int light = e->what == 1 && e->b && (d == KBD || d == KBD2);
    switch (e->what) {
    case 1:
        if (light && e->a == 58) M.caps = !M.caps;
        if (light && e->a == 69) M.num = !M.num;
        m_changed(d, e->a, e->b, e->time);
        m_tell();
        break;
    case 2: *(e->a == 0 ? &M.dx : e->a == 1 ? &M.dy : e->a == 6 ? &M.wheel[0] : e->a == 8 ? &M.wheel[1] : e->a == 12 ? &M.fine[0] : &M.fine[1]) += e->b; break;
    case 3: *(e->a ? &M.ay : &M.ax) = e->b; break;
    case 4: m_sync(d, e->time); break;
    default: m_all_up(d, e->what == 6 ? fake.now : e->time); break;
    }
}
/* All of them in the order in which they happened; of two at the same time the earlier
 * device's first. One that is unplugged says nothing in this turn: that is seen first. */
static void model_devices(void) {
    int at[4] = { 0 };
    for (;;) {
        int d = -1;
        for (int i = 0; i < 4; i++)
            if (at[i] < nmev[i] && (d < 0 || (mev[i][at[i]].what == 6) > (mev[d][at[d]].what == 6) ||
                                    (mev[d][at[d]].what != 6 && mev[i][at[i]].time < mev[d][at[d]].time))) d = i;
        if (d < 0) break;
        model_event(d, &mev[d][at[d]++]);
    }
    memset(nmev, 0, sizeof nmev);
    memset(mev, 0, sizeof mev);
    m_locks();
}

static void m_forget(struct mwin *w) {
    if (M.on == w) M.on = 0;
    if (M.hold == w) M.hold = 0, memset(M.got, 0, sizeof M.got);
    if (M.capture == w) M.capture = 0;
    if (M.focus == w) M.focus = 0, M.repeat = 0, memset(M.told, 0, sizeof M.told);
    if (M.click.w == w) M.click.n = 0;
    if (M.grab == 2 && M.to == w) M.grab = 0;
}
static void raise_to(struct mwin *w, int at) {
    int i = 0;
    while (order[i] != w) i++;
    for (; i > at; i--) order[i] = order[i - 1];
    for (; i < at; i++) order[i] = order[i + 1];
    order[at] = w;
}
/* Program p asks for the pointer for w; last: with the serial of its last press or key. */
static void asks_pointer(int p, struct mwin *w, int last) {
    struct prog *q = &mp[p];
    uint32_t on = last || any(4) != 0, s = 0, known = serial_of[p + 1], n = acts[p + 1].n;
    int ok = 0, was = 0;
    if (!known) return;
    s = last && n ? acts[p + 1].serial[(n - 1) % 16] : !n || !any(8) ? 1 + any(known) : acts[p + 1].serial[any(n < 16 ? n : 16)];
    /* Its own press or key, and no press elsewhere since. (A key elsewhere doesn't refuse it: it could tell.)
     * With a key of its own it has the keyboard; the press before that may have been anywhere. */
    for (uint32_t age = 0; age + fresh[p] < 16 && age < n; age++)
        was |= acts[p + 1].serial[(n - 1 - age) % 16] == s && fake.now - acts[p + 1].time[(n - 1 - age) % 16] < 2000 * MS;
    ok = was && presses_at[p] == presses;
    if (was && !ok && on && !M.grab && M.on && prog_of(M.on) == p) went_on++;
    for (int b = 1; b <= 8; b++) ok |= M.got[b] && !M.new[b] && M.hold && prog_of(M.hold) == p && acts[p + 1].press[b] == s;
    PUT(q, WIN_POINTER_CAPTURE, serial_req, .id = w->id, .serial = s, .on = on);
    if (!on && M.capture == w) M.capture = 0;
    if (on && ok && !M.grab && M.on && prog_of(M.on) == p && on_screen(w)) M.capture = w;
}
/* One random request of program p: done by the model at once, as it is in a turn after
 * the devices. */
static void program_does(int p) {
    static const int size[4][2] = { { 30, 20 }, { 50, 40 }, { 12, 50 }, { 90, 9 } };
    struct mwin *w = &win[p][any(MWIN)];
    struct prog *q = &mp[p];
    if (!w->alive) {
        *w = (struct mwin){ .alive = 1, .nareas = -1, .id = next_id[p]++, .x = (int)any(SW) - 10, .y = (int)any(SH) - 10 };
        window(q, w->id);
        put_at(q, w->id, w->x, w->y);
        memmove(order + 1, order, (size_t)norder++ * sizeof *order);
        order[0] = w;
        return;
    }
    int what = (int)any(14);
    if (what > 11 || (M.capture && any(3))) what = 11;      /* asks for the pointer more often than programs would */
    switch (what) {
    case 0:
        if (any(3)) break;
        PUT(q, WIN_SURFACE_DESTROY, id, .id = w->id);
        m_forget(w);
        raise_to(w, --norder);
        w->alive = 0;
        break;
    case 1:
    case 2:
    case 3: {
        int k = (int)any(4);
        w->shown = 1;
        w->w = size[k][0], w->h = size[k][1];
        attach(q, w->id, (uint32_t)k + 1);
        commit(q, w->id);
        break;
    }
    case 4:
        w->shown = 0;
        attach(q, w->id, 0);
        commit(q, w->id);
        break;
    case 5:
    case 6:
        w->x = (int)any(SW + 30) - 30;
        w->y = (int)any(SH + 20) - 20;
        put_at(q, w->id, w->x, w->y);
        break;
    case 7:
        PUT(q, WIN_WINDOW_ORDER, window_order, .surface = w->id);
        raise_to(w, 0);
        break;
    case 8:
        PUT(q, WIN_WINDOW_ORDER, window_order, .surface = w->id, .below = 1);
        raise_to(w, norder - 1);
        break;
    case 9: {
        struct win_rect r[2];
        w->nareas = (int)any(4) - 1;
        if (w->nareas > 2) w->nareas = 2;
        for (int i = 0; i < w->nareas; i++) {
            w->area[i].x = (int)any(20), w->area[i].y = (int)any(20), w->area[i].w = 1 + (int)any(40), w->area[i].h = 1 + (int)any(40);
            r[i] = (struct win_rect){ w->area[i].x * WIN_FX, w->area[i].y * WIN_FX, w->area[i].w * WIN_FX, w->area[i].h * WIN_FX };
        }
        uint32_t n = w->nareas < 0 ? 0 : (uint32_t)w->nareas;
        CHECK(!win_put(&q->w, WIN_INPUT_AREA, &(struct win_rects){ .surface = w->id, .count = n, .all = w->nareas < 0 },
                       &(struct win_piece){ r, n * sizeof r[0] }, 1, 0, 0));
        commit(q, w->id);
        break;
    }
    case 10:
        w->nofocus = !any(4);
        PUT(q, WIN_WINDOW_SET, window_set, .surface = w->id, .what = WIN_SET_FLAGS, .flags = w->nofocus ? WIN_F_NO_FOCUS : 0);
        break;
    case 11: asks_pointer(p, w, 0); break;
    }
}

/* Now and then something happens that hardly comes by chance: a press on a window, which asks for the
 * pointer; the wheel or a press elsewhere; the pointer is back, and the window asks again. */
static struct { int stage, x, y; struct mwin *w; } plan;
static void push(int dev, int what, int a, int b) {
    if (what == 1) ev(dev, 1, (uint16_t)a, b);
    if (what == 2) ev(dev, 2, (uint16_t)a, b);
    if (what == 3) ev(dev, 3, (uint16_t)a, abs_of(b, a ? SH : SW));
    if (what == 4) sync_(dev);
    mev[dev][nmev[dev]++] = (struct mev){ what, a, b, fake.now };
}
static void plan_devices(void) {
    if (M.gone[MOUSE] || M.gone[TABLET]) plan.stage = 0;
    else if (!plan.stage && !any(15) && norder) {
        plan.w = order[any((uint32_t)norder)];
        plan.x = plan.w->x + (int)any(20), plan.y = plan.w->y + 5 + (int)any(5);
        if (plan.w->shown && plan.x >= 0 && plan.y >= 0 && plan.x < SW && plan.y < SH) plan.stage = 1;
    }
    if (!plan.stage) return;
    int there = plan.stage == 1 || plan.stage == 5;
    if (plan.stage == 1 || plan.stage == 3)
        for (int b = 0x110; b < 0x118; b++) push(MOUSE, 1, b, 0), push(TABLET, 1, b, 0);
    if (plan.stage % 2) {
        push(TABLET, 3, 0, there ? plan.x : (int)any(SW));
        push(TABLET, 3, 1, there ? plan.y : (int)any(SH));
        push(TABLET, 4, 0, 0);
    }
    if (plan.stage == 3 && any(2)) {
        fake.now += MS;
        push(MOUSE, 2, 8, 1);
        push(MOUSE, 4, 0, 0);
    } else if (plan.stage < 5 && plan.stage % 2) push(TABLET, 1, 0x110, 1), push(TABLET, 1, 0x110, 0), push(TABLET, 4, 0, 0);
}
static void plan_programs(void) {
    if ((plan.stage == 2 || plan.stage == 5) && plan.w->alive) asks_pointer(prog_of(plan.w), plan.w, 1);
    if (plan.stage) plan.stage = (plan.stage + 1) % 6;
}

static void model_start(void) {
    plan.stage = 0;
    with_times = 1;
    only_keys = !any(3);                        /* then the topmost window types when nobody does */
    up_with(4, SW, SH);
    memset(serial_of, 0, sizeof serial_of);
    memset(&M, 0, sizeof M);
    memset(win, 0, sizeof win);
    memset(acts, 0, sizeof acts);
    presses = 0;
    memset(presses_at, 0, sizeof presses_at);
    memset(moved, 0, sizeof moved);
    memset(fresh, 0, sizeof fresh);
    M.x = SW / 2, M.y = SH / 2, M.ax = M.ay = -1;
    norder = 0;
    bars = (int)any(2);
    if (bars) ws.scene.frame.hit = hits;
    for (int p = 0; p < MP; p++) {
        next_id[p] = 1;
        in(&mp[p], p + 1);
        picture(&mp[p], 1, 30, 20);
        picture(&mp[p], 2, 50, 40);
        picture(&mp[p], 3, 12, 50);
        picture(&mp[p], 4, 90, 9);
        go(&mp[p]);
        CHECK(turn());
        hears[p][0] = 0;
    }
}
static void model_end(void) {
    for (int p = 0; p < MP; p++) end(&mp[p]);
    CHECK(turn());
    CHECK(!ws.seat->on && !ws.seat->focus && !ws.seat->hold && !ws.seat->capture && !ws.seat->repeat);
    if (ws.seat->grabbed) seat_release(&ws, g1);
    down();
    with_times = only_keys = 0;
}

/* The page of each program says what is its own and nothing else. */
static void check_pages(void) {
    for (int p = 0; p < MP; p++) {
        struct win_state v = { 0 };
        const struct win_state *s = 0;
        for (int i = 0; i < ws.nclients; i++)
            if (ws.client[i]->pid == p + 1) s = ws.client[i]->state;
        int has = M.on && prog_of(M.on) == p, types = M.focus && prog_of(M.focus) == p;
        v.seq = s->seq;
        if (has) v.flags = 1, v.x = M.x * WIN_FX, v.y = M.y * WIN_FX, v.pointer_surface = M.on->id, v.buttons = (uint32_t)m_buttons();
        if (types) {
            v.flags |= 2;
            v.focus_surface = M.focus->id;
            for (int c = 0; c < KEY_CODES; c++) v.keys[c / 8] |= (uint8_t)(M.told[c] << c % 8);
        }
        if (types) v.mods = (uint32_t)m_mods();
        CHECK(!(s->seq & 1) && !memcmp(&v, s, sizeof v));
    }
}

static void test_random(long steps) {
    long events_ = 0, changes = 0, heard_ = 0, keys_ = 0;
    int failed_before = check_failures;
    for (long n = 0; n < steps && check_failures < failed_before + 5;) {
        model_start();
        for (int t = 0; t < 400 && check_failures < failed_before + 5; t++) {
            /* Between turns: another part takes the pointer, or lets go. */
            if (!any(40)) {
                int k = (int)any(3);
                struct mwin *w = norder ? order[any((uint32_t)norder)] : 0;
                if (k == 0) {
                    m_lost();
                    M.grab = 1;
                    seat_grab(&ws, &(struct ws_grab){ .u = g1 });
                } else if (k == 1 && w) {
                    const struct ws_surface *s = 0;
                    for (int i = 0; i < ws.nclients; i++)
                        if (ws.client[i]->pid == prog_of(w) + 1) s = session_surface(ws.client[i], w->id);
                    m_lost();
                    M.grab = 2;
                    M.to = w;
                    seat_grab(&ws, &(struct ws_grab){ .to = (struct ws_surface *)(uintptr_t)s, .u = g1 });
                } else {
                    M.grab = 0;
                    seat_release(&ws, g1);
                }
                for (int i = 0; i < ws.nclients; i++) out_send(&ws, ws.client[i]);     /* as the turn would that it was in */
            }
            fake.now += any(any(8) ? 60 : 900) * MS;
            if (!plan.stage) for (int i = (int)any(5); i--;) device_does((int)any(4)), events_++;
            plan_devices();
            if (!any(1500)) {
                int d = (int)any(4);
                /* Else it is seen a turn later; without a keyboard the desktop would end. */
                if (!M.gone[d] && !nmev[d] && (only_keys ? d != KBD : d != KBD || !M.gone[KBD2]) && !(d == KBD2 && M.gone[KBD])) {
                    fake_unplug(d);
                    M.gone[d] = 1;
                    mev[d][nmev[d]].time = fake.now;
                    mev[d][nmev[d]++].what = 6;
                }
            }
            /* The turn: the devices, one after the other; then the repeat; then the programs. */
            ws.now = fake.now;
            for (int d = 0; d < 4; d++)         /* each report ends in the same turn: M keeps no half of one */
                if (nmev[d] && !M.gone[d] && mev[d][nmev[d] - 1].what < 4) {
                    mev[d][nmev[d]].time = fake.now;
                    mev[d][nmev[d]++].what = 4;
                    sync_(d);
                }
            model_devices();
            if (M.repeat && fake.now >= M.repeat_at) {
                int m = m_mods(), c = keymap_us((uint32_t)M.repeat, (uint32_t)m).types ? (int)keymap_us((uint32_t)M.repeat, (uint32_t)m).types : 0;
                struct keymap_key k = keymap_us((uint32_t)M.repeat, (uint32_t)m);
                char tx[2] = { (char)c, 0 };
                M.t = fake.now;
                say(M.focus, 0, "again%u#%d'%s'%c%c:%x ", M.focus->id, M.repeat, tx, k.sym ? (int)k.sym : '~', k.sym_shift ? (int)k.sym_shift : '~', m);
                M.repeat_at = fake.now + 33 * MS;
            }
            /* What the presses of this turn were is known to the programs only after it. */
            plan_programs();
            for (int p = 0; p < MP; p++) {
                for (int i = (int)any(3); i--;) program_does(p), changes++;
                if (mp[p].w.len) go(&mp[p]);
            }
            if (!M.focus || M.focus->nofocus || !on_screen(M.focus)) {
                struct mwin *f = 0;
                for (int i = only_keys || (M.gone[MOUSE] && M.gone[TABLET]) ? norder : 0; i--;)
                    if (!order[i]->nofocus && on_screen(order[i])) f = order[i];
                m_focus(f);
            }
            if (M.capture && !on_screen(M.capture)) m_lost();
            M.t = M.at ? M.at : fake.now;
            settle();
            CHECK(turn());
            CHECK(!ws.seat->stale);             /* nothing waits for the next wake-up */
            n += 1;
            for (int p = 0; p < MP; p++) {
                const char *l = heard(&mp[p]);
                CHECK_STR(l, hears[p]);
                heard_ += l[0] != 0;
                keys_ += strstr(l, "down") != NULL;
                hears[p][0] = 0;
                moved[p] = 0;
                fresh[p] = 0;
            }
            memset(M.new, 0, sizeof M.new);
            check_pages();
            if (!(t % 8)) CHECK(all_drawn());
        }
        n = events_ + changes;
        model_end();
    }
    printf("random: %ld events of devices and %ld changes of windows, %ld lines heard, %ld of keys; %ld captures ended by the wheel, %ld refused after a press elsewhere\n",
           events_, changes, heard_, keys_, wheel_ends, went_on);
    CHECK(steps < 200000 || (wheel_ends > 20 && went_on > 20));
}

int main(int argc, char **argv) {
    test_pointer();
    test_buttons();
    test_order_in_a_turn();
    test_clicks();
    test_wheel();
    test_keys();
    test_keymap();
    test_repeat();
    test_focus();
    test_devices();
    test_leaving();
    test_capture();
    test_grab();
    test_parts();
    test_cursor();
    test_spying();
    test_times();
    test_capture_quiet();
    test_left_out();
    test_order_across();
    test_focus_gone();
    test_recent();
    test_locks();
    test_capture_wheel();
    test_random(argc > 1 ? atol(argv[1]) : 200000);
    CHECK_DONE("test_ws_seat");
}
