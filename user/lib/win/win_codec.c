/* c2o-win's encoder and decoder (win_codec.h). One table says what every
 * message of win_proto.h looks like; one function checks a record against it,
 * for the reader and, on what it has just written, for the writer. */
#include <stddef.h>
#include "win_codec.h"

/* The wire is little-endian, like both ends. */
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "little-endian only");

/* ---- the layout both sides compile to ---- */
#define SIZE(t, n)   _Static_assert(sizeof(struct t) == (n), "size of " #t)
#define AT(t, f, n)  _Static_assert(offsetof(struct t, f) == (n), "offset of " #t "." #f)
SIZE(win_head, 8);          SIZE(win_rect, 16);          SIZE(win_glass, 32);         SIZE(win_area, 24);
SIZE(win_menu_item, 16);    SIZE(win_segment, 16);       SIZE(win_hello, 32);         SIZE(win_welcome, 40);
SIZE(win_fatal, 24);        SIZE(win_token, 16);         SIZE(win_id, 16);            SIZE(win_output, 72);
SIZE(win_settings, 64);     SIZE(win_pool_create, 24);   SIZE(win_buffer_create, 40); SIZE(win_surface_create, 24);
SIZE(win_attach, 48);       SIZE(win_rects, 24);         SIZE(win_glass_set, 24);     SIZE(win_sub_place, 32);
SIZE(win_commit, 16);       SIZE(win_frame, 24);         SIZE(win_frame_event, 40);   SIZE(win_window_set, 48);
SIZE(win_text, 16);         SIZE(win_window_state, 24);  SIZE(win_window_place, 32);  SIZE(win_window_owner, 24);
SIZE(win_window_icon, 16);  SIZE(win_window_order, 24);  SIZE(win_areas, 16);         SIZE(win_window_drag, 24);
SIZE(win_serial_req, 24);   SIZE(win_popup_place, 64);   SIZE(win_menu, 24);          SIZE(win_menu_event, 24);
SIZE(win_configure, 64);    SIZE(win_focus, 24);         SIZE(win_pointer, 40);       SIZE(win_button, 48);
SIZE(win_scroll, 56);       SIZE(win_relative, 40);      SIZE(win_key, 56);           SIZE(win_modifiers, 24);
SIZE(win_cursor, 16);       SIZE(win_cursor_image, 32);  SIZE(win_pointer_lock, 32);  SIZE(win_lock_state, 16);
SIZE(win_pointer_warp, 24); SIZE(win_text_state, 56);    SIZE(win_text_preedit, 40);  SIZE(win_text_commit, 32);
SIZE(win_offer_create, 32); SIZE(win_drag_begin, 32);    SIZE(win_offer_io, 24);      SIZE(win_offer_done, 24);
SIZE(win_drop_over, 40);    SIZE(win_drop_status, 24);   SIZE(win_state, 128);
AT(win_head, size, 4);              AT(win_hello, version_min, 12);      AT(win_hello, activation, 24);
AT(win_welcome, max_pool_bytes, 32); AT(win_output, place, 16);          AT(win_buffer_create, offset, 16);
AT(win_attach, src, 24);            AT(win_frame_event, token, 16);      AT(win_menu_item, depth, 8);
AT(win_menu_item, pad, 14);         AT(win_popup_place, anchor, 16);     AT(win_pointer, time, 16);
AT(win_key, sym_latin, 48);         AT(win_state, keys, 32);
_Static_assert(sizeof(union win_fixed) == 128, "room");

/* ---- checks ---- */
#define O(t, f)              offsetof(struct t, f)
#define CHECK_(k, at, w, a, b)  { k, at, w, 0, 0, a, b }
#define PAD(t, f)            CHECK_(WIN_CK_PAD, O(t, f), 4, 0, 0)
#define PAD16(t, f)          CHECK_(WIN_CK_PAD, O(t, f), 2, 0, 0)
#define ZERO(t, f)           CHECK_(WIN_CK_ZERO, O(t, f), 4, 0, 0)
#define RANGE(t, f, a, b)    CHECK_(WIN_CK_RANGE, O(t, f), 4, a, b)
#define RANGE16(t, f, a, b)  CHECK_(WIN_CK_RANGE, O(t, f), 2, a, b)
#define BOOL(t, f)           RANGE(t, f, 0, 1)
#define NOT0(t, f)           RANGE(t, f, 1, 0xffffffffu)
#define SCALE(t, f)          RANGE(t, f, WIN_SCALE_MIN, WIN_SCALE_MAX)
#define MASK(t, f, m)        CHECK_(WIN_CK_MASK, O(t, f), 4, m, 0)
#define I32(t, f, lo, hi)    CHECK_(WIN_CK_I32, O(t, f), 4, (uint32_t)(lo), (uint32_t)(hi))
#define COORD(t, f)          I32(t, f, -WIN_FX_MAX, WIN_FX_MAX)
#define LENGTH(t, f)         I32(t, f, 0, WIN_FX_MAX)
#define LENGTH1(t, f)        I32(t, f, 1, WIN_FX_MAX)
#define ALIGN(t, f, n)       CHECK_(WIN_CK_ALIGN, O(t, f), 4, n, 0)
/* The program's and the server's ids: _ID must name something, _OPT may be 0. */
#define PROG_ID(t, f)        CHECK_(WIN_CK_ID, O(t, f), 4, WIN_ID_PROGRAM, 0)
#define PROG_OPT(t, f)       CHECK_(WIN_CK_ID, O(t, f), 4, WIN_ID_PROGRAM, 1)
#define SERV_ID(t, f)        CHECK_(WIN_CK_ID, O(t, f), 4, WIN_ID_SERVER, 0)
#define SERV_OPT(t, f)       CHECK_(WIN_CK_ID, O(t, f), 4, WIN_ID_SERVER, 1)
#define ONEBIT(t, f, m)      CHECK_(WIN_CK_ONEBIT, O(t, f), 4, m, 0)
#define DISJOINT(t, f, g)    CHECK_(WIN_CK_DISJOINT, O(t, f), 4, O(t, g), 0)
#define NOTBOTH(t, f, m)     CHECK_(WIN_CK_NOTBOTH, O(t, f), 4, m, 0)
#define ATMOST(t, f, g)      CHECK_(WIN_CK_ATMOST, O(t, f), 4, O(t, g), 0)
/* Only when the field `w` has a bit of `bits`; without it the field is 0. */
#define IF_I32(t, w, bits, f, lo, hi) \
    { WIN_CK_I32, O(t, f), 4, O(t, w), bits, (uint32_t)(lo), (uint32_t)(hi) }
#define IF_RANGE(t, w, bits, f, lo, hi)  { WIN_CK_RANGE, O(t, f), 4, O(t, w), bits, lo, hi }
#define IF_MASK(t, w, bits, f, m)        { WIN_CK_MASK, O(t, f), 4, O(t, w), bits, m, 0 }

#define LIST(name) static const struct win_check name[]

LIST(ck_hello) = { RANGE(win_hello, magic, WIN_MAGIC, WIN_MAGIC), RANGE16(win_hello, version_min, 1, 0xffff),
                   RANGE16(win_hello, version_max, 1, 0xffff) };
LIST(ck_pool_create) = { PROG_ID(win_pool_create, id), PAD(win_pool_create, pad) };
LIST(ck_own_id) = { PROG_ID(win_id, id), PAD(win_id, pad) };
LIST(ck_server_id) = { SERV_ID(win_id, id), PAD(win_id, pad) };
LIST(ck_buffer_create) = {
    PROG_ID(win_buffer_create, id), PROG_ID(win_buffer_create, pool), ALIGN(win_buffer_create, offset, 64),
    RANGE(win_buffer_create, w, 1, WIN_MAX_DIM), RANGE(win_buffer_create, h_px, 1, WIN_MAX_DIM),
    ALIGN(win_buffer_create, stride, 4), RANGE(win_buffer_create, format, 1, WIN_FORMAT_COUNT - 1) };
LIST(ck_surface_create) = {
    PROG_ID(win_surface_create, id), RANGE(win_surface_create, role, 1, WIN_ROLE_COUNT - 1),
    PROG_OPT(win_surface_create, parent), PAD(win_surface_create, pad) };
LIST(ck_attach) = {
    PROG_ID(win_attach, surface), PROG_OPT(win_attach, buffer), PAD(win_attach, pad),
    LENGTH(win_attach, src.x), LENGTH(win_attach, src.y), LENGTH(win_attach, src.w), LENGTH(win_attach, src.h),
    LENGTH(win_attach, dst_w), LENGTH(win_attach, dst_h) };
LIST(ck_rects) = { PROG_ID(win_rects, surface), BOOL(win_rects, all), PAD(win_rects, pad) };
LIST(ck_glass_set) = { PROG_ID(win_glass_set, surface), PROG_OPT(win_glass_set, mask), PAD(win_glass_set, pad) };
LIST(ck_sub_place) = {
    PROG_ID(win_sub_place, surface), PROG_ID(win_sub_place, above), BOOL(win_sub_place, below),
    PAD(win_sub_place, pad), COORD(win_sub_place, x), COORD(win_sub_place, y) };
LIST(ck_commit) = { PROG_ID(win_commit, surface) };
LIST(ck_frame) = { PROG_ID(win_frame, surface), MASK(win_frame, want, WIN_WANT_DRAW | WIN_WANT_SHOWN) };
LIST(ck_window_set) = {
    PROG_ID(win_window_set, surface), MASK(win_window_set, what, WIN_SET_ALL),
    IF_I32(win_window_set, what, WIN_SET_MIN, min_w, 0, WIN_FX_MAX),
    IF_I32(win_window_set, what, WIN_SET_MIN, min_h, 0, WIN_FX_MAX),
    IF_I32(win_window_set, what, WIN_SET_MAX, max_w, 0, WIN_FX_MAX),
    IF_I32(win_window_set, what, WIN_SET_MAX, max_h, 0, WIN_FX_MAX),
    IF_RANGE(win_window_set, what, WIN_SET_LEVEL, level, 1, WIN_LEVEL_COUNT - 1),
    IF_RANGE(win_window_set, what, WIN_SET_OPACITY, opacity, 0, 65535),
    IF_MASK(win_window_set, what, WIN_SET_FLAGS, flags, WIN_F_ALL),
    IF_RANGE(win_window_set, what, WIN_SET_FRAME, frame, 1, WIN_FRAME_COUNT - 1) };
LIST(ck_title) = { PROG_ID(win_text, surface) };
LIST(ck_window_state) = {
    PROG_ID(win_window_state, surface), MASK(win_window_state, set, WIN_ST_ASK),
    MASK(win_window_state, clear, WIN_ST_ASK), DISJOINT(win_window_state, clear, set),
    SERV_OPT(win_window_state, output) };
LIST(ck_window_place) = {
    PROG_ID(win_window_place, surface), MASK(win_window_place, what, WIN_PLACE_ALL),
    IF_I32(win_window_place, what, WIN_PLACE_POS, r.x, -WIN_FX_MAX, WIN_FX_MAX),
    IF_I32(win_window_place, what, WIN_PLACE_POS, r.y, -WIN_FX_MAX, WIN_FX_MAX),
    IF_I32(win_window_place, what, WIN_PLACE_SIZE, r.w, 0, WIN_FX_MAX),
    IF_I32(win_window_place, what, WIN_PLACE_SIZE, r.h, 0, WIN_FX_MAX) };
LIST(ck_window_owner) = {
    PROG_ID(win_window_owner, surface), PROG_OPT(win_window_owner, owner),
    MASK(win_window_owner, flags, WIN_OWNER_FLAGS), PAD(win_window_owner, pad) };
LIST(ck_window_icon) = { PROG_ID(win_window_icon, surface), PROG_OPT(win_window_icon, buffer) };
LIST(ck_window_order) = {
    PROG_ID(win_window_order, surface), PROG_OPT(win_window_order, other), BOOL(win_window_order, below),
    PAD(win_window_order, pad) };
LIST(ck_areas) = { PROG_ID(win_areas, surface) };
LIST(ck_window_drag) = {
    PROG_ID(win_window_drag, surface), MASK(win_window_drag, edges, WIN_EDGES),
    NOTBOTH(win_window_drag, edges, WIN_EDGE_LEFT | WIN_EDGE_RIGHT),
    NOTBOTH(win_window_drag, edges, WIN_EDGE_TOP | WIN_EDGE_BOTTOM), PAD(win_window_drag, pad) };
LIST(ck_activate) = { PROG_ID(win_serial_req, id), ZERO(win_serial_req, on), PAD(win_serial_req, pad) };
LIST(ck_capture) = { PROG_ID(win_serial_req, id), BOOL(win_serial_req, on), PAD(win_serial_req, pad) };
LIST(ck_clipboard) = { PROG_OPT(win_serial_req, id), ZERO(win_serial_req, on), PAD(win_serial_req, pad) };
LIST(ck_popup_place) = {
    PROG_ID(win_popup_place, surface), COORD(win_popup_place, anchor.x), COORD(win_popup_place, anchor.y),
    LENGTH(win_popup_place, anchor.w), LENGTH(win_popup_place, anchor.h), LENGTH(win_popup_place, w),
    LENGTH(win_popup_place, h_fx), RANGE(win_popup_place, side, 1, WIN_SIDE_COUNT - 1),
    MASK(win_popup_place, flags, WIN_POPUP_FLAGS), RANGE(win_popup_place, align, 1, WIN_ALIGN_COUNT - 1),
    PAD(win_popup_place, pad), COORD(win_popup_place, off_x), COORD(win_popup_place, off_y) };
LIST(ck_menu) = { PROG_OPT(win_menu, surface), PAD(win_menu, pad) };
LIST(ck_cursor) = { PROG_ID(win_cursor, surface), RANGE(win_cursor, shape, 1, WIN_CUR_COUNT - 1) };
LIST(ck_cursor_image) = {
    PROG_ID(win_cursor_image, surface), PROG_OPT(win_cursor_image, buffer), PAD(win_cursor_image, pad),
    COORD(win_cursor_image, hot_x), COORD(win_cursor_image, hot_y) };
LIST(ck_pointer_lock) = {
    PROG_ID(win_pointer_lock, surface), RANGE(win_pointer_lock, mode, 0, WIN_LOCK_COUNT - 1),
    COORD(win_pointer_lock, r.x), COORD(win_pointer_lock, r.y), LENGTH(win_pointer_lock, r.w),
    LENGTH(win_pointer_lock, r.h) };
LIST(ck_pointer_warp) = {
    PROG_ID(win_pointer_warp, surface), COORD(win_pointer_warp, x), COORD(win_pointer_warp, y) };
LIST(ck_text_state) = {
    PROG_ID(win_text_state, surface), RANGE(win_text_state, purpose, 0, WIN_TEXT_COUNT - 1),
    COORD(win_text_state, caret.x), COORD(win_text_state, caret.y), LENGTH(win_text_state, caret.w),
    LENGTH(win_text_state, caret.h), ATMOST(win_text_state, sel_start, text_len),
    ATMOST(win_text_state, sel_end, text_len), ATMOST(win_text_state, sel_start, sel_end),
    MASK(win_text_state, flags, WIN_TEXT_RESET),
    PAD(win_text_state, pad) };
/* A program may not know yet what its offer is for: 0. The server does. */
LIST(ck_offer_create) = {
    PROG_ID(win_offer_create, id), MASK(win_offer_create, actions, WIN_ACTS),
    RANGE(win_offer_create, kind, 0, WIN_OFFER_KINDS - 1), PAD(win_offer_create, pad) };
LIST(ck_drag_begin) = {
    PROG_ID(win_drag_begin, surface), PROG_OPT(win_drag_begin, offer), PROG_OPT(win_drag_begin, icon),
    COORD(win_drag_begin, hot_x), COORD(win_drag_begin, hot_y) };
LIST(ck_offer_read) = { SERV_ID(win_offer_io, id), NOT0(win_offer_io, transfer), PAD(win_offer_io, pad) };
LIST(ck_offer_sent) = { PROG_ID(win_offer_done, id), BOOL(win_offer_done, ok), NOT0(win_offer_done, transfer) };
LIST(ck_drop_status) = {
    SERV_ID(win_drop_status, offer), ONEBIT(win_drop_status, action, WIN_ACTS), ZERO(win_drop_status, final) };

LIST(ck_welcome) = {
    RANGE16(win_welcome, version, 1, 0xffff), PAD16(win_welcome, pad),
    RANGE(win_welcome, state_bytes, sizeof(struct win_state), 0xffffffffu) };
LIST(ck_fatal) = { RANGE(win_fatal, code, 1, WIN_E_COUNT - 1) };
/* WIN_OUT_GONE and its zeros are in ex_output. */
LIST(ck_output) = {
    SERV_ID(win_output, id), MASK(win_output, flags, WIN_OUT_FLAGS), COORD(win_output, place.x),
    COORD(win_output, place.y), LENGTH(win_output, place.w), LENGTH(win_output, place.h),
    COORD(win_output, work.x), COORD(win_output, work.y), LENGTH(win_output, work.w),
    LENGTH(win_output, work.h), ALIGN(win_output, scale, WIN_FX / 4), PAD(win_output, pad) };
LIST(ck_settings) = {
    MASK(win_settings, flags, WIN_PREF_FLAGS), SCALE(win_settings, text_scale),
    SCALE(win_settings, pointer_scale), LENGTH(win_settings, full[0]), LENGTH(win_settings, full[1]),
    LENGTH(win_settings, full[2]), LENGTH(win_settings, full[3]), LENGTH(win_settings, merged[0]),
    LENGTH(win_settings, merged[1]), LENGTH(win_settings, merged[2]), LENGTH(win_settings, merged[3]) };
LIST(ck_frame_draw) = { PROG_ID(win_frame_event, surface), MASK(win_frame_event, flags, 0) };
LIST(ck_frame_shown) = { PROG_ID(win_frame_event, surface), MASK(win_frame_event, flags, WIN_SHOWN_FLAGS) };
LIST(ck_configure) = {
    PROG_ID(win_configure, surface), NOT0(win_configure, serial), COORD(win_configure, r.x),
    COORD(win_configure, r.y), LENGTH(win_configure, r.w), LENGTH(win_configure, r.h),
    MASK(win_configure, states, WIN_ST_ALL), SCALE(win_configure, scale), ALIGN(win_configure, scale, WIN_FX / 4),
    SERV_OPT(win_configure, output), PAD(win_configure, pad), LENGTH(win_configure, left),
    LENGTH(win_configure, top), LENGTH(win_configure, right), LENGTH(win_configure, bottom) };
/* The item is the program's number for a line, not an object: any but 0. */
LIST(ck_menu_event) = {
    PROG_OPT(win_menu_event, surface), CHECK_(WIN_CK_ID, O(win_menu_event, item), 4, WIN_ID_EITHER, 0),
    PAD(win_menu_event, pad) };
LIST(ck_focus) = { PROG_ID(win_focus, surface), BOOL(win_focus, in), MASK(win_focus, mods, WIN_MODS) };
LIST(ck_pointer) = {
    PROG_ID(win_pointer, surface), RANGE(win_pointer, what, 1, WIN_PTR_COUNT - 1),
    MASK(win_pointer, buttons, 0xfffffffeu), COORD(win_pointer, x), COORD(win_pointer, y) };
LIST(ck_button) = {
    PROG_ID(win_button, surface), RANGE(win_button, button, 1, WIN_BTN_COUNT - 1), BOOL(win_button, down),
    NOT0(win_button, clicks), MASK(win_button, mods, WIN_MODS), COORD(win_button, x), COORD(win_button, y) };
LIST(ck_scroll) = {
    PROG_ID(win_scroll, surface), RANGE(win_scroll, phase, 1, WIN_SCROLL_COUNT - 1),
    MASK(win_scroll, mods, WIN_MODS), COORD(win_scroll, dx), COORD(win_scroll, dy), BOOL(win_scroll, inverted),
    PAD(win_scroll, pad) };
LIST(ck_relative) = {
    PROG_ID(win_relative, surface), PAD(win_relative, pad), COORD(win_relative, dx), COORD(win_relative, dy),
    COORD(win_relative, raw_dx), COORD(win_relative, raw_dy) };
/* The surrogates among sym* are refused in ex_key. */
LIST(ck_key) = {
    PROG_ID(win_key, surface), RANGE(win_key, code, 0, WIN_KEY_CODES - 1),
    RANGE(win_key, state, 0, WIN_KEY_COUNT - 1), MASK(win_key, mods, WIN_MODS), RANGE(win_key, sym, 0, 0x10ffff),
    RANGE(win_key, sym_shift, 0, 0x10ffff), RANGE(win_key, sym_latin, 0, 0x10ffff), PAD(win_key, pad) };
LIST(ck_modifiers) = {
    PROG_ID(win_modifiers, surface), MASK(win_modifiers, mods, WIN_MODS), PAD(win_modifiers, pad) };
LIST(ck_lock_state) = {
    PROG_ID(win_lock_state, surface), RANGE(win_lock_state, mode, 0, WIN_LOCK_COUNT - 1) };
/* That the selection is in the text is in ex_preedit. ATMOST compares
 * unsigned, which -1 and -1 pass too. */
LIST(ck_text_preedit) = {
    PROG_ID(win_text_preedit, surface), I32(win_text_preedit, sel_start, -1, WIN_MAX_TEXT),
    I32(win_text_preedit, sel_end, -1, WIN_MAX_TEXT), ATMOST(win_text_preedit, sel_start, sel_end) };
LIST(ck_text_commit) = { PROG_ID(win_text_commit, surface), PAD(win_text_commit, pad) };
LIST(ck_offer) = {
    SERV_ID(win_offer_create, id), MASK(win_offer_create, actions, WIN_ACTS),
    RANGE(win_offer_create, kind, 1, WIN_OFFER_KINDS - 1), PAD(win_offer_create, pad) };
LIST(ck_offer_send) = { PROG_ID(win_offer_io, id), NOT0(win_offer_io, transfer), PAD(win_offer_io, pad) };
LIST(ck_offer_ready) = { SERV_ID(win_offer_done, id), BOOL(win_offer_done, ok), NOT0(win_offer_done, transfer) };
LIST(ck_drop_over) = {
    PROG_ID(win_drop_over, surface), SERV_ID(win_drop_over, offer), MASK(win_drop_over, actions, WIN_ACTS),
    MASK(win_drop_over, mods, WIN_MODS), PAD(win_drop_over, pad), COORD(win_drop_over, x),
    COORD(win_drop_over, y) };
LIST(ck_drop_result) = {
    PROG_ID(win_drop_status, offer), ONEBIT(win_drop_status, action, WIN_ACTS), ZERO(win_drop_status, serial),
    BOOL(win_drop_status, final) };

/* ---- rules between fields ---- */
/* Whether `at` is in a well-formed text of n bytes and between two of its
 * characters (or at an end). */
static int between(const uint8_t *s, uint32_t n, uint32_t at)
{
    return at == n || (at < n && (s[at] & 0xc0) != 0x80);
}

/* Buffers: the rows hold their pixels. That they are in the pool is the
 * server's to check. */
static int ex_buffer_create(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_buffer_create *b = &f->buffer_create;
    return b->stride >= b->w * (b->format == WIN_A8 ? 1u : 4u) ? 0 : WIN_E_FORMAT;
}
static int ex_pool_create(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    return f->pool_create.bytes ? 0 : WIN_E_FORMAT;
}
/* A rect that is either all 0 or has a w and a h. */
static int whole_or_real(const struct win_rect *r)
{
    return (r->w > 0 && r->h > 0) || !(r->x | r->y | r->w | r->h);
}
static int scale_ok(uint32_t s) { return s >= WIN_SCALE_MIN && s <= WIN_SCALE_MAX; }
/* No buffer, no image: nothing else is said. */
static int ex_cursor_image(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_cursor_image *c = &f->cursor_image;
    if (!c->buffer) return c->scale | c->hot_x | c->hot_y ? WIN_E_FORMAT : 0;
    return scale_ok(c->scale) ? 0 : WIN_E_FORMAT;
}
/* A max of 0 is no limit; an unselected one is 0 too. */
static int ex_window_set(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_window_set *s = &f->window_set;
    return (s->max_w && s->min_w > s->max_w) || (s->max_h && s->min_h > s->max_h) ? WIN_E_FORMAT : 0;
}
static int ex_window_owner(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    return f->window_owner.owner == f->window_owner.surface ? WIN_E_FORMAT : 0;
}
static int ex_hello(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    return f->hello.version_min <= f->hello.version_max ? 0 : WIN_E_FORMAT;
}
static int ex_surface_create(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_surface_create *s = &f->surface_create;
    if (s->parent == s->id) return WIN_E_FORMAT;
    if ((s->role == WIN_ROLE_POPUP || s->role == WIN_ROLE_SUB) && !s->parent) return WIN_E_ID;
    return s->role == WIN_ROLE_ICON && s->parent ? WIN_E_FORMAT : 0;
}
static int ex_attach(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_attach *a = &f->attach;
    /* Detaching says nothing else. */
    if (!a->buffer)
        return a->scale | a->src.x | a->src.y | a->src.w | a->src.h | a->dst_w | a->dst_h ? WIN_E_FORMAT : 0;
    return scale_ok(a->scale) && whole_or_real(&a->src) && !a->dst_w == !a->dst_h ? 0 : WIN_E_FORMAT;
}
static int ex_rects(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    return f->rects.all && f->rects.count ? WIN_E_FORMAT : 0;
}
static int ex_pointer_lock(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    return f->pointer_lock.mode != WIN_LOCK_CONFINE || whole_or_real(&f->pointer_lock.r) ? 0 : WIN_E_FORMAT;
}
static int ex_text_state(const union win_fixed *f, const uint8_t *tail)
{
    const struct win_text_state *t = &f->text_state;
    if (t->purpose == WIN_TEXT_PASSWORD && t->text_len) return WIN_E_FORMAT;
    return between(tail, t->text_len, t->sel_start) && between(tail, t->text_len, t->sel_end) ? 0 : WIN_E_FORMAT;
}
static int ex_output(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_output *o = &f->output;
    if (!(o->flags & WIN_OUT_GONE)) return scale_ok(o->scale) ? 0 : WIN_E_FORMAT;
    /* Unplugged: nothing but the id and the flag. */
    static const uint8_t zero[sizeof *o - offsetof(struct win_output, place)];
    if (o->flags != WIN_OUT_GONE) return WIN_E_FORMAT;
    const uint8_t *rest = (const uint8_t *)o + offsetof(struct win_output, place);
    for (size_t i = 0; i < sizeof zero; i++)
        if (rest[i] != zero[i]) return WIN_E_FORMAT;
    return 0;
}
static int surrogate(uint32_t c) { return c >= 0xd800 && c <= 0xdfff; }
static int ex_key(const union win_fixed *f, const uint8_t *tail)
{
    (void)tail;
    const struct win_key *k = &f->key;
    return surrogate(k->sym) || surrogate(k->sym_shift) || surrogate(k->sym_latin) ? WIN_E_FORMAT : 0;
}
static int ex_preedit(const union win_fixed *f, const uint8_t *tail)
{
    const struct win_text_preedit *p = &f->text_preedit;
    if ((p->sel_start < 0) != (p->sel_end < 0)) return WIN_E_FORMAT;
    if (p->sel_start < 0) return 0;
    const uint8_t *text = tail + (size_t)p->segments * sizeof(struct win_segment);
    return between(text, p->text_len, (uint32_t)p->sel_start) && between(text, p->text_len, (uint32_t)p->sel_end)
               ? 0 : WIN_E_FORMAT;
}

/* ---- elements ---- */
#define COUNT(a) (sizeof (a) / sizeof (a)[0])
LIST(ck_rect) = { COORD(win_rect, x), COORD(win_rect, y), LENGTH1(win_rect, w), LENGTH1(win_rect, h) };
LIST(ck_glass) = {
    COORD(win_glass, r.x), COORD(win_glass, r.y), LENGTH1(win_glass, r.w), LENGTH1(win_glass, r.h),
    LENGTH(win_glass, radius), RANGE(win_glass, variant, 1, WIN_GLASS_COUNT - 1),
    RANGE(win_glass, token, 0, WIN_TOKEN_COUNT - 1), PAD(win_glass, pad) };
LIST(ck_area) = {
    COORD(win_area, r.x), COORD(win_area, r.y), LENGTH1(win_area, r.w), LENGTH1(win_area, r.h),
    RANGE(win_area, kind, 1, WIN_AREA_COUNT - 1), PAD(win_area, pad) };
LIST(ck_menu_item) = {
    MASK(win_menu_item, flags, WIN_MENU_FLAGS), RANGE16(win_menu_item, depth, 0, WIN_MENU_DEPTHS - 1),
    PAD16(win_menu_item, pad) };
LIST(ck_segment) = { RANGE(win_segment, style, 1, WIN_SEG_COUNT - 1), PAD(win_segment, pad) };

#define ELEM(name, t, list) static const struct win_elem name = { sizeof(struct t), COUNT(list), list }
ELEM(el_rect, win_rect, ck_rect);
ELEM(el_glass, win_glass, ck_glass);
ELEM(el_area, win_area, ck_area);
ELEM(el_menu_item, win_menu_item, ck_menu_item);
ELEM(el_segment, win_segment, ck_segment);

/* ---- the table ---- */
/* Version 1's fixed part is today's: nothing has shipped. A later field
 * changes `now` of its row (the struct's size) and leaves v1 a number. */
#define MSG(o, d, t, chk, ...) \
    { .op = o, .dir = d, .v1 = sizeof(struct t), .now = sizeof(struct t), \
      .checks = chk, .nchecks = COUNT(chk), .name = #o, __VA_ARGS__ }
#define REQ(o, t, chk, ...) MSG(o, WIN_DIR_REQUEST, t, chk, __VA_ARGS__)
#define EVT(o, t, chk, ...) MSG(o, WIN_DIR_EVENT, t, chk, __VA_ARGS__)
/* No checks: a token may be anything. */
#define TOKEN(o, d) { .op = o, .dir = d, .v1 = sizeof(struct win_token), .now = sizeof(struct win_token), .name = #o }
#define TEXT(t, f, max)   .tail = WIN_TAIL_TEXT, .len_at = O(t, f), .len_limit = max
#define ARRAY(t, e, max)  .tail = WIN_TAIL_ARRAY, .count_at = O(t, count), .elem = &e, .limit = max
#define TYPES             .tail = WIN_TAIL_TYPES, .count_at = O(win_offer_create, count), \
    .len_at = O(win_offer_create, types_len), .limit = WIN_MAX_OFFER_TYPES, .len_limit = WIN_MAX_TYPES
#define EXTRA(fn)         .extra = fn

static const struct win_msg messages[] = {
    REQ(WIN_HELLO, win_hello, ck_hello, .place = WIN_AT_FIRST, TEXT(win_hello, app_len, WIN_MAX_NAME),
        EXTRA(ex_hello), .loose = 1),
    TOKEN(WIN_SYNC, WIN_DIR_REQUEST),
    TOKEN(WIN_PONG, WIN_DIR_REQUEST),
    REQ(WIN_POOL_CREATE, win_pool_create, ck_pool_create, .fds = 1, EXTRA(ex_pool_create)),
    REQ(WIN_POOL_DESTROY, win_id, ck_own_id),
    REQ(WIN_BUFFER_CREATE, win_buffer_create, ck_buffer_create, EXTRA(ex_buffer_create)),
    REQ(WIN_BUFFER_DESTROY, win_id, ck_own_id),
    REQ(WIN_SURFACE_CREATE, win_surface_create, ck_surface_create, EXTRA(ex_surface_create)),
    REQ(WIN_SURFACE_DESTROY, win_id, ck_own_id),
    REQ(WIN_ATTACH, win_attach, ck_attach, EXTRA(ex_attach)),
    REQ(WIN_DAMAGE, win_rects, ck_rects, ARRAY(win_rects, el_rect, WIN_MAX_RECTS), EXTRA(ex_rects)),
    REQ(WIN_OPAQUE, win_rects, ck_rects, ARRAY(win_rects, el_rect, WIN_MAX_RECTS), EXTRA(ex_rects)),
    REQ(WIN_INPUT_AREA, win_rects, ck_rects, ARRAY(win_rects, el_rect, WIN_MAX_RECTS), EXTRA(ex_rects)),
    REQ(WIN_GLASS, win_glass_set, ck_glass_set, ARRAY(win_glass_set, el_glass, WIN_MAX_GLASS)),
    REQ(WIN_SUB_PLACE, win_sub_place, ck_sub_place),
    REQ(WIN_COMMIT, win_commit, ck_commit),
    REQ(WIN_FRAME, win_frame, ck_frame),
    REQ(WIN_WINDOW_SET, win_window_set, ck_window_set, EXTRA(ex_window_set)),
    REQ(WIN_WINDOW_TITLE, win_text, ck_title, TEXT(win_text, text_len, WIN_MAX_TITLE)),
    REQ(WIN_WINDOW_STATE, win_window_state, ck_window_state),
    REQ(WIN_WINDOW_PLACE, win_window_place, ck_window_place),
    REQ(WIN_WINDOW_ORDER, win_window_order, ck_window_order),
    REQ(WIN_WINDOW_AREAS, win_areas, ck_areas, ARRAY(win_areas, el_area, WIN_MAX_AREAS)),
    REQ(WIN_WINDOW_DRAG, win_window_drag, ck_window_drag),
    REQ(WIN_WINDOW_ACTIVATE, win_serial_req, ck_activate),
    REQ(WIN_WINDOW_OWNER, win_window_owner, ck_window_owner, EXTRA(ex_window_owner)),
    REQ(WIN_WINDOW_ICON, win_window_icon, ck_window_icon),
    REQ(WIN_WINDOW_ATTENTION, win_id, ck_own_id),
    REQ(WIN_POPUP_PLACE, win_popup_place, ck_popup_place),
    REQ(WIN_MENU, win_menu, ck_menu, .tail = WIN_TAIL_MENU, .count_at = O(win_menu, count),
        .len_at = O(win_menu, text_len), .elem = &el_menu_item, .limit = WIN_MAX_MENU,
        .len_limit = WIN_PACKET_BYTES),
    REQ(WIN_CURSOR, win_cursor, ck_cursor),
    REQ(WIN_CURSOR_IMAGE, win_cursor_image, ck_cursor_image, EXTRA(ex_cursor_image)),
    REQ(WIN_POINTER_CAPTURE, win_serial_req, ck_capture),
    REQ(WIN_POINTER_LOCK, win_pointer_lock, ck_pointer_lock, EXTRA(ex_pointer_lock)),
    REQ(WIN_POINTER_WARP, win_pointer_warp, ck_pointer_warp),
    REQ(WIN_TEXT_STATE, win_text_state, ck_text_state, TEXT(win_text_state, text_len, WIN_MAX_TEXT),
        EXTRA(ex_text_state)),
    REQ(WIN_OFFER_CREATE, win_offer_create, ck_offer_create, TYPES),
    REQ(WIN_OFFER_DESTROY, win_id, ck_own_id),
    REQ(WIN_CLIPBOARD_SET, win_serial_req, ck_clipboard),
    REQ(WIN_DRAG_BEGIN, win_drag_begin, ck_drag_begin),
    REQ(WIN_OFFER_READ, win_offer_io, ck_offer_read, .fds = 1),
    REQ(WIN_OFFER_SENT, win_offer_done, ck_offer_sent),
    REQ(WIN_DROP_STATUS, win_drop_status, ck_drop_status),
    REQ(WIN_DROP_DONE, win_drop_status, ck_drop_status),

    EVT(WIN_WELCOME, win_welcome, ck_welcome, .place = WIN_AT_FIRST, .fds = 1),
    EVT(WIN_FATAL, win_fatal, ck_fatal, .place = WIN_AT_LAST, TEXT(win_fatal, text_len, WIN_MAX_TEXT)),
    TOKEN(WIN_DONE, WIN_DIR_EVENT),
    TOKEN(WIN_PING, WIN_DIR_EVENT),
    EVT(WIN_OUTPUT, win_output, ck_output, TEXT(win_output, name_len, WIN_MAX_NAME), EXTRA(ex_output)),
    EVT(WIN_SETTINGS, win_settings, ck_settings),
    EVT(WIN_BUFFER_RELEASE, win_id, ck_own_id),
    EVT(WIN_FRAME_DRAW, win_frame_event, ck_frame_draw),
    EVT(WIN_FRAME_SHOWN, win_frame_event, ck_frame_shown),
    EVT(WIN_CONFIGURE, win_configure, ck_configure),
    EVT(WIN_CLOSE, win_id, ck_own_id),
    EVT(WIN_POPUP_DONE, win_id, ck_own_id),
    EVT(WIN_MENU_CHOSEN, win_menu_event, ck_menu_event),
    EVT(WIN_MENU_OPENING, win_menu_event, ck_menu_event),
    EVT(WIN_FOCUS, win_focus, ck_focus),
    EVT(WIN_POINTER, win_pointer, ck_pointer),
    EVT(WIN_BUTTON, win_button, ck_button),
    EVT(WIN_SCROLL, win_scroll, ck_scroll),
    EVT(WIN_RELATIVE, win_relative, ck_relative),
    EVT(WIN_KEY, win_key, ck_key, TEXT(win_key, text_len, WIN_MAX_TEXT), EXTRA(ex_key)),
    EVT(WIN_MODIFIERS, win_modifiers, ck_modifiers),
    EVT(WIN_CAPTURE_LOST, win_id, ck_own_id),
    EVT(WIN_LOCK_STATE, win_lock_state, ck_lock_state),
    EVT(WIN_TEXT_PREEDIT, win_text_preedit, ck_text_preedit, .tail = WIN_TAIL_SEGMENTS,
        .count_at = O(win_text_preedit, segments), .len_at = O(win_text_preedit, text_len), .elem = &el_segment,
        .limit = WIN_MAX_SEGMENTS, .len_limit = WIN_MAX_TEXT, EXTRA(ex_preedit)),
    EVT(WIN_TEXT_COMMIT, win_text_commit, ck_text_commit, TEXT(win_text_commit, text_len, WIN_MAX_TEXT)),
    EVT(WIN_OFFER, win_offer_create, ck_offer, TYPES),
    EVT(WIN_OFFER_GONE, win_id, ck_server_id),
    EVT(WIN_OFFER_SEND, win_offer_io, ck_offer_send, .fds = 1),
    EVT(WIN_OFFER_READY, win_offer_done, ck_offer_ready),
    EVT(WIN_OFFER_CANCELLED, win_id, ck_own_id),
    EVT(WIN_DROP_OVER, win_drop_over, ck_drop_over),
    EVT(WIN_DROP_LEAVE, win_id, ck_own_id),
    EVT(WIN_DROP, win_drop_over, ck_drop_over),
    EVT(WIN_DROP_RESULT, win_drop_status, ck_drop_result),
};
const struct win_table win_table = { messages, COUNT(messages) };

const struct win_msg *win_msg_find(const struct win_table *t, uint16_t op)
{
    for (uint32_t i = 0; i < t->n; i++)
        if (t->msg[i].op == op) return &t->msg[i];
    return 0;
}

/* ---- checking a record ---- */
static uint32_t load(const void *p, unsigned width)
{
    uint16_t s;
    uint32_t v;
    if (width == 2) { __builtin_memcpy(&s, p, 2); return s; }
    __builtin_memcpy(&v, p, 4);
    return v;
}

static size_t pad8(size_t n) { return (n + 7) & ~(size_t)7; }

/* A conditional field whose bit isn't set. */
static int unselected(const uint8_t *p, const struct win_check *c)
{
    return c->when_mask && !(load(p + c->when_at, 4) & c->when_mask);
}

/* The struct at p against a list of checks. */
static int check(const uint8_t *p, const struct win_check *c, unsigned n)
{
    for (; n; n--, c++) {
        uint32_t v = load(p + c->at, c->width);
        if (unselected(p, c)) {
            if (v) return WIN_E_FORMAT;
            continue;
        }
        int ok = 0;
        switch (c->kind) {
        case WIN_CK_PAD:
        case WIN_CK_ZERO:     ok = !v; break;
        case WIN_CK_RANGE:    ok = v >= c->a && v <= c->b; break;
        case WIN_CK_MASK:     ok = !(v & ~c->a); break;
        case WIN_CK_I32:      ok = (int32_t)v >= (int32_t)c->a && (int32_t)v <= (int32_t)c->b; break;
        case WIN_CK_ALIGN:    ok = !(v & (c->a - 1)); break;
        case WIN_CK_ID:
            ok = !v ? c->b != 0
                    : c->a == WIN_ID_EITHER || (v >= WIN_SERVER_ID) == (c->a == WIN_ID_SERVER);
            if (!ok) return WIN_E_ID;
            break;
        case WIN_CK_ONEBIT:   ok = !(v & ~c->a) && !(v & (v - 1)); break;
        case WIN_CK_DISJOINT: ok = !(v & load(p + c->a, 4)); break;
        case WIN_CK_NOTBOTH:  ok = (v & c->a) != c->a; break;
        case WIN_CK_ATMOST:   ok = v <= load(p + c->a, 4); break;
        }
        if (!ok) return WIN_E_FORMAT;
    }
    return 0;
}

/* Well-formed UTF-8 without a NUL: no overlong form, no surrogate, nothing
 * above U+10FFFF. */
static int utf8(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i++];
        if (c >= 1 && c < 0x80) continue;
        uint8_t lo = 0x80, hi = 0xbf;        /* what the second byte may be */
        unsigned more;
        if (c >= 0xc2 && c <= 0xdf) more = 1;
        else if (c >= 0xe0 && c <= 0xef) { more = 2; if (c == 0xe0) lo = 0xa0; if (c == 0xed) hi = 0x9f; }
        else if (c >= 0xf0 && c <= 0xf4) { more = 3; if (c == 0xf0) lo = 0x90; if (c == 0xf4) hi = 0x8f; }
        else return 0;
        if (n - i < more || s[i] < lo || s[i] > hi) return 0;
        for (i++, more--; more; i++, more--)
            if ((s[i] & 0xc0) != 0x80) return 0;
    }
    return 1;
}

static int check_elems(const uint8_t *p, uint32_t n, const struct win_elem *e)
{
    for (uint32_t i = 0; i < n; i++, p += e->size) {
        int rc = check(p, e->checks, e->nchecks);
        if (rc) return rc;
    }
    return 0;
}

/* The lines of a menu: the depth rule, the ids, and strings that fill
 * exactly text_len bytes. */
static int check_menu(const uint8_t *tail, uint32_t count, uint32_t text_len)
{
    const uint8_t *text = tail + (size_t)count * sizeof(struct win_menu_item);
    uint32_t at = 0, depth = 0, above = 0;      /* the flags of the line before */
    for (uint32_t i = 0; i < count; i++) {
        struct win_menu_item it;
        __builtin_memcpy(&it, tail + (size_t)i * sizeof it, sizeof it);
        if (it.depth > depth + 1) return WIN_E_FORMAT;
        /* Deeper than the one before: that one is its parent. The first line
         * has none (above is 0), so it is in the bar. */
        if (it.depth > depth && (above & (WIN_MENU_SUBMENU | WIN_MENU_SEPARATOR)) != WIN_MENU_SUBMENU)
            return WIN_E_FORMAT;
        depth = it.depth;
        above = it.flags;
        if (!it.id != !!(it.flags & WIN_MENU_SEPARATOR)) return WIN_E_ID;
        if (it.text_len > text_len - at || !utf8(text + at, it.text_len)) return WIN_E_FORMAT;
        at += it.text_len;
        if (it.keys_len > text_len - at || !utf8(text + at, it.keys_len)) return WIN_E_FORMAT;
        at += it.keys_len;
    }
    return at == text_len ? 0 : WIN_E_FORMAT;
}

/* Segments in order, without overlap, inside the text that follows them,
 * each edge between two characters. */
static int check_segments(const uint8_t *tail, uint32_t count, uint32_t text_len)
{
    const uint8_t *text = tail + (size_t)count * sizeof(struct win_segment);
    uint32_t end = 0;
    for (uint32_t i = 0; i < count; i++) {
        struct win_segment s;
        __builtin_memcpy(&s, tail + (size_t)i * sizeof s, sizeof s);
        if (s.start < end || s.end < s.start || !between(text, text_len, s.start) || !between(text, text_len, s.end))
            return WIN_E_FORMAT;
        end = s.end;
    }
    return 0;
}

/* `count` strings, none empty or over WIN_MAX_NAME, each ended by a NUL. */
static int check_types(const uint8_t *p, uint32_t len, uint32_t count)
{
    uint32_t start = 0, n = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (p[i]) continue;
        if (i - start > WIN_MAX_NAME) return WIN_E_LIMIT;
        if (i == start || !utf8(p + start, i - start)) return WIN_E_FORMAT;
        start = i + 1;
        n++;
    }
    return start == len && n == count ? 0 : WIN_E_FORMAT;
}

/* A record whose head has passed: `size` bytes at p, `fixed` of them the
 * fixed part. Fills out's struct and tail. */
static int check_record(const struct win_msg *m, const uint8_t *p, uint32_t fixed, uint32_t size,
                        struct win_record *out)
{
    if (fixed < m->v1 || m->now > sizeof out->f) return WIN_E_FORMAT;
    for (uint32_t i = m->now; !m->loose && i < fixed; i++)
        if (p[i]) return WIN_E_FORMAT;
    __builtin_memset(&out->f, 0, sizeof out->f);
    __builtin_memcpy(&out->f, p, fixed < m->now ? fixed : m->now);
    const uint8_t *f = (const uint8_t *)&out->f;
    int rc = check(f, m->checks, m->nchecks);
    if (rc) return rc;

    uint32_t count = 0, len = 0;
    if (m->tail == WIN_TAIL_ARRAY || m->tail == WIN_TAIL_MENU || m->tail == WIN_TAIL_SEGMENTS ||
        m->tail == WIN_TAIL_TYPES) {
        count = load(f + m->count_at, 4);
        if (count > m->limit) return WIN_E_LIMIT;
    }
    if (m->tail == WIN_TAIL_TEXT || m->tail == WIN_TAIL_MENU || m->tail == WIN_TAIL_SEGMENTS ||
        m->tail == WIN_TAIL_TYPES) {
        len = load(f + m->len_at, 4);
        if (len > m->len_limit) return WIN_E_LIMIT;
    }
    /* The limits keep this far from overflow. */
    size_t bytes = len;
    if (m->tail == WIN_TAIL_ARRAY || m->tail == WIN_TAIL_MENU || m->tail == WIN_TAIL_SEGMENTS)
        bytes += (size_t)count * m->elem->size;
    if (size - fixed != pad8(bytes)) return WIN_E_FORMAT;
    const uint8_t *tail = p + fixed;
    for (size_t i = bytes; i < pad8(bytes); i++)
        if (tail[i]) return WIN_E_FORMAT;

    switch (m->tail) {
    case WIN_TAIL_TEXT:
        rc = utf8(tail, len) ? 0 : WIN_E_FORMAT;
        break;
    case WIN_TAIL_ARRAY:
        rc = check_elems(tail, count, m->elem);
        break;
    case WIN_TAIL_MENU:
        rc = check_elems(tail, count, m->elem);
        if (!rc) rc = check_menu(tail, count, len);
        break;
    case WIN_TAIL_SEGMENTS:
        rc = check_elems(tail, count, m->elem);
        if (!rc && !utf8(tail + (size_t)count * m->elem->size, len)) rc = WIN_E_FORMAT;
        if (!rc) rc = check_segments(tail, count, len);
        break;
    case WIN_TAIL_TYPES:
        rc = check_types(tail, len, count);
        break;
    }
    if (!rc && m->extra) rc = m->extra(&out->f, tail);
    out->op = m->op;
    out->msg = m;
    out->wire_fixed = fixed;
    out->tail = tail;
    out->tail_len = (uint32_t)bytes;
    return rc;
}

/* ---- writing ---- */
void win_writer_init(struct win_writer *w, void *buf, size_t cap, enum win_dir dir)
{
    w->buf = buf;
    w->cap = cap < WIN_PACKET_BYTES ? (uint32_t)cap : WIN_PACKET_BYTES;
    w->dir = (uint8_t)dir;
    w->table = &win_table;
    win_writer_reset(w);
}

void win_writer_reset(struct win_writer *w)
{
    w->len = w->records = w->nfds = 0;
    w->closed = 0;
}

/* What the writer writes as 0 itself: pads and unselected fields. */
static void zero_pads(uint8_t *p, const struct win_check *c, unsigned n)
{
    for (; n; n--, c++)
        if (c->kind == WIN_CK_PAD || unselected(p, c)) __builtin_memset(p + c->at, 0, c->width);
}

static void store(uint8_t *p, uint32_t v) { __builtin_memcpy(p, &v, 4); }

int win_put(struct win_writer *w, uint16_t op, const void *fixed,
            const struct win_piece *pieces, unsigned npieces, const int32_t *fds, unsigned nfds)
{
    const struct win_msg *m = win_msg_find(w->table, op);
    if (!m || m->dir != w->dir || nfds != m->fds || m->now > sizeof(union win_fixed)) return WIN_E_FORMAT;
    for (unsigned i = 0; i < nfds; i++)
        if (fds[i] < 0) return WIN_E_FORMAT;
    if (w->closed || (m->place == WIN_AT_FIRST && w->records)) return WIN_E_ORDER;

    size_t bytes = 0;
    for (unsigned i = 0; i < npieces; i++) {
        if (pieces[i].n > WIN_PACKET_BYTES - bytes) return WIN_E_LIMIT;
        bytes += pieces[i].n;
    }
    if (m->tail == WIN_TAIL_NONE && bytes) return WIN_E_FORMAT;
    size_t size = m->now + pad8(bytes);
    if (size > w->cap) return WIN_E_LIMIT;          /* no packet of this writer holds it */
    if (size > w->cap - w->len || w->records == WIN_PACKET_RECORDS || nfds > WIN_PACKET_FDS - w->nfds)
        return WIN_C_FULL;                          /* it fits an empty one: see above */

    /* Write it after what is there, then check it as the other side will. */
    uint8_t *p = w->buf + w->len, *tail = p + m->now;
    union win_fixed f;
    __builtin_memcpy(&f, fixed, m->now);
    f.h = (struct win_head){ op, m->now, (uint32_t)size };
    uint8_t *b = (uint8_t *)&f;
    zero_pads(b, m->checks, m->nchecks);
    size_t at = 0;
    for (unsigned i = 0; i < npieces; i++)
        if (pieces[i].n) {
            __builtin_memcpy(tail + at, pieces[i].p, pieces[i].n);
            at += pieces[i].n;
        }
    __builtin_memset(tail + bytes, 0, pad8(bytes) - bytes);

    uint32_t count = 0;
    switch (m->tail) {
    case WIN_TAIL_TEXT:
        store(b + m->len_at, (uint32_t)bytes);
        break;
    case WIN_TAIL_ARRAY:
        if (bytes % m->elem->size) return WIN_E_FORMAT;
        count = (uint32_t)(bytes / m->elem->size);
        store(b + m->count_at, count);
        break;
    case WIN_TAIL_MENU:
    case WIN_TAIL_SEGMENTS:            /* the caller's count splits the tail */
        count = load(b + m->count_at, 4);
        if (count > m->limit) return WIN_E_LIMIT;
        if ((size_t)count * m->elem->size > bytes) return WIN_E_FORMAT;
        store(b + m->len_at, (uint32_t)(bytes - (size_t)count * m->elem->size));
        break;
    case WIN_TAIL_TYPES:
        for (size_t i = 0; i < bytes; i++) count += !tail[i];
        store(b + m->count_at, count);
        store(b + m->len_at, (uint32_t)bytes);
        break;
    }
    if (m->elem && count <= m->limit)
        for (uint32_t i = 0; i < count; i++)
            zero_pads(tail + (size_t)i * m->elem->size, m->elem->checks, m->elem->nchecks);
    __builtin_memcpy(p, &f, m->now);

    struct win_record rec;
    int rc = check_record(m, p, m->now, (uint32_t)size, &rec);
    if (rc) return rc;
    w->len += (uint32_t)size;
    w->records++;
    for (unsigned i = 0; i < nfds; i++) w->fds[w->nfds++] = fds[i];
    w->closed = m->place == WIN_AT_LAST;
    return WIN_C_OK;
}

/* ---- reading ---- */
void win_reader_init(struct win_reader *r, enum win_dir dir, const void *buf, size_t len,
                     const int32_t *fds, size_t nfds)
{
    __builtin_memset(r, 0, sizeof *r);
    r->buf = buf;
    r->len = len;
    r->fds = fds;
    r->dir = (uint8_t)dir;
    r->table = &win_table;
    if (len > WIN_PACKET_BYTES || nfds > WIN_PACKET_FDS) r->err = WIN_E_LIMIT;
    else if (!len) r->err = WIN_E_FORMAT;
    else r->nfds = (uint32_t)nfds;
}

static int fail(struct win_reader *r, int err)
{
    r->err = err;
    return err;
}

int win_next(struct win_reader *r, struct win_record *out)
{
    for (;;) {
        if (r->err) return r->err;
        r->err_op = 0;
        r->err_id = 0;
        size_t left = r->len - r->at;
        if (!left) return r->used == r->nfds ? WIN_C_END : fail(r, WIN_E_FORMAT);
        struct win_head h;
        if (left < sizeof h) return fail(r, WIN_E_FORMAT);
        const uint8_t *p = r->buf + r->at;
        __builtin_memcpy(&h, p, sizeof h);
        r->err_op = h.op;
        if (r->records == WIN_PACKET_RECORDS) return fail(r, WIN_E_LIMIT);
        if (h.fixed < sizeof h || h.fixed % 8 || h.size % 8 || h.size < h.fixed || h.size > left)
            return fail(r, WIN_E_FORMAT);
        const struct win_msg *m = win_msg_find(r->table, h.op);
        if (!m && r->dir == WIN_DIR_EVENT && h.op >= 0x8000) {
            /* A newer server's event: not ours to read. */
            r->records++;
            r->at += h.size;
            continue;
        }
        if (!m || m->dir != r->dir) return fail(r, WIN_E_FORMAT);
        if (h.size >= 12) r->err_id = load(p + 8, 4);
        if ((m->place == WIN_AT_FIRST && r->records) || (m->place == WIN_AT_LAST && h.size != left))
            return fail(r, WIN_E_ORDER);
        int rc = check_record(m, p, h.fixed, h.size, out);
        if (rc) return fail(r, rc);
        if (m->fds > r->nfds - r->used || (h.size == left && r->used + m->fds != r->nfds))
            return fail(r, WIN_E_FORMAT);
        out->fds = m->fds ? r->fds + r->used : 0;
        out->nfds = m->fds;
        r->used += m->fds;
        r->records++;
        r->at += h.size;
        r->err_op = 0;
        r->err_id = 0;
        return WIN_C_OK;
    }
}

int win_check_packet(struct win_reader *r)
{
    struct win_reader through = *r;
    struct win_record rec;
    int rc;
    while ((rc = win_next(&through, &rec)) == WIN_C_OK) {}
    if (rc == WIN_C_END) return WIN_C_OK;
    *r = through;
    return rc;
}

/* ---- tails ---- */
static int elem_get(const struct win_record *r, const struct win_elem *e, uint32_t i, void *out)
{
    if (r->msg->elem != e || i >= load((const uint8_t *)&r->f + r->msg->count_at, 4)) return 0;
    __builtin_memcpy(out, r->tail + (size_t)i * e->size, e->size);
    return 1;
}

int win_rect_get(const struct win_record *r, uint32_t i, struct win_rect *out)
{
    return elem_get(r, &el_rect, i, out);
}
int win_glass_get(const struct win_record *r, uint32_t i, struct win_glass *out)
{
    return elem_get(r, &el_glass, i, out);
}
int win_area_get(const struct win_record *r, uint32_t i, struct win_area *out)
{
    return elem_get(r, &el_area, i, out);
}
int win_segment_get(const struct win_record *r, uint32_t i, struct win_segment *out)
{
    return elem_get(r, &el_segment, i, out);
}

const char *win_preedit_text(const struct win_record *r, uint32_t *len)
{
    if (r->msg->tail != WIN_TAIL_SEGMENTS) return 0;
    *len = r->f.text_preedit.text_len;
    return (const char *)r->tail + (size_t)r->f.text_preedit.segments * sizeof(struct win_segment);
}

int win_menu_next(const struct win_record *r, struct win_menu_iter *it, struct win_menu_item *item,
                  const char **text, const char **keys)
{
    if (r->msg->tail != WIN_TAIL_MENU || it->i >= r->f.menu.count) return 0;
    __builtin_memcpy(item, r->tail + (size_t)it->i * sizeof *item, sizeof *item);
    size_t strings = (size_t)r->f.menu.count * sizeof *item;
    if (it->text_at > r->f.menu.text_len ||
        (uint32_t)item->text_len + item->keys_len > r->f.menu.text_len - it->text_at)
        return 0;
    *text = (const char *)r->tail + strings + it->text_at;
    *keys = *text + item->text_len;
    it->text_at += (uint32_t)item->text_len + item->keys_len;
    it->i++;
    return 1;
}

int win_type_next(const struct win_record *r, uint32_t *at, const char **type, uint32_t *len)
{
    if (r->msg->tail != WIN_TAIL_TYPES || *at >= r->tail_len) return 0;
    uint32_t end = *at;
    while (end < r->tail_len && r->tail[end]) end++;
    if (end == r->tail_len) return 0;
    *type = (const char *)r->tail + *at;
    *len = end - *at;
    *at = end + 1;
    return 1;
}
