/* The pointer and the keyboard (G9.4): ws.seat and ws_client.seat_own. seat.c has
 * who gets them, keymap.c what a key types, cursor.c the pointer's picture. The
 * calls for the other parts are in ws.h. Our own code. */
#ifndef C2O_WS_SEAT_H
#define C2O_WS_SEAT_H
#include "ws.h"

/* Codes are the numbers virtio-input carries: a key's position, or a button. */
#define KEY_CODES   768                        /* as many bits as win_state.keys has */
#define KEY_BACKSPACE 14
#define KEY_CAPS    58
#define KEY_NUM     69
#define BTN_FIRST   0x110                      /* left, right, middle, back, forward, and more */
#define BTN_CODES   8
/* The whole block from 0x100 to 0x15f is buttons of some device: never a key. */
#define KEY_NOT_FROM 0x100
#define KEY_NOT_TO   0x160

#define SEAT_LEAVE_NS  1000000000ull           /* Ctrl, Alt and Backspace held this long end the desktop: */
#define SEAT_LEFT      2                       /* ws.stop is this then */
#define SEAT_RECENT_NS 2000000000ull           /* "a short while ago": what the user did counts so long */
#define SEAT_RECENT    16                      /* and only the last ones of a program */
#define SEAT_NOTCH     48                      /* units a notch of the wheel scrolls */
#define SEAT_NEAR      4                       /* units two presses of a double click may be apart */

/* ---- the pointer's picture (cursor.c) ---- */
#define CURSOR_GRID 26                         /* units: a shape of ours is at most this wide and high */
#define CURSOR_PX   64                         /* pixels: so it is never drawn larger than twice that */
#define CURSOR_MAX  128                        /* units: a program's picture that is larger isn't shown */
struct cursor {
    /* What is on the screen from the next frame on. s: the program's picture is
     * its; NULL: the shape of ours. at: empty, nothing is drawn. */
    const struct ws_surface *s;
    uint32_t shape;
    struct ws_box at;
    /* The last shape of ours that was drawn, at a scale: how much of each pixel
     * is the fill, and how much the shape with its outline. */
    uint32_t have, scale;
    int32_t size;                              /* pixels, both ways */
    uint8_t fill[CURSOR_PX * CURSOR_PX], all[CURSOR_PX * CURSOR_PX];
};
/* The pointer is at x, y and looks like `shape`, or as the picture s has set. What
 * changes on the screen is drawn again. */
void cursor_set(struct ws *w, struct cursor *c, int32_t x, int32_t y, uint32_t shape, const struct ws_surface *s);
void cursor_hide(struct ws *w, struct cursor *c);
void cursor_draw(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b);

/* ---- what a key types (keymap.c) ---- */
struct keymap_key {
    uint32_t sym, sym_shift;                   /* alone, and with Shift: a character, or 0 */
    uint32_t types;                            /* with these modifiers, or 0 */
};
struct keymap_key keymap_us(uint32_t code, uint32_t mods);     /* mods: WIN_MOD_* */
uint32_t keymap_mod(uint32_t code);            /* the WIN_MOD_* a key holds (not the locks), or 0 */

/* ---- seat.c ---- */
/* Read at once of a device (the kernel gives no more), and how often in a turn: more than it keeps
 * for one (512). */
#define SEAT_AT_ONCE 32
#define SEAT_ROUNDS  17
struct seat_device {
    int32_t fd;                                /* -1: it is gone */
    uint32_t kind;                             /* WS_DEV_KEYS, WS_DEV_POINTER */
    /* What was read and hasn't happened yet: ev[at..n). The first `sure` are from an earlier
     * turn. dry: there is no more in this one. */
    uint16_t at, n, sure, rounds;
    int dry;
    struct ws_input ev[SEAT_AT_ONCE];
    int32_t dx, dy;                            /* moved since the last SYNC */
    int32_t ax, ay;                            /* 0..65535 since then, or -1 */
    int32_t wheel[2], fine[2];                 /* notches, and 1/120 of them, since then: across, and up */
    uint8_t held[KEY_CODES / 8];               /* its keys and buttons that are down */
};
struct seat {
    struct seat_device dev[WS_MAX_INPUTS];
    int ndev;
    int stale;                                 /* something changed: seat_settle has to look again */

    /* The pointer. */
    int seen;                                  /* it was used: until then there is none on the screen */
    int32_t x, y;                              /* pixels, on the screen */
    uint64_t at;                               /* when it moved, if nobody was told since; else 0 */
    uint64_t moved;                            /* the oldest move that isn't on the screen yet; 0: none */
    uint32_t buttons;                          /* held: bit n for button n */
    struct ws_surface *on;                     /* who has it: got ENTER and no LEAVE yet */
    int32_t on_x, on_y;                        /* and was told it is here */
    int pressed;                               /* a button is held, and the pointer is hold's meanwhile */
    struct ws_surface *hold;                   /* NULL: nobody's */
    struct ws_surface *capture;                /* POINTER_CAPTURE */
    struct ws_grab grab;
    int grabbed;                               /* there is one */
    int32_t grab_x, grab_y;                    /* where it was told the pointer is */
    struct { struct ws_client *c; uint32_t serial; } press[WIN_BTN_COUNT];     /* who got it, while it is held */
    struct { struct ws_surface *f; uint32_t part; } left;      /* what of a frame the left button is held on */
    struct { const struct ws_surface *s; uint32_t button, n; uint64_t time; int32_t x, y; } click;     /* the last press */

    /* The keyboard. */
    uint32_t mods;
    uint32_t told_mods;                        /* as focus was told */
    int ask;                                   /* the lights have to be looked up, once all is read */
    uint32_t acts, presses;                    /* presses and keys so far, of all programs and of nobody; presses alone */
    struct ws_surface *focus;
    uint8_t told[KEY_CODES / 8];               /* keys focus got DOWN for, and no UP yet */
    uint32_t repeat;                           /* the key that repeats, or 0 */
    uint64_t repeat_at;
    uint64_t leave_at;                         /* when the desktop ends if the three keys stay down; 0: they aren't */

    struct cursor cursor;
};
/* What a program was sent, from its room. */
struct seat_client {
    struct { uint32_t serial; uint64_t time; } did[SEAT_RECENT];       /* presses and keys, the last is next - 1 */
    uint32_t next;
    uint32_t act, press;                       /* seat.acts and seat.presses at the last one */
};

int seat_open(struct ws *w, struct seat *s);   /* finds the devices: WS_OK, or WS_BAD: they can't be used */
int seat_present(const struct ws *w);          /* there is a keyboard or a pointer */
int seat_pointer(const struct ws *w);          /* there is a pointer */
int seat_wait(const struct ws *w, struct ws_wait *it);         /* what to wait for: how many */
void seat_input(struct ws *w);                 /* everything the devices have */
void seat_change(struct ws *w, const struct ws_change *ch);    /* after the scene's */
void seat_settle(struct ws *w);                /* before a frame: the pointer on what is there now, the state pages */
void seat_resize(struct ws *w);                /* the screen has another size */
void seat_shown(struct ws *w, uint64_t time);  /* a frame is on the screen */
uint64_t seat_deadline(const struct ws *w);
#endif
