/* The window server's shared header (G9, decision 035,
 * docs/modules/window-server.md): what its parts hold and call. This is the
 * contract the parts are built on side by side. Our own code.
 *
 *   main.c     the loop, one call per part; who is connected
 *   session.c  one program's protocol state: packets in, changes out
 *   outq.c     one program's events: how they get out
 *   scene.c    the windows on the desktop, what has to be drawn again, what is at a point
 *   damage.c   the few boxes that is kept in
 *   compose.c  scene -> pixels
 *   pace.c     when a frame is made, and who is told of it (pace.h)
 *   seat.c     the pointer and the keyboard: who gets them (G9.4; until then nobody)
 *   sys.c      the system: channels, memory, the screen, the clock
 *   server.c   main(), and what is printed
 *
 * Everything but the last two is free of system calls and reaches the system
 * only through struct ws_sys, so the host tests run the same code with a screen
 * in memory and a clock that moves when told.
 *
 * Rules every part keeps:
 *  - One thread. Nothing blocks but ws_sys.wait (and flush, for as long as the
 *    device takes).
 *  - What a program sent is checked before it is used, and a program's error
 *    ends only that program's connection (session_fail).
 *  - A program's memory (struct ws_pool) may change at any moment, also while
 *    it is read. Read each pixel once, into memory of our own, and never let a
 *    value from there choose an address or a length.
 *  - Lengths and places from programs are win_proto.h's 1/256 units; struct
 *    ws_box and everything named px is whole pixels of the screen.
 *  - A part changes only its own fields; the others are marked with whose they
 *    are.
 *  - This file is settled for G9.2 to G9.7. A new part keeps what it needs in
 *    structs of its own header; ws.h has the pointers to them (struct wm and so
 *    on), so parts can be built side by side. Who may add what:
 *    docs/modules/window-server.md, "Who builds what". */
#ifndef C2O_WS_H
#define C2O_WS_H
#include <stddef.h>
#include <stdint.h>
#include "heap.h"
#include "win_codec.h"

/* ---- limits ---- */
/* wait_many takes 64 things: these, the way in, the lifeline, and up to 16
 * input devices. */
#define WS_MAX_CLIENTS   40
#define WS_MAX_INPUTS    16
#define WS_WAIT_MAX      64
_Static_assert(WS_MAX_CLIENTS + WS_MAX_INPUTS + 2 <= WS_WAIT_MAX, "all of it fits one wait");
#define WS_PROCESS_CLIENTS 4                 /* connections of one process */
#define WS_MAX_POOL_BYTES (256ull << 20)     /* one program's shared memory */
/* One program's turn before the next one has its own. */
#define WS_TURN_PACKETS  8
#define WS_TURN_CONNECTS 64
#define WS_RETRY_NS      10000000ull         /* before asking again for what the kernel had no room for */
#define WS_NEVER         (~0ull)
#define WS_OUTPUT_ID     (WIN_SERVER_ID + 1) /* the one screen */

/* ---- the system (sys.c, or the tests' own) ---- */
enum ws_result {
    WS_OK = 0,
    WS_AGAIN = 1,      /* not now: nothing there, or no room. wait tells when */
    WS_NOMEM = 2,      /* no memory just now. wait does NOT tell: try after WS_RETRY_NS */
    WS_STALE = 3,      /* the screen has another size now: call screen again */
    WS_GONE = -1,      /* the other side is closed, or it never was a channel */
    WS_BAD = -2,       /* refused, and it would be again */
};

struct ws_msg {        /* one channel message */
    uint8_t *buf;      /* the caller's, WIN_PACKET_BYTES long */
    uint32_t len;
    uint32_t nfds;
    int32_t fds[WIN_PACKET_FDS];   /* the receiver's from now on. -1: taken out of the message */
    int32_t pid;       /* who wrote it; filled in by the kernel */
};

#define WS_READ  1u
#define WS_WRITE 2u
#define WS_HUP   4u    /* told unasked */
struct ws_wait { int32_t fd; uint32_t want, got; };

struct ws_input {      /* as /dev/input has them (struct c2o_input_event) */
    uint64_t time;
    uint16_t device, type, code;
    uint16_t dropped;  /* 1: events were lost before this one */
    int32_t value;
};

#define WS_DEV_KEYS    1u
#define WS_DEV_POINTER 2u
#define WS_DEV_CAPS    4u                      /* that light is on */
#define WS_DEV_NUM     8u

struct ws_box { int32_t x0, y0, x1, y1; };   /* pixels, x1 and y1 outside; empty unless x0 < x1 and y0 < y1 */

struct ws_screen {     /* our buffer for it; nothing is seen before flush */
    uint32_t *px;      /* 0x00RRGGBB */
    int32_t w, h;
    int32_t stride;    /* in pixels */
    uint32_t generation;
    char name[32];
};

struct ws_sys {
    void *u;                                   /* first argument of every call */
    uint64_t (*now)(void *u);                  /* CLOCK_MONOTONIC, ns */
    /* Until one of the items is ready or the time has come (WS_NEVER: no
     * time). Fills in `got`. WS_BAD: a descriptor can't be waited on. */
    int (*wait)(void *u, struct ws_wait *items, int n, uint64_t deadline);
    void *(*pages)(void *u, size_t bytes);     /* cleared; NULL: no memory */
    void (*pages_free)(void *u, void *p, size_t bytes);
    /* Descriptors. recv: WS_OK, WS_AGAIN, WS_NOMEM, WS_GONE. send: WS_OK (it took the
     * descriptors), WS_AGAIN, WS_NOMEM, WS_GONE (they are still ours). Neither
     * does anything to a descriptor that isn't a channel but say WS_GONE. */
    int (*recv)(void *u, int32_t ch, struct ws_msg *m);
    int (*send)(void *u, int32_t ch, const void *buf, uint32_t len, const int32_t *fds, uint32_t nfds);
    void (*close)(void *u, int32_t fd);        /* also of what a program sent */
    /* A program's shared memory, read-only: WS_OK, WS_NOMEM, WS_BAD (no such
     * object, or it is smaller). The descriptor stays the caller's. */
    int (*pool_map)(void *u, int32_t fd, uint64_t bytes, const uint8_t **at);
    void (*pool_unmap)(void *u, const uint8_t *at, uint64_t bytes);
    /* A new state page, cleared: ours to write, *fd a read-only descriptor for
     * the program. WS_OK or WS_NOMEM. */
    int (*state_new)(void *u, struct win_state **page, int32_t *fd);
    void (*state_free)(void *u, struct win_state *page);
    /* A buffer for the screen as it is now; the one *s held goes back. */
    int (*screen)(void *u, struct ws_screen *s);
    /* Show the boxes (inside the screen, not empty, n >= 1): WS_OK, WS_AGAIN
     * (the device is busy: after WS_RETRY_NS), WS_STALE, WS_BAD. */
    int (*flush)(void *u, const struct ws_screen *s, const struct ws_box *b, int n);
    int (*alive)(void *u, int32_t pid);        /* 0: there is no such process any more */
    /* G9.4 fills these two in (NULL until then). inputs: the input devices we
     * were started with, up to max descriptors, how many there are. Asked once,
     * when the seat is made; they stay open to the end. WS_BAD: they can't be used safely, so the server
     * must not start. */
    int (*inputs)(void *u, int32_t *fds, int max);
    /* Up to max events of the input device behind fd: how many there were, or
     * WS_GONE. */
    int (*input)(void *u, int32_t fd, struct ws_input *ev, int max);
    /* What the input device behind fd is, and which lock keys are on: WS_DEV_*. The lights
     * are one state for all keyboards, as of now: with presses that are still to be
     * read. 0: it can't say. May be NULL (G9.4). */
    uint32_t (*device)(void *u, int32_t fd);
};

/* ---- damage: what has to be drawn again (damage.c) ---- */
#define WS_DAMAGE_MAX 16
struct ws_damage { int n; struct ws_box box[WS_DAMAGE_MAX]; };   /* not empty, inside the screen */
void damage_add(struct ws_damage *d, struct ws_box b);   /* b: inside the screen, or empty */

/* ---- one program's things (session.c) ---- */
struct ws;
struct ws_client;
struct ws_surface;
/* Later parts' own, each in its own header. What belongs to one surface or one
 * program comes from that program's room (heap_alloc(n, &c->room)), so it
 * pays for it. The part gives a surface's back at WS_GONE_SURFACE; the rest goes with
 * the program. */
struct seat;  struct seat_client;  struct seat_surface;     /* seat.h (G9.4) */
struct wm;    struct wm_window;                             /* wm.h (G9.5) */
struct pace;  struct pace_surface;                          /* pace.h (G9.3) */
struct frame; struct frame_window;                          /* frame.h (G9.6) */
struct popup; struct popup_surface;                         /* popup.h (G9.7) */

/* The objects of one kind. Each has a slot that never moves while it lives; the
 * index is in the order of the ids and says which slot. `last` is the highest
 * id ever used: one above it was never made, one up to it that isn't here is
 * gone. A slot may outlive its id: a destroyed pool stays mapped as long as it
 * has buffers. So what there is, for limits, is ids_held, not n. */
struct ws_ref { uint32_t id, slot; };
struct ws_ids {
    uint32_t last;
    uint16_t max;                              /* slots there are */
    uint16_t n;                                /* ids in ref */
    uint16_t made, nfree;                      /* slots used so far, and those of them in `free` */
    struct ws_ref *ref;
    uint16_t *free;
};
static inline uint32_t ids_held(const struct ws_ids *t) { return (uint32_t)t->made - t->nfree; }

struct ws_pool {
    const uint8_t *at;                         /* NULL: a free slot */
    uint64_t bytes;
    uint32_t uses;                             /* its buffers, and 1 until it is destroyed: 0 unmaps it */
};
struct ws_buffer {
    uint32_t id;
    uint32_t w, h, stride, format;             /* checked: all of it is inside the pool */
    const uint8_t *at;                         /* the first row; good for as long as the buffer is */
    struct ws_pool *pool;
    /* How many surfaces show it, have it pending, or have it as their mask or
     * cursor. When that ends and it was in use (owed), the program gets one
     * BUFFER_RELEASE. */
    uint32_t uses;
    int owed;
};

/* Lists from a program, copied into its room, as it sent them: in units of the
 * surface, not clipped to it. */
struct ws_rects { struct win_rect *r; uint32_t n; int all; };   /* all: the whole surface, and n is 0 */
struct ws_glass { struct win_glass *r; uint32_t n; struct ws_buffer *mask; };   /* mask: A8, or NULL */

/* What a surface shows: `next` collects requests, COMMIT makes it `cur`. */
#define WS_HAS_BUFFER 1u
#define WS_HAS_OPAQUE 2u
#define WS_HAS_INPUT  4u
#define WS_HAS_GLASS  8u
struct ws_content {
    uint32_t what;                             /* WS_HAS_*: next: asked for since the last COMMIT; cur: what that
                                                * one changed (0: nothing but the fields below the lists) */
    struct ws_buffer *buffer;                  /* NULL: nothing, it isn't shown */
    uint32_t scale;
    struct win_rect src;                       /* w 0: the whole buffer */
    int32_t dst_w, dst_h;                      /* 0: from the buffer's size and scale */
    struct ws_rects opaque;                    /* at first none */
    struct ws_rects input;                     /* at first all */
    struct ws_glass glass;
    struct ws_rects damage;                    /* cur: of the last COMMIT alone */
    uint32_t configure;                        /* cur: the CONFIGURE the last COMMIT answered, or 0 */
};
/* A FRAME request. The first `nframes` were committed (with commit number
 * `commit`) and wait for their answer, the next `nasked` for the next COMMIT. */
struct ws_token { uint64_t token; uint32_t want, commit; };   /* want: WIN_WANT_* */

struct ws_edges { int32_t left, top, right, bottom; };

struct ws_surface {
    /* ---- session.c's ---- */
    uint32_t id, role;
    struct ws_client *client;
    /* What it is on (popup, sub) or its owner (window), or NULL; and what is on
     * it, linked by prev and sibling. When it is destroyed they go first. The
     * order among the subs is the one asked for so far, the lowest first: it
     * holds from this surface's next COMMIT. Draw them by their z. */
    struct ws_surface *parent, *child, *last, *prev, *sibling;
    struct ws_content cur, next;
    uint32_t commits;                          /* how many there were */
    struct ws_token frame[WIN_MAX_FRAMES];
    uint32_t nframes, nasked;
    uint32_t configure, answered;              /* the last CONFIGURE sent, and answered by a COMMIT; 0: none. Each
                                                * surface counts its own from 1, so all up to it were sent to it */
    /* A sub's place on its parent, in units, as the parent's last COMMIT made
     * it. z: above (> 0) or below (< 0) the parent, each sub another; 0: not
     * placed yet. The other three are for the parent's next one. */
    int32_t x, y, z;
    int32_t next_x, next_y;
    int under;
    /* Settings: they hold at once (WS_SET). */
    struct win_window_set set;                 /* all of them, whatever the last request had */
    uint32_t owner_flags;                      /* WIN_OWNER_* */
    char *title;                               /* no NUL; NULL: none */
    uint32_t title_len, nareas;
    struct win_area *areas;
    struct win_popup_place popup;              /* surface 0: not asked for yet */
    struct { uint32_t shape; struct ws_buffer *buffer; uint32_t scale; int32_t hot_x, hot_y; } cursor;
                                               /* the picture if there is one, else the shape; 0: arrow */

    /* ---- the window rules' (wm.c from G9.5; until then main.c and scene.c) ---- */
    struct { struct win_rect r; uint32_t states; struct ws_edges frame; } want;
                                               /* what session_configure tells it: win_configure's r, states and
                                                * the frame's sides, in units */
    int32_t px, py;                            /* where its top left corner is, in pixels of the screen */
    int placed;                                /* px and py count: scene.c doesn't choose */
    int hidden;                                /* not shown, whatever it has (minimised) */

    /* ---- the drawn frame's (frame.c from G9.6) ---- */
    struct ws_edges margin;                    /* pixels drawn around the content: frame and shadow */

    /* ---- scene.c's: only while it is in the scene, WS_NEW to WS_GONE_SURFACE ---- */
    struct ws_surface *above, *below;
    struct ws_box at;                          /* where its content is on the screen; empty: not shown */
    struct ws_box whole;                       /* the same with its margin */

    /* ---- later parts' own ---- */
    struct seat_surface *seat_own;
    struct wm_window *wm_own;
    struct pace_surface *pace_own;
    struct frame_window *frame_own;
    struct popup_surface *popup_own;
};

/* Events on their way to one program: outq.c's alone, others call out_*. The
 * queue is records as they will be sent, one after the other. Event i is
 * q[at[i]..at[i+1]); those before `from` are sent, and `gone` of the others
 * were joined into a later one. */
#define WS_OUT_EVENTS 1024
#define WS_OUT_BYTES  (128u << 10)
struct ws_out {
    uint64_t retry;                            /* the kernel had no memory: not before this; else 0 */
    uint64_t looked;                           /* when its process was last seen alive */
    uint64_t pinged, ping;                     /* when the last PING was asked for, and its token; 0: none yet */
    int waiting;                               /* for the answer to it */
    int input;                                 /* it got input since */
    int news;                                  /* there was something to tell it in this turn */
    uint32_t from, n, gone;
    uint32_t nfds;
    int32_t fds[WIN_PACKET_FDS];               /* those of the events, in order */
    uint32_t at[WS_OUT_EVENTS + 2];            /* one more than may wait: it could still join another */
    uint64_t key[WS_OUT_EVENTS + 1];           /* what it is about (outq.c); 0: joined */
    uint8_t q[WS_OUT_BYTES] __attribute__((aligned(8)));
};

/* Each program has its own block of WS_CLIENT_BYTES from ws_sys.pages, given
 * back at once when it goes. The tables are as long as the protocol allows, but
 * a page costs memory only once it is touched. What is left of the block is the
 * program's room: lists, titles and later parts' things. A program that fills
 * it ends (WIN_E_MEMORY). Pointers hold until the object goes: a surface until
 * its WS_GONE_SURFACE has been passed on; a buffer while a surface has it (the
 * changes say when one doesn't any more). */
#define WS_CLIENT_BYTES (1u << 20)
#define WS_ROOM_MIN     (376u << 10)           /* so ws_out can have a queue of 128 KiB (G9.2) */
struct ws_client {
    int32_t ch;                                /* our end of its channel */
    int32_t pid;                               /* who connected: every packet must be from it */
    int hello;                                 /* HELLO was accepted */
    int over;                                  /* main.c ends it at the next chance */
    int silent;                                /* a PING wasn't answered in time (outq.c from G9.2) */
    uint64_t read_after;                       /* main.c's: no memory to read its channel before this; else 0 */
    struct win_state *state;                   /* the page it can read; seat.c writes it from G9.4 */
    uint64_t activation;                       /* HELLO's token, or 0 */
    char app[WIN_MAX_NAME + 1];                /* what it calls itself */
    uint64_t pool_bytes;
    uint64_t pong;                             /* the last PONG's token */
    uint32_t serial;                           /* the last one given out */
    struct win_reader in;                      /* the packet being handled */
    int reading;
    struct win_record rec;                     /* the request being handled */
    /* A destroy under way: one change for each session_step. */
    struct ws_surface *doomed, *gone;          /* the surface it is about; the one just passed on */
    struct ws_buffer *dying;
    uint32_t dying_at;                         /* the surfaces before this no longer have it */
    struct seat_client *seat_own;
    struct heap room;
    struct ws_ids pools, buffers, surfaces, offers;   /* offers: only the ids, what they hold is a later part's */
    struct ws_ref pool_ref[WIN_MAX_POOLS], buffer_ref[WIN_MAX_BUFFERS], surface_ref[WIN_MAX_SURFACES];
    struct ws_ref offer_ref[WIN_MAX_OFFERS];
    uint16_t offer_free[WIN_MAX_OFFERS];
    uint16_t pool_free[WIN_MAX_POOLS], buffer_free[WIN_MAX_BUFFERS], surface_free[WIN_MAX_SURFACES];
    struct ws_out out;
    struct ws_pool pool[WIN_MAX_POOLS];
    struct ws_buffer buffer[WIN_MAX_BUFFERS];
    struct ws_surface surface[WIN_MAX_SURFACES];
};
_Static_assert(sizeof(struct ws_client) + WS_ROOM_MIN <= WS_CLIENT_BYTES, "a client's state fits its block");

/* What the session tells the other parts, one at a time and in order. One
 * request can give several: a surface goes after everything on it, a buffer
 * leaves every surface that has it. */
enum ws_change_kind {
    WS_NEW = 1,        /* s was created */
    WS_COMMIT,         /* s->cur is new, cur.what says what of it, and so are the places of the subs on it.
                        * Also when its buffer was destroyed */
    WS_GONE_SURFACE,   /* s is about to go, nothing is on it any more: forget it now */
    WS_SET,            /* a setting of s changed: `op` is the request that sets it (WIN_WINDOW_SET, _TITLE, _AREAS,
                        * _OWNER, WIN_POPUP_PLACE, WIN_CURSOR, WIN_CURSOR_IMAGE). rec may be NULL: its owner or
                        * its cursor's buffer went */
    WS_ASK,            /* a request this side has no state for: rec holds it, already checked. s: the surface it
                        * names, NULL for MENU, OFFER_*, CLIPBOARD_SET and DROP_* that name none */
};
struct ws_change {
    enum ws_change_kind kind;
    uint16_t op;                               /* the request behind it; 0: the program's end */
    struct ws_client *c;
    struct ws_surface *s;
    struct ws_surface *other;                  /* WINDOW_ORDER's `other`, DRAG_BEGIN's icon, or NULL */
    const struct win_record *rec;              /* WS_SET, WS_ASK: until the next session_step. Its descriptors
                                                * close by themselves unless session_take_fd took them */
};

/* ---- the scene (scene.c) ---- */
/* What a window has at a point. The controls of its frame and the areas a
 * program marks as such (WINDOW_AREAS) are the same to everybody. */
enum ws_part {
    WS_ON_NOTHING = 0, /* its shadow, or a gap: the pointer is on whatever is below */
    WS_ON_CONTENT,     /* the program's */
    WS_ON_BAR,         /* moves it */
    WS_ON_CLOSE, WS_ON_MINIMISE, WS_ON_FILL,
    WS_ON_EDGE = 16,   /* resizes it: with the WIN_EDGE_* bits of the side or corner */
};
/* What another part adds to the picture. draw: inside b and nowhere else; b is
 * inside the screen and not empty. hit (of `frame` alone): what is at this pixel
 * of f->whole, WS_ON_*, also on top of the content; called whenever the pointer
 * moves. Both come from one layout, so what is seen is what is hit. NULL:
 * nothing drawn; the content and nothing else is hit. */
struct ws_paint {
    void (*draw)(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b);
    void *u;
    uint32_t (*hit)(void *u, const struct ws_surface *f, int32_t x, int32_t y);
};
struct ws_scene {
    struct ws_surface *top, *bottom;           /* the windows, linked by above and below */
    int32_t w, h;                              /* the screen */
    uint32_t scale;                            /* pixels per unit, 1/256 */
    struct ws_damage damage;
    int changed;                               /* a window is another one, elsewhere or in another place in the order:
                                                * scene_choose has to be asked again, in the same turn (main.c) */
    struct ws_paint frame;                     /* around window f: before its content (over 0) and after it (1) (G9.6) */
    struct ws_paint cursor;                    /* last of all; f is NULL (G9.4) */
    /* What the pointer is on, for whoever draws it differently then: seat.c's
     * (G9.4), which also has it drawn again (scene_damage) when a control is
     * concerned, and forgets f when it goes. down: the left button was pressed
     * there and is still held. */
    struct { struct ws_surface *f; uint32_t part; int down; } pointed;
};

/* ---- the pointer and the keyboard (seat.c, G9.4) ---- */
/* A button that went down. */
struct ws_press {
    struct ws_surface *s;                      /* what it is on, as scene_at says; NULL: the desktop */
    uint32_t part;                             /* and where: WS_ON_* */
    uint32_t button, clicks, mods;             /* as in win_button */
    int32_t x, y;                              /* pixels of the screen */
};
/* Who has the pointer now, whatever it is over. Programs lose it (LEAVE, and
 * CAPTURE_LOST in the middle of a press) and get it back afterwards. */
struct ws_grab {
    /* A popup that takes it: it and the popups on it still get the pointer when
     * it is over them, a button already held too; nobody else does. Lasts until
     * seat_release. NULL: the server itself has it, and no program: */
    struct ws_surface *to;
    void (*move)(struct ws *w, void *u, int32_t x, int32_t y);   /* it is here now; pixels, on the screen */
    /* It is over: every button is up (taken 0), or somebody else has it now
     * (taken 1). Not called for seat_release. May be NULL, like move. */
    void (*end)(struct ws *w, void *u, int taken);
    void *u;                                   /* whose it is */
    uint32_t cursor;                           /* WIN_CUR_* meanwhile; 0: as without the grab */
};

/* ---- all of it ---- */
struct ws_stats {
    uint64_t frames, compose_ns, flush_ns;     /* frames shown, and the time they took in all */
    uint64_t compose_max, flush_max;
};
struct ws {
    const struct ws_sys *sys;
    int32_t connect;                           /* our end of the way in: only read */
    int32_t life;                              /* a pipe the supervisor holds: when it closes, we end */
    uint64_t now;                              /* taken once a turn, after the wait */
    int stop;                                  /* 1: asked to end; WS_BAD: can't go on */
    struct ws_screen screen;
    uint64_t show_after;                       /* the screen was busy: not before this */
    uint64_t connect_after;                    /* no memory to read the way in: not before this; else 0 */
    struct win_settings settings;              /* what programs are told: main.c's */
    struct win_output output;                  /* and of the screen; its name is screen.name */
    struct ws_scene scene;
    struct ws_client *client[WS_MAX_CLIENTS];  /* the first nclients */
    int nclients;
    struct ws_stats stats;
    struct seat *seat;                         /* later parts' own: main.c has the memory and sets them in ws_open */
    struct wm *wm;
    struct pace *pace;
    struct frame *frame;
    struct popup *popup;
    struct ws_msg msg;                         /* the message being handled */
    uint8_t packet[WIN_PACKET_BYTES] __attribute__((aligned(8)));   /* its bytes */
};

/* ---- main.c ---- */
/* The rest of *w is cleared. WS_OK, or the screen's error. */
int ws_open(struct ws *w, const struct ws_sys *sys, int32_t connect, int32_t life);
int ws_turn(struct ws *w);     /* wait, then one round of every part: 1, or 0 once w->stop is set */
void ws_close(struct ws *w);   /* every program disconnected, all memory given back */
/* A button went down: seat.c says so before any program hears of it. main.c asks
 * the parts one after the other, popups (G9.7) before the window rules (G9.5);
 * the first that says 1 keeps it, and no program gets it. 0: it goes to the
 * program if it is on content, else nowhere. Not called while a grab without
 * `to` lasts. A part may grab, set the focus or raise a window from here. */
int ws_pressed(struct ws *w, const struct ws_press *p);

/* ---- session.c ---- */
struct ws_client *session_new(struct ws *w, int32_t ch, int32_t pid);   /* NULL: no memory; ch stays the caller's */
void session_refuse(struct ws *w, int32_t ch, uint32_t code, const char *why);   /* a FATAL to someone not let in */
/* The packet in w->msg from c: nothing of it is done yet. Then session_step
 * until it is 0, and the message's descriptors that are left (>= 0) are closed
 * by the caller. */
void session_packet(struct ws *w, struct ws_client *c);
/* 1: a change to pass on. What went with the last change is freed only now, so
 * it always runs until 0. */
int session_step(struct ws *w, struct ws_client *c, struct ws_change *ch);
/* The end of c: 1: a change to pass on, 0: no surface is left. */
int session_unmake(struct ws *w, struct ws_client *c, struct ws_change *ch);
void session_free(struct ws *w, struct ws_client *c);    /* after that: everything it had, c too */
/* c broke a rule: FATAL, and it ends. */
void session_fail(struct ws *w, struct ws_client *c, uint32_t code, uint32_t op, uint32_t id, const char *why);
/* For the parts that send input or sizes: */
uint32_t session_serial(struct ws_client *c);            /* the next serial for input, never 0 */
void session_configure(struct ws *w, struct ws_surface *s);   /* a CONFIGURE that says s->want */
/* n bytes of c's room for a part's own data, not cleared, back with heap_free. NULL:
 * it had too much, or all programs together, and is over. */
void *session_room(struct ws *w, struct ws_client *c, size_t n, uint32_t op, uint32_t id);
void session_answered(struct ws_surface *s, uint32_t i);      /* frame[i], i < nframes, has its answers: forget it */
struct ws_surface *session_surface(struct ws_client *c, uint32_t id);   /* NULL: none now */
int32_t session_take_fd(struct ws *w, const struct win_record *rec);    /* a WS_ASK's descriptor: the caller's now */

/* ---- outq.c ---- */
void out_init(struct ws_client *c);
/* An event for c, as win_put. fd: a descriptor it carries, ours no longer
 * whatever happens, or -1. A program that can't be told ends (over). */
void out_put(struct ws *w, struct ws_client *c, uint16_t op, const void *fixed, const void *tail, size_t n, int32_t fd);
void out_send(struct ws *w, struct ws_client *c);        /* what there is, as far as there is room */
int out_waits(const struct ws_client *c);                /* 1: for room in its channel */
uint64_t out_deadline(const struct ws_client *c);        /* when it wants out_send again, or WS_NEVER */
void out_drop(struct ws *w, struct ws_client *c);        /* all of it, descriptors closed */

/* ---- scene.c ---- */
void scene_resize(struct ws_scene *s, int32_t w, int32_t h, uint32_t scale);   /* all of it is to be drawn */
void scene_change(struct ws_scene *s, const struct ws_change *ch);
/* The window has another content, px, py, hidden or margin: its boxes follow,
 * and what it covered and covers is drawn again. */
void scene_update(struct ws_scene *s, struct ws_surface *f);
void scene_damage(struct ws_scene *s, struct ws_box b);  /* draw this again; it may reach past the screen */
/* The content's size in pixels at this scale, 0 x 0 for none. */
void scene_size(const struct ws_content *c, uint32_t scale, int32_t *w, int32_t *h);
/* The pixels of the screen its buffer has something for: a part of `at`, or all
 * of it. Empty: nothing. */
struct ws_box scene_picture(const struct ws_surface *f);
/* Where nothing is seen of what is below its content: how many boxes (inside
 * scene_picture; they may overlap). All of an XRGB picture; of an ARGB one the
 * first WS_OPAQUE_MAX rectangles of its OPAQUE list, where its alpha isn't looked
 * at. Around a window with a margin a drawn frame may change what is near the
 * edges (rounded corners, G9.6): WS_CORNER units there don't count. */
#define WS_OPAQUE_MAX 4
#define WS_CORNER     24
int scene_opaque(const struct ws_scene *s, const struct ws_surface *f, struct ws_box b[WS_OPAQUE_MAX]);
/* When windows have changed: which are drawn at all, so that programs can't make a
 * frame slow with many of them. Two things have a limit. Boxes to look at: one for
 * each in which a window hides something, and one for the rest of it, if there is
 * any. And see-through area, in screens: what isn't in a window's largest opaque
 * box, twice if its picture has another size. A program is a process, however many
 * connections it has. First each one's topmost window has what it needs, from the
 * top down; what is then left is shared: each program gets the same, or all it
 * wants if that is less. A window for which there is nothing left isn't drawn, nor
 * are those of its program below it that need the same. More damage than one
 * screen's worth becomes the whole screen. */
#define WS_LOOK     256
#define WS_LOOK_ONE 128                        /* and for one program */
#define WS_THROUGH  8
_Static_assert(WS_MAX_CLIENTS * (WS_OPAQUE_MAX + 1) < WS_LOOK, "every program's topmost window has its boxes");
void scene_choose(struct ws_scene *s);
void scene_limit(struct ws_scene *s);          /* that last part alone: right before a frame is drawn */
int scene_left_out(const struct ws_surface *f);
/* Whether anything of it is on the screen, if nothing were over it. */
int scene_shown(const struct ws_scene *s, const struct ws_surface *f);
/* The same without what a frame may cost (scene_choose): that depends on other programs too,
 * so nothing of f's may be lost by it. */
int scene_there(const struct ws_scene *s, const struct ws_surface *f);
/* f goes right under this window, NULL: on top of all. All of f is drawn again. */
void scene_order(struct ws_scene *s, struct ws_surface *f, struct ws_surface *under);
/* What is at this pixel of the screen, the topmost that isn't WS_ON_NOTHING
 * there; NULL: the desktop. Content that is not in its window's input area, or of
 * which nothing is shown, counts as nothing. Windows so far; popups and subs (G9.7) are asked here too, so
 * callers stay as they are. */
struct ws_surface *scene_at(const struct ws_scene *s, int32_t x, int32_t y, uint32_t *part);

/* ---- compose.c ---- */
/* Every pixel of b (inside the screen), and nothing else. What is at a pixel
 * doesn't depend on b. */
void compose_box(const struct ws_scene *s, const struct ws_screen *to, struct ws_box b);

/* ---- seat.c (G9.4) ---- */
/* Without input (until G9.4) these do nothing and say 0 or NULL. Whoever gave
 * seat.c a surface takes it back (seat_release, another focus) when its
 * WS_GONE_SURFACE is passed on. */
/* The keyboard goes to s, a window or a popup, or to nobody (NULL): FOCUS out,
 * then in. Who may have it is for the caller to say (wm.c, popup.c). */
void seat_focus(struct ws *w, struct ws_surface *s);
struct ws_surface *seat_focused(const struct ws *w);
/* The grab g (copied) begins; one there was ends (taken). */
void seat_grab(struct ws *w, const struct ws_grab *g);
void seat_release(struct ws *w, const void *u);          /* the grab with this u ends; if there is none: nothing */
/* May a request of c with this serial have what it asks for? */
int seat_held(const struct ws *w, const struct ws_client *c, uint32_t serial);     /* a button press c got, and that button is
                                                                                    * still held: drags, a popup's grab */
int seat_recent(const struct ws *w, const struct ws_client *c, uint32_t serial);   /* a press or key c got a short while ago:
                                                                                    * activation, capture, a popup's grab.
                                                                                    * 0: any (a new window) */

static inline struct ws_box box_and(struct ws_box a, struct ws_box b) {
    if (a.x0 < b.x0) a.x0 = b.x0;
    if (a.y0 < b.y0) a.y0 = b.y0;
    if (a.x1 > b.x1) a.x1 = b.x1;
    if (a.y1 > b.y1) a.y1 = b.y1;
    return a;
}
static inline int box_empty(struct ws_box b) { return b.x0 >= b.x1 || b.y0 >= b.y1; }
#endif
