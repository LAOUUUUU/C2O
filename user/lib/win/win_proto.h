/* c2o-win: the messages between a program and the window server (G8,
 * decision 030, docs/modules/window-protocol.md). Our own design, from the
 * desktop plan's section 2.2. Shared by both sides; no code but win_px.
 *
 * Transport: one kernel channel per program (K11b). One channel message is
 * a PACKET: 1 or more RECORDS back to back, handled in order and whole, so a
 * program can send everything about one frame at once. The descriptors of a
 * packet belong to its records in order; each kind of record says how many
 * it takes, and none may be left over. The server reads a packet through
 * once before it acts on any of it: a packet with a broken record does nothing
 * at all. (What only the handling shows, as an id that doesn't exist, ends the
 * connection where it is met.)
 *
 * A record is a struct win_head, the rest of its FIXED part, then its TAIL
 * (an array or text, zeros up to a multiple of 8). `fixed` lets the fixed
 * part grow in later versions: a shorter one is read as if the missing
 * fields were 0 (down to version 1's size), a longer one only if the fields
 * we don't know are 0. Every pad and unknown flag must be 0. HELLO alone
 * differs: the server ignores the flags and the fixed bytes it doesn't know
 * there, as no version is agreed yet.
 *
 * Ids: the program makes ids 1 .. 0x7fffffff, the server 0x80000000 and up.
 * Each kind of object has its own; a program's ids of one kind only go up
 * and are never used twice, so a late event about a destroyed object names
 * nothing else. 0 is "none".
 *
 * Lengths and places are int32 in 1/256 of a logical unit (WIN_FX), y down.
 * A window's own places count from its content's top left corner, a
 * window's place on the desktop from the main output's. Times are
 * CLOCK_MONOTONIC nanoseconds. Text is UTF-8 without a NUL.
 *
 * Values, checked on every record: no size is negative; a scale is
 * WIN_SCALE_MIN .. WIN_SCALE_MAX (0 only where the thing it scales is absent);
 * a position in a text counts bytes and falls between two characters, and a
 * start is never after its end.
 *
 * A broken rule ends the connection: the server sends FATAL and closes. A
 * request that merely can't be granted (a stale serial, a place off every
 * output) is adjusted or ignored, never fatal. So is one that crossed a
 * message on its way: a request naming an object that once existed and is
 * gone does nothing (its descriptors are closed). Only an id that was never
 * made, or is made twice, is WIN_E_ID. The server remembers the highest id of
 * each kind, so one that was skipped counts as gone, not as never made. What is
 * made of or on something that is gone is gone itself from the start; a window
 * with such an owner has none.
 *
 * Pixels: an edge at u (in 1/256 of a unit) is at win_px(u, scale) =
 * floor(u * scale / 65536 + 1/2) pixels, in exact integers, negative u too.
 * Each edge rounds on its own, so neighbours never gap or overlap; damage
 * rounds outwards. The server puts a window's origin on a whole pixel, and the
 * edges of its content are measured from that origin, so moving a window never
 * changes its buffer's size. An output's scale is a multiple of 1/4.
 *
 * A full channel: the server never waits for a program. It keeps a queue
 * for each one, in which it joins pointer moves, scroll moves, relative
 * moves (added up, each sum stopping at +-WIN_FX_MAX), CONFIGURE, FRAME_DRAW,
 * OUTPUT and SETTINGS, and drops
 * nothing else; a program that doesn't read until its queue's limit is
 * disconnected. A program whose write finds the channel full waits for
 * WRITE and reads meanwhile.
 *
 * Trust: every packet must come from the process that said HELLO (the
 * channel's sender). Serials count per connection, so they tell nothing
 * about other programs. A window takes the keyboard only after recent input
 * to its program or with an activation token; it never covers the shell's
 * areas, and floats above other programs only while its own is active. One
 * that catches clicks is never less than faintly visible. Full screen needs
 * the keyboard, and the shell can always end it. The app id is a claim.
 *
 * Growth: each side sends only what the agreed version has. That is the
 * rule. A program that still gets an event it doesn't know skips it: a
 * safety net, not a way to send more. An event added after version 1 never
 * carries a descriptor, so skipping one loses none. Sizes of tail elements
 * change only with the version. */
#ifndef C2O_WIN_PROTO_H
#define C2O_WIN_PROTO_H
#include <stdint.h>

#define WIN_MAGIC   0x4e573243u        /* "C2WN" */
#define WIN_VERSION 1
#define WIN_FX      256                /* one logical unit */
#define WIN_FX_MAX  (1 << 23)          /* +-32,768 units: no place or size is beyond it */
#define WIN_SERVER_ID 0x80000000u
#define WIN_SCALE_MIN 128              /* every scale, in 1/256: 0.5 .. */
#define WIN_SCALE_MAX 2048             /* .. 8.0 */

/* Where an edge at u is, in pixels (see "Pixels" above). */
static inline int32_t win_px(int32_t u, uint32_t scale)
{
    int64_t n = (int64_t)u * scale + 32768;
    return (int32_t)(n >= 0 ? n / 65536 : -((65535 - n) / 65536));     /* floor */
}

/* ---- limits ---- */
#define WIN_PACKET_BYTES 65536         /* C2O_CHAN_BYTES */
#define WIN_PACKET_FDS   16            /* C2O_CHAN_FDS */
#define WIN_PACKET_RECORDS 1024
/* Per program. Over one: FATAL (WIN_E_LIMIT). WELCOME repeats them, and a
 * later server may give more. */
#define WIN_MAX_SURFACES 512
#define WIN_MAX_BUFFERS  1024
#define WIN_MAX_POOLS    128
#define WIN_MAX_OFFERS   16
#define WIN_MAX_FRAMES   4             /* frame callbacks waiting on one surface */
/* Per record. */
#define WIN_MAX_RECTS    64
#define WIN_MAX_GLASS    16
#define WIN_MAX_AREAS    64
#define WIN_MAX_TITLE    1024
#define WIN_MAX_NAME     128
#define WIN_MAX_TEXT     4000
#define WIN_MAX_TYPES    4000          /* bytes of an offer's types, their NULs included */
#define WIN_MAX_OFFER_TYPES 32         /* each at most WIN_MAX_NAME bytes */
#define WIN_MAX_MENU     1024
#define WIN_MAX_DIM      16384         /* pixels: a buffer's width or height */

/* ---- the parts ---- */
struct win_head {
    uint16_t op;
    uint16_t fixed;        /* bytes of the fixed part, this head included; a multiple of 8 */
    uint32_t size;         /* of the whole record; a multiple of 8 */
};
struct win_rect { int32_t x, y, w, h; };       /* w and h > 0 in lists */

/* Twinlight glass behind a part of a surface. */
struct win_glass {
    struct win_rect r;
    int32_t radius;
    uint32_t variant;      /* WIN_GLASS_* */
    uint32_t token;        /* WIN_TOKEN_*: the colour of the text and icons on it (the mask's part here) */
    uint32_t pad;
};
/* The design's foreground tokens: text, secondary text and symbols, accent. */
enum { WIN_TOKEN_TEXT = 0, WIN_TOKEN_TEXT2, WIN_TOKEN_ACCENT, WIN_TOKEN_COUNT };
enum { WIN_GLASS_BAR = 1, WIN_GLASS_PANEL, WIN_GLASS_SHEET, WIN_GLASS_LENS, WIN_GLASS_COUNT };

/* A part of a window that acts like its frame. */
struct win_area { struct win_rect r; uint32_t kind, pad; };
enum { WIN_AREA_DRAG = 1, WIN_AREA_CLOSE, WIN_AREA_MINIMISE, WIN_AREA_FILL, WIN_AREA_PLAIN, WIN_AREA_COUNT };

/* One line of a menu, in depth-first order. Its text and shortcut text are
 * in the MENU's strings. */
struct win_menu_item {
    uint32_t id;           /* sent back by MENU_CHOSEN and MENU_OPENING; 0 for a separator, and only for one */
    uint32_t flags;        /* WIN_MENU_* */
    uint16_t depth;        /* 0: in the bar; at most one more than the line before; below 8. A line that
                            * has lines under it has WIN_MENU_SUBMENU and is no separator */
    uint16_t text_len, keys_len, pad;
};
#define WIN_MENU_SEPARATOR 1u
#define WIN_MENU_DISABLED  2u
#define WIN_MENU_CHECKED   4u
#define WIN_MENU_MIXED     8u
#define WIN_MENU_SUBMENU   16u
#define WIN_MENU_FLAGS     31u

enum { WIN_XRGB8888 = 1, WIN_ARGB8888, WIN_A8, WIN_FORMAT_COUNT };   /* c2o-gfx's formats: premultiplied sRGB */

/* Modifiers, as bits. */
#define WIN_MOD_SHIFT 1u
#define WIN_MOD_CTRL  2u
#define WIN_MOD_ALT   4u
#define WIN_MOD_SUPER 8u
#define WIN_MOD_CAPS  16u
#define WIN_MOD_NUM   32u
#define WIN_MODS      63u

/* ---- requests (program to server) ---- */
enum win_request {
    WIN_HELLO = 0x0001,        /* first, once */
    WIN_SYNC,                  /* DONE comes back once everything before it is handled */
    WIN_PONG,
    WIN_POOL_CREATE = 0x0010,  /* + 1 fd: a shared-memory object */
    WIN_POOL_DESTROY,          /* its buffers stay usable until they are destroyed; until then it still counts
                                * against the limits */
    WIN_BUFFER_CREATE,
    WIN_BUFFER_DESTROY,        /* never read again once DONE answers a later SYNC. A surface that shows it
                                * shows nothing from now on, one that has it attached has nothing attached;
                                * no RELEASE comes for it */
    WIN_SURFACE_CREATE = 0x0020,
    WIN_SURFACE_DESTROY,       /* and every popup and sub on it. Windows it owns stay, without an owner */
    /* These six only change the surface's next state; COMMIT applies it. */
    WIN_ATTACH,
    WIN_DAMAGE,
    WIN_OPAQUE,
    WIN_INPUT_AREA,
    WIN_GLASS,
    WIN_SUB_PLACE,             /* applies with the PARENT's commit; until the first one a sub isn't shown */
    WIN_COMMIT,                /* the buffer is the server's until its RELEASE; surfaces committed in the same
                                * packet show together */
    WIN_FRAME,
    WIN_WINDOW_SET = 0x0040,
    WIN_WINDOW_TITLE,
    WIN_WINDOW_STATE,
    WIN_WINDOW_PLACE,
    WIN_WINDOW_ORDER,
    WIN_WINDOW_AREAS,
    WIN_WINDOW_DRAG,           /* move or resize it with the pointer, from a button press */
    WIN_WINDOW_ACTIVATE,       /* serial 0: between windows of the program that has the keyboard */
    WIN_WINDOW_OWNER,
    WIN_WINDOW_ICON,
    WIN_WINDOW_ATTENTION,
    WIN_POPUP_PLACE,
    WIN_MENU,
    WIN_CURSOR = 0x0060,
    WIN_CURSOR_IMAGE,
    WIN_POINTER_CAPTURE,
    WIN_POINTER_LOCK,
    WIN_POINTER_WARP,
    WIN_TEXT_STATE,
    WIN_OFFER_CREATE = 0x0080,
    WIN_OFFER_DESTROY,
    WIN_CLIPBOARD_SET,
    WIN_DRAG_BEGIN,
    WIN_OFFER_READ,            /* + 1 fd: the write end of a pipe */
    WIN_OFFER_SENT,            /* the data asked for by OFFER_SEND is all written, or failed */
    WIN_DROP_STATUS,
    WIN_DROP_DONE,
    /* 0x4000-0x4fff: the shell's, 0x5000-0x5fff: input methods'; refused here */
};

/* ---- events (server to program) ---- */
enum win_event {
    WIN_WELCOME = 0x8001,      /* + 1 fd: the state page, read-only */
    WIN_FATAL,                 /* then the channel closes */
    WIN_DONE,
    WIN_PING,                  /* answer within 5 s, or the window is shown as not responding */
    WIN_OUTPUT,                /* one for each at the start, then changes */
    WIN_SETTINGS,              /* at the start, then changes */
    WIN_BUFFER_RELEASE = 0x8010, /* the server reads it no more: no surface shows it, has it attached or has
                                * it as its mask or cursor. Once, however often it was committed */
    WIN_FRAME_DRAW = 0x8020,   /* a good moment to draw the next one. The newest for a surface may stand for
                                * those before it: it answers every WANT_DRAW up to its own */
    WIN_FRAME_SHOWN,
    WIN_CONFIGURE = 0x8040,
    WIN_CLOSE,                 /* the user asked; the program decides */
    WIN_POPUP_DONE,            /* dismissed: destroy it */
    WIN_MENU_CHOSEN,
    WIN_MENU_OPENING,          /* a submenu opens: a good moment to send MENU again */
    WIN_FOCUS = 0x8060,
    WIN_POINTER,
    WIN_BUTTON,
    WIN_SCROLL,
    WIN_RELATIVE,
    WIN_KEY,
    WIN_MODIFIERS,
    WIN_CAPTURE_LOST,
    WIN_LOCK_STATE,
    WIN_TEXT_PREEDIT,
    WIN_TEXT_COMMIT,
    WIN_OFFER = 0x8080,        /* what the clipboard or a drag offers */
    WIN_OFFER_GONE,
    WIN_OFFER_SEND,            /* + 1 fd: write the data there and close it */
    WIN_OFFER_READY,           /* what OFFER_READ asked for is complete, or failed: end of file alone
                                * doesn't say which */
    WIN_OFFER_CANCELLED,       /* your offer: replaced, or the drag ended without a drop */
    WIN_DROP_OVER,
    WIN_DROP_LEAVE,            /* win_id: the surface the drag left */
    WIN_DROP,
    WIN_DROP_RESULT,
};

/* ---- the connection ---- */
struct win_hello {
    struct win_head h;
    uint32_t magic;
    uint16_t version_min, version_max;     /* 1 <= min <= max */
    uint32_t flags;            /* none yet: write 0; the server ignores those it doesn't know */
    uint32_t app_len;          /* tail: the app's id, like "org.example.paint" */
    uint64_t activation;       /* what the launcher gave it: its first window may take the keyboard; or 0 */
};
struct win_welcome {
    struct win_head h;
    uint16_t version, pad;     /* the one chosen: not 0 */
    uint32_t state_bytes;      /* of the state page: at least sizeof(struct win_state) */
    uint32_t max_surfaces, max_buffers, max_pools, max_offers;
    uint64_t max_pool_bytes;   /* all pools together */
};
enum win_error {
    WIN_E_FORMAT = 1,          /* a record breaks the rules above */
    WIN_E_ORDER,               /* not allowed yet, or not any more */
    WIN_E_ID,                  /* no such object, or an id used again */
    WIN_E_ROLE,                /* the surface is of another kind */
    WIN_E_LIMIT,
    WIN_E_MEMORY,              /* the server has none left */
    WIN_E_VERSION,
    WIN_E_COUNT
};
struct win_fatal {
    struct win_head h;
    uint32_t code;             /* enum win_error */
    uint32_t op, id;           /* what it was about */
    uint32_t text_len;         /* tail: for a log, in English */
};
struct win_token { struct win_head h; uint64_t token; };    /* SYNC, PONG, DONE, PING */
struct win_id { struct win_head h; uint32_t id, pad; };     /* every message that only names an object */

#define WIN_OUT_PRIMARY 1u
#define WIN_OUT_GONE    2u     /* it was unplugged: flags is exactly this, every field after it 0 */
#define WIN_OUT_FLAGS   3u
struct win_output {
    struct win_head h;
    uint32_t id, flags;
    struct win_rect place;     /* on the desktop */
    struct win_rect work;      /* without the shell's bars */
    uint32_t scale;            /* pixels per unit, in 1/256: WIN_SCALE_*, a multiple of WIN_FX / 4 */
    uint32_t refresh_mhz;      /* 60000 = 60 Hz; 0: not known */
    uint32_t px_w, px_h;
    uint32_t name_len, pad;    /* tail: a name for people */
};

/* What the user chose, and what a program can't measure itself. */
#define WIN_PREF_DARK        1u
#define WIN_PREF_LESS_MOTION 2u
#define WIN_PREF_LESS_GLASS  4u    /* reduce transparency */
#define WIN_PREF_CONTRAST    8u    /* increase it */
#define WIN_PREF_FLAGS       15u
struct win_settings {
    struct win_head h;
    uint32_t flags, text_scale;            /* WIN_PREF_*; 256 = 100 %; both scales are WIN_SCALE_* */
    uint32_t repeat_delay_ms, repeat_ms;   /* the server repeats keys; for own controls; repeat_ms 0: none */
    uint32_t double_ms, pointer_scale;     /* the pointer's drawn size; its speed is the server's own affair */
    int32_t full[4], merged[4];            /* a frame's left, top, right, bottom, by kind; NONE has none */
};

/* ---- memory ---- */
/* bytes: not 0, and at most the object's size (the server's check). */
struct win_pool_create { struct win_head h; uint32_t id, pad; uint64_t bytes; };
struct win_buffer_create {
    struct win_head h;
    uint32_t id, pool;
    uint64_t offset;           /* a multiple of 64 */
    uint32_t w, h_px, stride;  /* pixels, pixels (1 .. WIN_MAX_DIM), bytes: a multiple of 4 and at least
                                * w times the format's bytes per pixel (4; A8: 1) */
    uint32_t format;
};

/* ---- surfaces ---- */
enum { WIN_ROLE_WINDOW = 1, WIN_ROLE_POPUP, WIN_ROLE_SUB, WIN_ROLE_ICON, WIN_ROLE_COUNT };
struct win_surface_create {
    struct win_head h;
    uint32_t id, role;
    uint32_t parent;           /* popup, sub: required; window: its owner, or 0; icon (of a drag): 0. Never id */
    uint32_t pad;
};
/* The next content. With buffer 0 (detach) every other field but `surface` is
 * 0, scale too. With a buffer: src is all 0, or has x, y >= 0 and w, h > 0;
 * dst_w and dst_h are both 0 (the buffer's size divided by scale) or both
 * above 0. */
struct win_attach {
    struct win_head h;
    uint32_t surface;
    uint32_t buffer;           /* 0: nothing; the surface is not shown */
    uint32_t scale;            /* the buffer's pixels per unit, in 1/256: WIN_SCALE_* with a buffer */
    uint32_t pad;
    struct win_rect src;       /* the part shown, in 1/256 of a pixel; all 0: the whole */
    int32_t dst_w, dst_h;
};
struct win_rects {             /* DAMAGE (added up), OPAQUE and INPUT_AREA (replaced) */
    struct win_head h;
    uint32_t surface, count;   /* tail: struct win_rect[count], in units */
    uint32_t all, pad;         /* 1: the whole surface, and count is 0 */
};
struct win_glass_set {
    struct win_head h;
    uint32_t surface, count;   /* tail: struct win_glass[count] */
    uint32_t mask, pad;        /* an A8 buffer the size of the content: text and icons the server
                                * colours for contrast; 0: none */
};
struct win_sub_place {         /* part of the PARENT's next state */
    struct win_head h;
    uint32_t surface;
    uint32_t above;            /* a sibling, or the parent itself (then lowest above it) */
    uint32_t below;            /* 1: just under `above` instead */
    uint32_t pad;
    int32_t x, y;
};
struct win_commit {
    struct win_head h;
    uint32_t surface;
    uint32_t configure;        /* the last CONFIGURE this content answers; 0: none */
};
struct win_frame {             /* FRAME, for the next commit */
    struct win_head h;
    uint32_t surface;
    uint32_t want;             /* WIN_WANT_* */
    uint64_t token;
};
#define WIN_WANT_DRAW  1u
#define WIN_WANT_SHOWN 2u
#define WIN_SHOWN_DISCARDED 1u /* never shown: a newer commit replaced it */
#define WIN_SHOWN_HANDED    2u /* a virtual machine's host got it */
#define WIN_SHOWN_FLAGS     3u
struct win_frame_event {       /* FRAME_DRAW, FRAME_SHOWN */
    struct win_head h;
    uint32_t surface, flags;
    uint64_t token;
    uint64_t time;             /* the time that frame is for (monotonic): it may still be a few ms ahead. Not when it was
                                * done, which would say how much was drawn for others. DISCARDED: 0 */
    uint64_t next;             /* when the one after could be shown, or 0 */
};

/* ---- windows ---- */
#define WIN_SET_MIN      1u
#define WIN_SET_MAX      2u
#define WIN_SET_LEVEL    4u
#define WIN_SET_OPACITY  8u
#define WIN_SET_FLAGS    16u
#define WIN_SET_FRAME    32u
#define WIN_SET_ALL      63u
enum { WIN_LEVEL_NORMAL = 1, WIN_LEVEL_FLOATING, WIN_LEVEL_COUNT };
#define WIN_F_MODAL        1u  /* its owner takes no input while it is open */
#define WIN_F_SHEET        2u  /* attached to its owner */
#define WIN_F_NO_SWITCHER  4u
#define WIN_F_CLICK_THROUGH 8u
#define WIN_F_NO_FOCUS     16u /* never takes the keyboard */
#define WIN_F_NO_MINIMISE  32u
#define WIN_F_NO_RESIZE    64u
#define WIN_F_NO_CLOSE     128u
#define WIN_F_NO_ACTIVATE  256u /* being shown or raised doesn't give it the keyboard */
#define WIN_F_EDITED       512u /* has unsaved changes: the frame marks it */
#define WIN_F_ALL          1023u
/* MERGED: content reaches under the title, controls stay. */
enum { WIN_FRAME_FULL = 1, WIN_FRAME_MERGED, WIN_FRAME_NONE, WIN_FRAME_COUNT };
/* A field `what` doesn't select is 0. A min is at most its max, unless that
 * max is 0 (no limit). */
struct win_window_set {
    struct win_head h;
    uint32_t surface, what;    /* WIN_SET_*: the fields below that count */
    int32_t min_w, min_h, max_w, max_h;   /* max 0: no limit */
    uint32_t level, opacity;   /* opacity 0..65535 */
    uint32_t flags, frame;
};
struct win_text {              /* WINDOW_TITLE */
    struct win_head h;
    uint32_t surface, text_len;
};
#define WIN_ST_MINIMISED 1u
#define WIN_ST_FILLED    2u
#define WIN_ST_FULL      4u    /* full screen */
#define WIN_ST_ACTIVE    8u    /* events only, from here on */
#define WIN_ST_RESIZING  16u
#define WIN_ST_TILED_L   32u
#define WIN_ST_TILED_R   64u
#define WIN_ST_TILED_T   128u
#define WIN_ST_TILED_B   256u
#define WIN_ST_ASK       7u
#define WIN_ST_MOVING    512u
#define WIN_ST_ALL       1023u
struct win_window_state {
    struct win_head h;
    uint32_t surface;
    uint32_t set, clear;       /* WIN_ST_ASK bits, never the same one */
    uint32_t output;           /* for full screen, or 0 */
};
#define WIN_PLACE_POS  1u
#define WIN_PLACE_SIZE 2u
#define WIN_PLACE_WAIT 4u      /* move it together with the content that answers the CONFIGURE */
#define WIN_PLACE_ALL  7u
/* CONFIGURE answers with what it became. A part of r that `what` doesn't select is 0. */
struct win_window_place {
    struct win_head h;
    uint32_t surface, what;
    struct win_rect r;         /* the content, on the desktop */
};
#define WIN_OWNER_FOLLOW 1u    /* moves with its owner */
#define WIN_OWNER_BELOW  2u    /* kept just under it, not above */
#define WIN_OWNER_FLAGS  3u
/* owner 0: none; never the surface itself; no circles. */
struct win_window_owner { struct win_head h; uint32_t surface, owner, flags, pad; };
struct win_window_icon { struct win_head h; uint32_t surface, buffer; };   /* square; copied; 0: the app's */
struct win_window_order {
    struct win_head h;
    uint32_t surface;
    uint32_t other;            /* one of the program's windows; 0: the top (or bottom) of its level */
    uint32_t below, pad;
};
struct win_areas {
    struct win_head h;
    uint32_t surface, count;   /* tail: struct win_area[count]; later ones win */
};
#define WIN_EDGE_LEFT   1u
#define WIN_EDGE_RIGHT  2u
#define WIN_EDGE_TOP    4u
#define WIN_EDGE_BOTTOM 8u
#define WIN_EDGES       15u
/* Granted, the program gets CAPTURE_LOST and no more of that press; MOVING
 * or RESIZING is set until it ends. Ignored once the button is up. */
struct win_window_drag {
    struct win_head h;
    uint32_t surface, serial;  /* the button press's */
    uint32_t edges;            /* 0: move; else resize: not both of a pair */
    uint32_t pad;
};
struct win_serial_req {        /* WINDOW_ACTIVATE, POINTER_CAPTURE, CLIPBOARD_SET */
    struct win_head h;
    uint32_t id;               /* the surface, or the offer (0: empty the clipboard) */
    uint32_t serial;           /* recent input of this program */
    uint32_t on, pad;          /* CAPTURE: 1 or 0; else 0 */
};
/* A popup sits next to `anchor` (in its parent), on the side `side`, lined up
 * along it by `align`, then moved by off_x and off_y. To stay on the output
 * it is flipped (each direction on its own), slid or shrunk, in that order.
 * With GRAB a press outside ends it and goes nowhere else; a button already
 * held when it opens belongs to it (press, drag, release on an item). The
 * anchor's and the popup's sizes may be 0. */
enum { WIN_ALIGN_START = 1, WIN_ALIGN_CENTER, WIN_ALIGN_END, WIN_ALIGN_COUNT };
enum { WIN_SIDE_BELOW = 1, WIN_SIDE_ABOVE, WIN_SIDE_RIGHT, WIN_SIDE_LEFT, WIN_SIDE_COUNT };
#define WIN_POPUP_FLIP   1u
#define WIN_POPUP_SLIDE  2u
#define WIN_POPUP_SHRINK 4u
#define WIN_POPUP_GRAB   8u    /* takes keyboard and pointer; a press outside ends it */
#define WIN_POPUP_FLAGS  15u
struct win_popup_place {
    struct win_head h;
    uint32_t surface, serial;  /* of the input that opened it, for GRAB */
    struct win_rect anchor;
    int32_t w, h_fx;
    uint32_t side, flags;
    uint32_t align, pad;
    int32_t off_x, off_y;
};
struct win_menu {              /* the program's menus for the top bar */
    struct win_head h;
    uint32_t surface, count;   /* 0: for all its windows, or none open. Tail: win_menu_item[count], then the
                                * texts, each line's text then its shortcut, together text_len bytes */
    uint32_t text_len, pad;
};
/* MENU_CHOSEN, MENU_OPENING. surface 0: no window of the program is in front. */
struct win_menu_event { struct win_head h; uint32_t surface, item; uint32_t serial, pad; };
struct win_configure {
    struct win_head h;
    uint32_t surface, serial;  /* COMMIT names it: not 0. Each surface has its own count */
    struct win_rect r;         /* the content it should have, on the desktop; w and h 0: your choice */
    uint32_t states, scale;    /* WIN_ST_*; the output's scale, as in win_output */
    uint32_t output, pad;
    int32_t left, top, right, bottom;   /* the frame around the content */
};

/* ---- input ---- */
struct win_focus { struct win_head h; uint32_t surface, serial; uint32_t in, mods; };
/* Where the pointer is: entering, moving, leaving. Every place is in the
 * surface's units, also outside it while a button or a capture holds it. */
enum { WIN_PTR_ENTER = 1, WIN_PTR_MOVE, WIN_PTR_LEAVE, WIN_PTR_COUNT };
struct win_pointer {
    struct win_head h;
    uint32_t surface, serial;
    uint64_t time;
    uint32_t what, buttons;    /* the buttons held, bit n for button n: bit 0 is 0 */
    int32_t x, y;
};
enum { WIN_BTN_LEFT = 1, WIN_BTN_RIGHT, WIN_BTN_MIDDLE, WIN_BTN_BACK, WIN_BTN_FORWARD, WIN_BTN_COUNT = 32 };
struct win_button {
    struct win_head h;
    uint32_t surface, serial;
    uint64_t time;
    uint32_t button, down;     /* 1 .. WIN_BTN_COUNT - 1; 1 or 0 */
    uint32_t clicks, mods;     /* 1, 2, 3...: how many quick presses in a row; never 0. mods: with the press;
                                * with its end only while the program has the keyboard, else 0 */
    int32_t x, y;
};
/* HOLD: fingers down (stop gliding), END: up. */
enum { WIN_SCROLL_WHEEL = 1, WIN_SCROLL_HOLD, WIN_SCROLL_BEGIN, WIN_SCROLL_MOVE, WIN_SCROLL_END, WIN_SCROLL_COUNT };
struct win_scroll {
    struct win_head h;
    uint32_t surface, serial;
    uint64_t time;
    uint32_t phase, mods;      /* mods: 0 unless the program has the keyboard */
    int32_t dx, dy;            /* units; right and down are positive */
    int32_t steps_x, steps_y;  /* of a wheel, in 1/120 of a notch */
    uint32_t inverted, pad;    /* 1: the user's setting turned the direction round */
};
struct win_relative {          /* while locked */
    struct win_head h;
    uint32_t surface, pad;
    uint64_t time;
    int32_t dx, dy, raw_dx, raw_dy;   /* raw: before pointer acceleration */
};
enum { WIN_KEY_UP = 0, WIN_KEY_DOWN, WIN_KEY_REPEAT, WIN_KEY_COUNT };
struct win_key {
    struct win_head h;
    uint32_t surface, serial;
    uint64_t time;
    uint32_t code;             /* a key position: input.h's numbering, below 768 */
    uint32_t state, mods;
    uint32_t text_len;         /* tail: what it types with this layout, if anything */
    uint32_t sym, sym_shift;   /* the characters it stands for alone and with Shift, or 0; like sym_latin,
                                * a Unicode scalar value */
    uint32_t sym_latin, pad;   /* alone on the user's Latin layout: for shortcuts */
};
struct win_modifiers { struct win_head h; uint32_t surface, serial; uint32_t mods, pad; };
enum {
    WIN_CUR_NONE = 1, WIN_CUR_ARROW, WIN_CUR_TEXT, WIN_CUR_HAND, WIN_CUR_CROSS, WIN_CUR_WAIT, WIN_CUR_BUSY,
    WIN_CUR_MOVE, WIN_CUR_NO, WIN_CUR_GRAB, WIN_CUR_GRABBING, WIN_CUR_SIZE_H, WIN_CUR_SIZE_V, WIN_CUR_SIZE_DOWN,
    WIN_CUR_SIZE_UP, WIN_CUR_COL, WIN_CUR_ROW, WIN_CUR_COPY, WIN_CUR_LINK, WIN_CUR_HELP, WIN_CUR_COUNT
};
struct win_cursor { struct win_head h; uint32_t surface, shape; };       /* while the pointer is on it */
/* buffer 0: no image of its own, and every field after it is 0. Else scale is
 * WIN_SCALE_*. */
struct win_cursor_image { struct win_head h; uint32_t surface, buffer; uint32_t scale, pad; int32_t hot_x, hot_y; };
/* LOCK: it stays put and only RELATIVE comes. CONFINE: it can't leave `r`
 * (all 0: the surface). Granted while focused; LOCK_STATE says so, and when
 * it ends, for any reason. The shell always has a way out. */
enum { WIN_LOCK_OFF = 0, WIN_LOCK_LOCK, WIN_LOCK_CONFINE, WIN_LOCK_COUNT };
struct win_pointer_lock { struct win_head h; uint32_t surface, mode; struct win_rect r; };
struct win_lock_state { struct win_head h; uint32_t surface, mode; };
struct win_pointer_warp { struct win_head h; uint32_t surface, serial; int32_t x, y; };   /* serial 0: while focused */

/* ---- typing with an input method ---- */
enum { WIN_TEXT_OFF = 0, WIN_TEXT_PLAIN, WIN_TEXT_PASSWORD, WIN_TEXT_NUMBER, WIN_TEXT_EMAIL, WIN_TEXT_URL,
       WIN_TEXT_TERMINAL, WIN_TEXT_COUNT };
/* A key the input method uses comes only as PREEDIT or COMMIT; one it leaves
 * comes as KEY, with its text there and not in a COMMIT too. */
#define WIN_TEXT_RESET 1u      /* drop what is being composed */
struct win_text_state {        /* the text field that has the keyboard */
    struct win_head h;
    uint32_t surface, purpose;
    struct win_rect caret;
    uint32_t sel_start, sel_end;   /* bytes in the tail: start <= end <= text_len */
    uint32_t text_len, revision;   /* tail: text around the caret; none (text_len 0) for a password */
    uint32_t flags, pad;
};
enum { WIN_SEG_PLAIN = 1, WIN_SEG_CHOSEN, WIN_SEG_DONE, WIN_SEG_COUNT };   /* DONE: converted */
struct win_segment { uint32_t start, end, style, pad; };    /* bytes of the text; start <= end; in order, no overlap */
struct win_text_preedit {
    struct win_head h;
    uint32_t surface, revision;
    int32_t sel_start, sel_end;       /* the selection or caret in it, start <= end; both -1: hidden */
    uint32_t del_before, del_after;   /* bytes of the field around the caret it stands for */
    uint32_t segments, text_len;      /* tail: struct win_segment[segments], then the text */
};
#define WIN_MAX_SEGMENTS 64
struct win_text_commit {
    struct win_head h;
    uint32_t surface, revision;
    uint32_t del_before, del_after;   /* bytes around the caret, of whole characters, deleted first */
    uint32_t text_len, pad;
};

/* ---- clipboard, drag and drop ---- */
#define WIN_ACT_COPY 1u
#define WIN_ACT_MOVE 2u
#define WIN_ACT_LINK 4u
#define WIN_ACTS     7u
enum { WIN_OFFER_CLIPBOARD = 1, WIN_OFFER_DRAG, WIN_OFFER_KINDS };
struct win_offer_create {      /* OFFER_CREATE, OFFER */
    struct win_head h;
    uint32_t id, count;        /* how many types */
    uint32_t types_len, actions;   /* tail: the types ("text/plain"), a NUL after each. At most
                                    * WIN_MAX_OFFER_TYPES of them, each 1 .. WIN_MAX_NAME bytes,
                                    * WIN_MAX_TYPES bytes in all */
    uint32_t kind, pad;        /* WIN_OFFER_CLIPBOARD, WIN_OFFER_DRAG; in OFFER_CREATE also 0: not known yet */
};
struct win_drag_begin { struct win_head h; uint32_t surface, serial; uint32_t offer, icon; int32_t hot_x, hot_y; };
/* A read of an offer is one transfer: the reader numbers it (not 0, unique
 * among its open reads) in OFFER_READ, and OFFER_READY names it. The server
 * gives the owner a number of its own in OFFER_SEND, which OFFER_SENT names,
 * and maps the two. */
struct win_offer_io {          /* OFFER_READ, OFFER_SEND */
    struct win_head h;
    uint32_t id, type;         /* type: its index in the offer's types; the server checks it is one */
    uint32_t transfer, pad;
};
struct win_offer_done { struct win_head h; uint32_t id, type; uint32_t ok, transfer; };   /* OFFER_SENT, OFFER_READY */
struct win_drop_over {         /* DROP_OVER, DROP */
    struct win_head h;
    uint32_t surface, serial;
    uint32_t offer, actions;   /* what the source allows */
    uint32_t mods, pad;
    int32_t x, y;
};
struct win_drop_status {       /* DROP_STATUS, DROP_DONE; DROP_RESULT to the source, also as it changes */
    struct win_head h;
    uint32_t offer, action;    /* one WIN_ACT_*, or 0: no */
    uint32_t serial, final;    /* serial: DROP_STATUS: the DROP_OVER it answers; DROP_DONE: the DROP's;
                                * DROP_RESULT: 0. final: DROP_RESULT: 1 once it is over; else 0 */
};

/* ---- the state page ---- */
/* Read-only, kept by the server: what a program may ask for at any moment
 * without a message. Read `seq` (acquire), the fields, a load barrier, `seq`
 * again: even and the same means they belong together. It moves only when
 * something the program may see changed. x and y count only with POINTER. */
#define WIN_STATE_POINTER 1u   /* the pointer is on one of the program's surfaces (or captured) */
#define WIN_STATE_FOCUSED 2u   /* one of them has the keyboard */
struct win_state {
    uint32_t seq, flags;       /* a field that isn't the program's business is 0 */
    int32_t x, y;              /* the pointer on the desktop */
    uint32_t pointer_surface, focus_surface;
    uint32_t buttons, mods;    /* mods: only while focused, as they say when somebody types elsewhere */
    uint8_t keys[96];          /* the keys held, bit n for code n: only while focused */
};
#endif
