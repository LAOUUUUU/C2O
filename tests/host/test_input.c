/* Host tests for kernel/drivers/input_core.cpp (G3): event translation
 * (types carried or dropped, absolute axes scaled to 0..65535 from any
 * device range, clamping, empty ranges), device classification from the
 * supported-event bitmaps, the lock keys, and the event ring (order, the
 * full-ring rule with INPUT_F_DROPPED on the next SYNC, wrap-around),
 * plus 300,000 random events against a model under ASan/UBSan.
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "input.h"

static struct input_device_info tablet(int32_t min, int32_t max) {
    struct input_device_info i;
    memset(&i, 0, sizeof i);
    i.kinds = INPUT_KIND_TABLET;
    i.abs_min[0] = i.abs_min[1] = min;
    i.abs_max[0] = i.abs_max[1] = max;
    return i;
}

static void test_translate(void) {
    struct input_device_info kbd;
    memset(&kbd, 0, sizeof kbd);
    struct input_event e;
    CHECK(input_translate(&kbd, 1, KEY_A, 1, &e) == 1 && e.type == INPUT_KEY && e.code == KEY_A && e.value == 1);
    CHECK(input_translate(&kbd, 1, KEY_A, 2, &e) == 1 && e.value == 2);
    CHECK(input_translate(&kbd, 1, KEY_A, 7, &e) == 0);          /* not up, down or repeat */
    CHECK(input_translate(&kbd, 1, INPUT_KEY_MAX + 1, 1, &e) == 0);
    CHECK(input_translate(&kbd, 0, SYN_REPORT, 0, &e) == 1 && e.type == INPUT_SYNC && e.code == 0);
    CHECK(input_translate(&kbd, 0, 3, 0, &e) == 0);              /* other SYN codes */
    CHECK(input_translate(&kbd, 2, REL_X, -12, &e) == 1 && e.type == INPUT_REL && e.value == -12);
    CHECK(input_translate(&kbd, 2, REL_WHEEL_HI_RES, 120, &e) == 1 && e.code == REL_WHEEL_HI_RES);
    CHECK(input_translate(&kbd, 2, 0x10, 1, &e) == 0);           /* unknown axis */
    CHECK(input_translate(&kbd, 4, 4, 0x70004, &e) == 0);        /* EV_MSC: dropped */
    CHECK(input_translate(&kbd, 0x11, 1, 1, &e) == 0);           /* LED echoes: dropped */
    CHECK(input_translate(&kbd, 3, ABS_X, 5, &e) == 0);          /* no range known */

    struct input_device_info t = tablet(0, 32767);
    CHECK(input_translate(&t, 3, ABS_X, 0, &e) == 1 && e.type == INPUT_ABS && e.value == 0);
    CHECK(input_translate(&t, 3, ABS_X, 32767, &e) == 1 && e.value == INPUT_ABS_MAX);
    CHECK(input_translate(&t, 3, ABS_Y, 16384, &e) == 1 && e.code == ABS_Y && e.value == 32768);
    CHECK(input_translate(&t, 3, ABS_X, 32766, &e) == 1 && e.value == 65532);   /* 32766 * 65535 / 32767, floored */
    CHECK(input_translate(&t, 3, ABS_X, 1, &e) == 1 && e.value == 2);
    CHECK(input_translate(&t, 3, ABS_X, 40000, &e) == 1 && e.value == INPUT_ABS_MAX);   /* clamped */
    CHECK(input_translate(&t, 3, ABS_X, -5, &e) == 1 && e.value == 0);
    CHECK(input_translate(&t, 3, 2, 5, &e) == 0);                /* only x and y */
    t = tablet(0, 1000);                                         /* a range where the rounding shows */
    CHECK(input_translate(&t, 3, ABS_Y, 999, &e) == 1 && e.value == 65469);
    t = tablet(-1000, 1000);
    CHECK(input_translate(&t, 3, ABS_X, 0, &e) == 1 && e.value == 32767);
    t = tablet(INT32_MIN, INT32_MAX);
    CHECK(input_translate(&t, 3, ABS_X, INT32_MAX, &e) == 1 && e.value == INPUT_ABS_MAX);
    CHECK(input_translate(&t, 3, ABS_X, INT32_MIN, &e) == 1 && e.value == 0);
    t = tablet(5, 5);                                            /* empty range */
    CHECK(input_translate(&t, 3, ABS_X, 5, &e) == 0);
    t = tablet(9, 3);
    CHECK(input_translate(&t, 3, ABS_X, 5, &e) == 0);
}

static void test_classify(void) {
    uint8_t ev[4] = { 0 }, keys[96] = { 0 }, rel[2] = { 0 }, abs[8] = { 0 };
#define SET(b, n) ((b)[(n) / 8] |= (uint8_t)(1u << ((n) % 8)))
    CHECK(input_classify(ev, 4, keys, 96, rel, 2, abs, 8) == 0);
    SET(ev, 1);
    SET(keys, KEY_A);
    SET(keys, KEY_Z);
    CHECK(input_classify(ev, 4, keys, 96, rel, 2, abs, 8) == INPUT_KIND_KEYBOARD);
    memset(keys, 0, sizeof keys);
    SET(keys, BTN_LEFT);
    SET(ev, 2);
    SET(rel, REL_X);
    SET(rel, REL_Y);
    CHECK(input_classify(ev, 4, keys, 96, rel, 2, abs, 8) == INPUT_KIND_MOUSE);
    SET(ev, 3);
    SET(abs, ABS_X);
    SET(abs, ABS_Y);
    CHECK(input_classify(ev, 4, keys, 96, rel, 2, abs, 8) == (INPUT_KIND_MOUSE | INPUT_KIND_TABLET));
    /* Bitmaps too short to hold the bits: not that kind, no overread. */
    CHECK(input_classify(ev, 4, keys, 3, rel, 0, abs, 0) == 0);
    CHECK(input_classify(ev, 0, keys, 96, rel, 2, abs, 8) == 0);
    /* EV_REL without x and y (a wheel-only device) is not a mouse. */
    memset(rel, 0, sizeof rel);
    SET(rel, REL_WHEEL);
    memset(abs, 0, sizeof abs);
    CHECK(input_classify(ev, 4, keys, 96, rel, 2, abs, 8) == 0);
}

static void test_locks(void) {
    uint32_t l = 0;
    l = input_lock_update(l, KEY_CAPSLOCK, 1);
    CHECK(l == INPUT_LED_CAPS);
    CHECK(input_lock_update(l, KEY_CAPSLOCK, 0) == l);      /* release: nothing */
    CHECK(input_lock_update(l, KEY_CAPSLOCK, 2) == l);      /* repeat: nothing */
    l = input_lock_update(l, KEY_NUMLOCK, 1);
    l = input_lock_update(l, KEY_SCROLLLOCK, 1);
    CHECK(l == (INPUT_LED_CAPS | INPUT_LED_NUM | INPUT_LED_SCROLL));
    l = input_lock_update(l, KEY_CAPSLOCK, 1);
    CHECK(l == (INPUT_LED_NUM | INPUT_LED_SCROLL));
    CHECK(input_lock_update(l, KEY_A, 1) == l);
}

static struct input_event ev(uint16_t type, uint16_t code, int32_t v) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.code = code;
    e.value = v;
    return e;
}

static void test_ring(void) {
    static struct input_ring r;
    input_ring_init(&r);
    struct input_event e, got;
    CHECK(input_ring_pop(&r, &got) == 0);
    for (int i = 0; i < INPUT_QUEUE; i++) {
        e = ev(INPUT_REL, REL_X, i);
        CHECK(input_ring_push(&r, &e) == 1);
    }
    e = ev(INPUT_REL, REL_X, -1);
    CHECK(input_ring_push(&r, &e) == 0 && r.dropped == 1);
    e = ev(INPUT_SYNC, 0, 0);
    CHECK(input_ring_push(&r, &e) == 0 && r.dropped == 2);
    CHECK(input_ring_pop(&r, &got) == 1 && got.value == 0);
    e = ev(INPUT_REL, REL_Y, 5);                 /* after a drop, only a SYNC goes in */
    CHECK(input_ring_push(&r, &e) == 0);
    e = ev(INPUT_SYNC, 0, 0);
    CHECK(input_ring_push(&r, &e) == 1);
    for (int i = 1; i < INPUT_QUEUE; i++) CHECK(input_ring_pop(&r, &got) == 1 && got.value == i);
    CHECK(input_ring_pop(&r, &got) == 1 && got.type == INPUT_SYNC && (got.flags & INPUT_F_DROPPED));
    CHECK(input_ring_pop(&r, &got) == 0);
    e = ev(INPUT_SYNC, 0, 0);
    input_ring_push(&r, &e);
    CHECK(input_ring_pop(&r, &got) == 1 && !(got.flags & INPUT_F_DROPPED));

    /* Random pushes and pops against a model; the counters wrap. */
    srand(9);
    input_ring_init(&r);
    r.head = r.tail = 0xfffffff0u;
    struct input_event model[INPUT_QUEUE];
    int mh = 0, mn = 0, lost = 0;
    for (int op = 0; op < 300000; op++) {
        if (rand() % 3) {
            e = ev(rand() % 4 == 0 ? INPUT_SYNC : INPUT_KEY, (uint16_t)(rand() % 100), op);
            int want;
            if (mn == INPUT_QUEUE || (lost && e.type != INPUT_SYNC)) {
                want = 0;
                lost = 1;
            } else {
                want = 1;
                if (e.type == INPUT_SYNC && lost) e.flags = INPUT_F_DROPPED;
                if (e.type == INPUT_SYNC) lost = 0;
                model[(mh + mn++) % INPUT_QUEUE] = e;
                e.flags = 0;
            }
            CHECK(input_ring_push(&r, &e) == want);
        } else {
            int g = input_ring_pop(&r, &got);
            CHECK(g == (mn > 0));
            if (g) {
                CHECK(got.value == model[mh].value && got.type == model[mh].type && got.flags == model[mh].flags);
                mh = (mh + 1) % INPUT_QUEUE;
                mn--;
            }
        }
    }
}

static void test_keymap(void) {
    /* Every printable character from the codes and Shift (US layout). */
    static const char plain[] = "1234567890-=qwertyuiop[]asdfghjkl;'`\\zxcvbnm,./ ";
    static const char shifted[] = "!@#$%^&*()_+QWERTYUIOP{}ASDFGHJKL:\"~|ZXCVBNM<>? ";
    static const uint16_t codes[] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21, 22, 23, 24,
                                      25, 26, 27, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 43, 44, 45,
                                      46, 47, 48, 49, 50, 51, 52, 53, 57 };
    CHECK(sizeof codes / sizeof codes[0] == sizeof plain - 1 && sizeof plain == sizeof shifted);
    for (unsigned i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        CHECK(input_key_char(codes[i], 0, 0) == plain[i]);
        CHECK(input_key_char(codes[i], INPUT_MOD_LSHIFT, 0) == shifted[i]);
        CHECK(input_key_char(codes[i], INPUT_MOD_RSHIFT, 0) == shifted[i]);
    }
    /* Caps Lock: letters only, and Shift undoes it. */
    CHECK(input_key_char(KEY_A, 0, INPUT_LED_CAPS) == 'A');
    CHECK(input_key_char(KEY_A, INPUT_MOD_LSHIFT, INPUT_LED_CAPS) == 'a');
    CHECK(input_key_char(2, 0, INPUT_LED_CAPS) == '1');
    /* Control codes. */
    CHECK(input_key_char(46, INPUT_MOD_LCTRL, 0) == 3);      /* Ctrl-C */
    CHECK(input_key_char(32, INPUT_MOD_RCTRL, 0) == 4);      /* Ctrl-D */
    CHECK(input_key_char(22, INPUT_MOD_LCTRL | INPUT_MOD_LSHIFT, 0) == 21);   /* Ctrl-U */
    CHECK(input_key_char(2, INPUT_MOD_LCTRL, 0) == -1);      /* Ctrl-1: nothing */
    CHECK(input_key_char(KEY_ENTER, 0, 0) == '\r' && input_key_char(KEY_BACKSPACE, 0, 0) == 0x7f);
    CHECK(input_key_char(KEY_TAB, 0, 0) == '\t' && input_key_char(KEY_ESC, 0, 0) == 0x1b);
    CHECK(input_key_char(KEY_A, INPUT_MOD_LALT, 0) == -1);   /* Alt combinations: not typed */
    /* The keypad: digits with Num Lock, nothing without; operators always. */
    CHECK(input_key_char(79, 0, INPUT_LED_NUM) == '1' && input_key_char(79, 0, 0) == -1);
    CHECK(input_key_char(82, 0, INPUT_LED_NUM) == '0' && input_key_char(83, 0, INPUT_LED_NUM) == '.');
    CHECK(input_key_char(55, 0, 0) == '*' && input_key_char(74, 0, 0) == '-' && input_key_char(78, 0, 0) == '+');
    CHECK(input_key_char(98, 0, 0) == '/' && input_key_char(96, 0, 0) == '\r');
    /* Keys that type nothing. */
    static const uint16_t none[] = { KEY_LEFTSHIFT, KEY_LEFTCTRL, KEY_LEFTALT, KEY_CAPSLOCK, KEY_F1, KEY_UP, 0,
                                     BTN_LEFT, INPUT_KEY_MAX, 0xffff };
    for (unsigned i = 0; i < sizeof none / sizeof none[0]; i++) CHECK(input_key_char(none[i], 0, 0) == -1);
    /* Modifiers follow presses and releases, left and right apart. */
    uint32_t m = 0;
    m = input_mod_update(m, KEY_LEFTSHIFT, 1);
    m = input_mod_update(m, KEY_RIGHTSHIFT, 1);
    m = input_mod_update(m, KEY_LEFTSHIFT, 0);
    CHECK(m == INPUT_MOD_RSHIFT);
    m = input_mod_update(m, KEY_RIGHTCTRL, 1);
    m = input_mod_update(m, KEY_RIGHTCTRL, 2);                /* repeat: still down */
    CHECK(m == (INPUT_MOD_RSHIFT | INPUT_MOD_RCTRL));
    m = input_mod_update(m, KEY_A, 1);
    m = input_mod_update(m, KEY_RIGHTALT, 1);
    m = input_mod_update(m, KEY_LEFTALT, 1);
    m = input_mod_update(m, KEY_LEFTCTRL, 1);
    CHECK(m == (INPUT_MOD_RSHIFT | INPUT_MOD_CTRL | INPUT_MOD_ALT));
    m = input_mod_update(m, KEY_RIGHTSHIFT, 0);
    m = input_mod_update(m, KEY_RIGHTCTRL, 0);
    m = input_mod_update(m, KEY_LEFTCTRL, 0);
    m = input_mod_update(m, KEY_RIGHTALT, 0);
    m = input_mod_update(m, KEY_LEFTALT, 0);
    CHECK(m == 0);
}

int main(void) {
    test_keymap();
    test_translate();
    test_classify();
    test_locks();
    test_ring();
    CHECK_DONE("test_input");
}
