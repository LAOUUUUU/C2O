/* c2o-win: the encoder and decoder of win_proto.h's packets, used by the
 * program and the server alike. Freestanding (only memset and memcpy from
 * outside), no allocation. Our own code.
 *
 * Both sides are driven by one table (win_table): a new field or message is
 * a change of win_proto.h and of one row.
 *
 * THIS CODEC SPEAKS VERSION 1 ONLY. It has no notion of the agreed version.
 * Before there is a version 2, the reader and the writer must be told it, the
 * table must say which version added each message, field and value, the
 * writer must leave out or zero what the peer lacks (its own fixed size is
 * what it emits), and tail element sizes must be chosen by version.
 *
 * The decoder trusts nothing in a packet: bytes may be hostile and may be
 * at any address. They may NOT change while a reader or a record from it is
 * in use (a channel read gives a private copy; never point this at shared
 * memory). Descriptors stay the caller's: nothing here opens, copies or
 * closes one, so after an error the caller closes all it received. */
#ifndef C2O_WIN_CODEC_H
#define C2O_WIN_CODEC_H
#include <stddef.h>
#include <stdint.h>
#include "win_proto.h"

/* Results: 0, one of these, or an enum win_error (above 0). */
#define WIN_C_OK    0
#define WIN_C_FULL  (-1)       /* writer: send what is there, start again, add it again */
#define WIN_C_END   (-2)       /* reader: no more records, and the packet was good */

#define WIN_MENU_DEPTHS 8      /* win_menu_item.depth is below this */
#define WIN_KEY_CODES   768    /* key codes are below this: win_state.keys */

enum win_dir { WIN_DIR_REQUEST = 1, WIN_DIR_EVENT };

/* Today's fixed part of any record, aligned. */
union win_fixed {
    struct win_head h;
    struct win_hello hello;
    struct win_welcome welcome;
    struct win_fatal fatal;
    struct win_token token;
    struct win_id id;
    struct win_output output;
    struct win_settings settings;
    struct win_pool_create pool_create;
    struct win_buffer_create buffer_create;
    struct win_surface_create surface_create;
    struct win_attach attach;
    struct win_rects rects;
    struct win_glass_set glass_set;
    struct win_sub_place sub_place;
    struct win_commit commit;
    struct win_frame frame;
    struct win_frame_event frame_event;
    struct win_window_set window_set;
    struct win_text text;
    struct win_window_state window_state;
    struct win_window_place window_place;
    struct win_window_order window_order;
    struct win_window_owner window_owner;
    struct win_window_icon window_icon;
    struct win_areas areas;
    struct win_window_drag window_drag;
    struct win_serial_req serial_req;
    struct win_popup_place popup_place;
    struct win_menu menu;
    struct win_menu_event menu_event;
    struct win_configure configure;
    struct win_focus focus;
    struct win_pointer pointer;
    struct win_button button;
    struct win_scroll scroll;
    struct win_relative relative;
    struct win_key key;
    struct win_modifiers modifiers;
    struct win_cursor cursor;
    struct win_cursor_image cursor_image;
    struct win_pointer_lock pointer_lock;
    struct win_lock_state lock_state;
    struct win_pointer_warp pointer_warp;
    struct win_text_state text_state;
    struct win_text_preedit text_preedit;
    struct win_text_commit text_commit;
    struct win_offer_create offer_create;
    struct win_drag_begin drag_begin;
    struct win_offer_io offer_io;
    struct win_offer_done offer_done;
    struct win_drop_over drop_over;
    struct win_drop_status drop_status;
    uint8_t room[128];         /* no `now` in a table is above this */
};

/* ---- the table ---- */
/* One check of one field, `width` bytes (2 or 4; of a u64, its low half)
 * at offset `at`. With when_mask, it only counts if the u32 at when_at has
 * one of those bits. A field added after version 1 reads as 0 from an older
 * peer, so its checks must accept 0. */
enum win_check_kind {
    WIN_CK_PAD = 1,   /* 0; the writer writes 0 itself */
    WIN_CK_ZERO,      /* 0 */
    WIN_CK_RANGE,     /* a <= v <= b, unsigned */
    WIN_CK_MASK,      /* no bit outside a */
    WIN_CK_I32,       /* (int32_t)a <= (int32_t)v <= (int32_t)b */
    WIN_CK_ALIGN,     /* a multiple of a, a power of 2 */
    WIN_CK_ID,        /* a: WIN_ID_*; b: 1 if 0 ("none") is allowed. Fails with WIN_E_ID */
    WIN_CK_ONEBIT,    /* 0, or one single bit of a */
    WIN_CK_DISJOINT,  /* no bit in common with the u32 at offset a */
    WIN_CK_NOTBOTH,   /* not all bits of a */
    WIN_CK_ATMOST,    /* v <= the u32 at offset a */
};
enum { WIN_ID_PROGRAM = 1, WIN_ID_SERVER, WIN_ID_EITHER };

struct win_check {
    uint8_t kind, at, width, when_at;
    uint32_t when_mask, a, b;
};
struct win_elem {              /* one element of an array tail */
    uint8_t size, nchecks;
    const struct win_check *checks;
};
enum win_tail {
    WIN_TAIL_NONE = 0,
    WIN_TAIL_TEXT,             /* len_at bytes of UTF-8 without a NUL */
    WIN_TAIL_ARRAY,            /* count_at elements */
    WIN_TAIL_MENU,             /* count_at items, then len_at bytes of their strings */
    WIN_TAIL_SEGMENTS,         /* count_at segments, then len_at bytes of the text they are in */
    WIN_TAIL_TYPES,            /* len_at bytes holding count_at strings, a NUL after each */
};
enum { WIN_AT_ANY = 0, WIN_AT_FIRST, WIN_AT_LAST };   /* place in a packet */

struct win_msg {
    uint16_t op;
    uint8_t dir;               /* enum win_dir */
    uint8_t place;             /* WIN_AT_* */
    uint8_t v1, now;           /* fixed bytes: version 1's and today's */
    uint8_t fds;               /* descriptors it takes */
    uint8_t tail;              /* enum win_tail */
    uint8_t count_at, len_at;  /* offsets of the fields that count the tail */
    uint8_t nchecks;
    uint8_t loose;             /* unknown fixed bytes may hold anything: HELLO alone */
    uint32_t limit;            /* of the count_at field */
    uint32_t len_limit;        /* of the len_at field */
    const struct win_elem *elem;
    const struct win_check *checks;
    /* Rules between fields, and between them and the tail (already checked):
     * 0 or an enum win_error. */
    int (*extra)(const union win_fixed *f, const uint8_t *tail);
    const char *name;
};
struct win_table {
    const struct win_msg *msg;
    uint32_t n;
};
extern const struct win_table win_table;
const struct win_msg *win_msg_find(const struct win_table *t, uint16_t op);

/* For the server: whether a buffer of h rows of `stride` bytes, `offset` bytes
 * into a pool of `bytes`, is inside it. */
static inline int win_buffer_fits(uint64_t offset, uint32_t stride, uint32_t h, uint64_t bytes)
{
    /* Two u32s multiply without overflow in 64 bits; nothing is added up. */
    return offset <= bytes && (uint64_t)stride * h <= bytes - offset;
}

/* ---- writing ---- */
struct win_piece { const void *p; size_t n; };

struct win_writer {
    uint8_t *buf;              /* the packet: buf[0..len), with fds[0..nfds) */
    uint32_t cap, len, records, nfds;
    int32_t fds[WIN_PACKET_FDS];
    uint8_t dir, closed;
    const struct win_table *table;
};
/* The packet goes into `buf` (any alignment), up to `cap` or
 * WIN_PACKET_BYTES bytes. Don't send it while len is 0. */
void win_writer_init(struct win_writer *w, void *buf, size_t cap, enum win_dir dir);
void win_writer_reset(struct win_writer *w);       /* after sending */

/* Add one record. `fixed` is op's struct; its head, its pads and the fields
 * that count the tail are filled in here (win_menu.count is the caller's:
 * it splits the tail into items and strings; rects, glass and areas are
 * counted from the bytes). The tail is the pieces one after the other. `fds`
 * holds as many descriptors as the message takes, nfds says how many.
 * On any result but WIN_C_OK the packet is as it was: WIN_C_FULL (it would
 * fit in an empty one), or the enum win_error the other side would answer. */
int win_put(struct win_writer *w, uint16_t op, const void *fixed,
            const struct win_piece *pieces, unsigned npieces, const int32_t *fds, unsigned nfds);

/* ---- reading ---- */
struct win_record {
    uint16_t op;
    uint32_t wire_fixed;       /* the fixed bytes it came with */
    const struct win_msg *msg;
    union win_fixed f;         /* today's struct; fields it came without are 0 */
    const uint8_t *tail;       /* into the packet, any alignment */
    uint32_t tail_len;         /* without the padding */
    const int32_t *fds;        /* its descriptors: msg->fds of them */
    uint32_t nfds;
};
struct win_reader {
    const uint8_t *buf;
    size_t len, at;
    const int32_t *fds;
    uint32_t nfds, used, records;
    uint8_t dir;
    int err;                   /* sticky */
    uint16_t err_op;           /* for FATAL: what the error was about, or 0 */
    uint32_t err_id;
    const struct win_table *table;
};
/* A received packet of `len` bytes and `nfds` descriptors, travelling `dir`. */
void win_reader_init(struct win_reader *r, enum win_dir dir, const void *buf, size_t len,
                     const int32_t *fds, size_t nfds);
/* WIN_C_OK: `out` holds the next record, checked. WIN_C_END: done. Else an
 * enum win_error: the connection ends; `out` means nothing. A record that is
 * the packet's last is only given out if no descriptor is left over. A
 * program's reader (WIN_DIR_EVENT) steps over events it doesn't know; they
 * are taken to carry no descriptor. */
int win_next(struct win_reader *r, struct win_record *out);

/* The server calls this before it acts on a packet: it reads the whole packet
 * through, descriptors counted, from a reader that has given nothing yet.
 * WIN_C_OK: r is as it was; walk it with win_next. Else the enum win_error,
 * which r now holds (with err_op and err_id): act on nothing. */
int win_check_packet(struct win_reader *r);

/* ---- tails of a record from win_next ---- */
/* Element i: 1, or 0 if there is none or the record is of another kind. */
int win_rect_get(const struct win_record *r, uint32_t i, struct win_rect *out);
int win_glass_get(const struct win_record *r, uint32_t i, struct win_glass *out);
int win_area_get(const struct win_record *r, uint32_t i, struct win_area *out);
int win_segment_get(const struct win_record *r, uint32_t i, struct win_segment *out);   /* TEXT_PREEDIT */
/* The text behind a WIN_TEXT_PREEDIT's segments (other records with a text
 * tail have it at r->tail). 0 for another kind of record. */
const char *win_preedit_text(const struct win_record *r, uint32_t *len);

/* The lines of a WIN_MENU, in order. Start with a zeroed iterator. text and
 * keys are item->text_len and item->keys_len bytes, without a NUL. */
struct win_menu_iter { uint32_t i, text_at; };
int win_menu_next(const struct win_record *r, struct win_menu_iter *it, struct win_menu_item *item,
                  const char **text, const char **keys);

/* The types of OFFER_CREATE and OFFER. Start with *at = 0. *type ends with a
 * NUL; len doesn't count it. */
int win_type_next(const struct win_record *r, uint32_t *at, const char **type, uint32_t *len);

#endif
