/* c2o-win's encoder and decoder. The samples below are written by hand from
 * win_proto.h, apart from the codec's table, so a wrong table row shows up.
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "win_codec.h"

#define REQ WIN_DIR_REQUEST
#define EVT WIN_DIR_EVENT
#define C   WIN_FX_MAX
#define PMAX 0x7fffffffu
#define SMIN 0x80000000u
#define SMAX 0xffffffffu
#define U32M 0xffffffffu
#define U64M 0xffffffffffffffffull

struct bad { uint8_t at, width, err; uint32_t v; };
struct tail { const void *p; size_t n; };
#define NBAD 32
struct sample {
    uint16_t op;
    uint8_t dir, fds, size;    /* size: the fixed struct's */
    union win_fixed lo, hi;
    struct tail tlo, thi;
    struct bad bad[NBAD];
};

#define WIDTH(t, f) (sizeof(((struct t *)0)->f) >= 4 ? 4 : sizeof(((struct t *)0)->f))
#define BAD(t, f, val)   { offsetof(struct t, f), WIDTH(t, f), WIN_E_FORMAT, (uint32_t)(val) }
#define BADID(t, f, val) { offsetof(struct t, f), WIDTH(t, f), WIN_E_ID, (uint32_t)(val) }
#define PROG_ID(t, f)  BADID(t, f, 0), BADID(t, f, SMIN), BADID(t, f, SMAX)
#define PROG_OPT(t, f) BADID(t, f, SMIN), BADID(t, f, SMAX)
#define SERV_ID(t, f)  BADID(t, f, 0), BADID(t, f, 1), BADID(t, f, PMAX)
#define SERV_OPT(t, f) BADID(t, f, 1), BADID(t, f, PMAX)
#define COORD(t, f)    BAD(t, f, -C - 1), BAD(t, f, C + 1)
#define SIZE(t, f)     BAD(t, f, -1), BAD(t, f, C + 1)

/* ---- tails ---- */
static char title[WIN_MAX_TITLE + 8], name[WIN_MAX_NAME + 8], text[WIN_MAX_TEXT + 8];
static struct win_rect rects_max[WIN_MAX_RECTS + 1];
static struct win_glass glass_max[WIN_MAX_GLASS + 1];
static struct win_area areas_max[WIN_MAX_AREAS + 1];
static uint8_t menu_max[WIN_MAX_MENU * sizeof(struct win_menu_item) + WIN_MAX_MENU * 2];
static uint8_t preedit_max[WIN_MAX_SEGMENTS * sizeof(struct win_segment) + WIN_MAX_TEXT];
static char types_max[WIN_MAX_TYPES + 8];

static const struct win_rect rects_lo[1] = { { -C, -C, 1, 1 } };
static const char types_lo[] = "a";

#define T(p, n) { (p), (n) }
#define NONE { 0, 0 }
#define TOKEN_SAMPLE(op, dir) \
  { op, dir, 0, 16, { .token = { .token = 0 } }, { .token = { .token = U64M } }, NONE, NONE, { { 0 } } }
/* The messages that only name an object. */
#define OWN_ID_SAMPLE(op, dir) \
  { op, dir, 0, 16, { .id = { .id = 1 } }, { .id = { .id = PMAX } }, NONE, NONE, \
    { PROG_ID(win_id, id), BAD(win_id, pad, 1) } }

static struct sample samples[] = {
  /* ---- requests ---- */
  { WIN_HELLO, REQ, 0, 32,
    { .hello = { .magic = WIN_MAGIC, .version_min = 1, .version_max = 1 } },
    { .hello = { .magic = WIN_MAGIC, .version_min = 0xffff, .version_max = 0xffff, .app_len = WIN_MAX_NAME,
                 .activation = U64M } },
    NONE, T(name, WIN_MAX_NAME),
    { BAD(win_hello, magic, 0), BAD(win_hello, magic, WIN_MAGIC + 1), BAD(win_hello, version_min, 0),
      BAD(win_hello, version_max, 0) } },
  TOKEN_SAMPLE(WIN_SYNC, REQ),
  TOKEN_SAMPLE(WIN_PONG, REQ),
  { WIN_POOL_CREATE, REQ, 1, 24,
    { .pool_create = { .id = 1, .bytes = 1 } }, { .pool_create = { .id = PMAX, .bytes = U64M } }, NONE, NONE,
    { PROG_ID(win_pool_create, id), BAD(win_pool_create, pad, 1) } },
  OWN_ID_SAMPLE(WIN_POOL_DESTROY, REQ),
  { WIN_BUFFER_CREATE, REQ, 0, 40,
    { .buffer_create = { .id = 1, .pool = 1, .w = 1, .h_px = 1, .stride = 4, .format = WIN_XRGB8888 } },
    { .buffer_create = { .id = PMAX, .pool = PMAX, .offset = U64M - 63, .w = WIN_MAX_DIM, .h_px = WIN_MAX_DIM,
                         .stride = U32M - 3, .format = WIN_A8 } }, NONE, NONE,
    { PROG_ID(win_buffer_create, id), PROG_ID(win_buffer_create, pool), BAD(win_buffer_create, offset, 32),
      BAD(win_buffer_create, offset, 1), BAD(win_buffer_create, w, 0), BAD(win_buffer_create, w, WIN_MAX_DIM + 1),
      BAD(win_buffer_create, h_px, 0), BAD(win_buffer_create, h_px, WIN_MAX_DIM + 1),
      BAD(win_buffer_create, stride, 6), BAD(win_buffer_create, stride, WIN_MAX_DIM - 4),
      BAD(win_buffer_create, format, 0),
      BAD(win_buffer_create, format, WIN_FORMAT_COUNT) } },
  OWN_ID_SAMPLE(WIN_BUFFER_DESTROY, REQ),
  { WIN_SURFACE_CREATE, REQ, 0, 24,
    { .surface_create = { .id = 1, .role = WIN_ROLE_WINDOW } },
    { .surface_create = { .id = PMAX, .role = WIN_ROLE_SUB, .parent = PMAX - 1 } }, NONE, NONE,
    { PROG_ID(win_surface_create, id), BAD(win_surface_create, role, 0),
      BAD(win_surface_create, role, WIN_ROLE_COUNT), BADID(win_surface_create, parent, SMIN),
      BADID(win_surface_create, parent, 0), BAD(win_surface_create, parent, PMAX), BAD(win_surface_create, pad, 1) } },
  OWN_ID_SAMPLE(WIN_SURFACE_DESTROY, REQ),
  { WIN_ATTACH, REQ, 0, 48,
    { .attach = { .surface = 1 } },
    { .attach = { .surface = PMAX, .buffer = PMAX, .scale = WIN_SCALE_MAX, .src = { C, C, C, C },
                  .dst_w = C, .dst_h = C } },
    NONE, NONE,
    { PROG_ID(win_attach, surface), PROG_OPT(win_attach, buffer), BAD(win_attach, scale, 0), BAD(win_attach, buffer, 0),
      BAD(win_attach, scale, WIN_SCALE_MIN - 1), BAD(win_attach, scale, WIN_SCALE_MAX + 1),
      BAD(win_attach, pad, 1),
      SIZE(win_attach, src.x), SIZE(win_attach, src.y), SIZE(win_attach, src.w), SIZE(win_attach, src.h),
      BAD(win_attach, src.w, 0), BAD(win_attach, src.h, 0), SIZE(win_attach, dst_w), SIZE(win_attach, dst_h),
      BAD(win_attach, dst_w, 0), BAD(win_attach, dst_h, 0) } },
  { WIN_DAMAGE, REQ, 0, 24,
    { .rects = { .surface = 1, .all = 1 } },
    { .rects = { .surface = PMAX, .count = WIN_MAX_RECTS } }, NONE, T(rects_max, WIN_MAX_RECTS * 16),
    { PROG_ID(win_rects, surface), BAD(win_rects, all, 2), BAD(win_rects, all, 1), BAD(win_rects, pad, 1) } },
  { WIN_OPAQUE, REQ, 0, 24,
    { .rects = { .surface = 1 } }, { .rects = { .surface = PMAX, .count = WIN_MAX_RECTS } },
    NONE, T(rects_max, WIN_MAX_RECTS * 16),
    { PROG_ID(win_rects, surface), BAD(win_rects, all, 2), BAD(win_rects, pad, 1) } },
  { WIN_INPUT_AREA, REQ, 0, 24,
    { .rects = { .surface = 1, .count = 1 } }, { .rects = { .surface = PMAX, .all = 1 } },
    T(rects_lo, 16), NONE,
    { PROG_ID(win_rects, surface), BAD(win_rects, all, 2), BAD(win_rects, pad, 1) } },
  { WIN_GLASS, REQ, 0, 24,
    { .glass_set = { .surface = 1 } },
    { .glass_set = { .surface = PMAX, .count = WIN_MAX_GLASS, .mask = PMAX } },
    NONE, T(glass_max, WIN_MAX_GLASS * 32),
    { PROG_ID(win_glass_set, surface), PROG_OPT(win_glass_set, mask), BAD(win_glass_set, pad, 1) } },
  { WIN_SUB_PLACE, REQ, 0, 32,
    { .sub_place = { .surface = 1, .above = 1, .x = -C, .y = -C } },
    { .sub_place = { .surface = PMAX, .above = PMAX, .below = 1, .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_sub_place, surface), PROG_ID(win_sub_place, above), BAD(win_sub_place, below, 2),
      BAD(win_sub_place, pad, 1), COORD(win_sub_place, x), COORD(win_sub_place, y) } },
  { WIN_COMMIT, REQ, 0, 16,
    { .commit = { .surface = 1 } }, { .commit = { .surface = PMAX, .configure = U32M } }, NONE, NONE,
    { PROG_ID(win_commit, surface) } },
  { WIN_FRAME, REQ, 0, 24,
    { .frame = { .surface = 1 } },
    { .frame = { .surface = PMAX, .want = WIN_WANT_DRAW | WIN_WANT_SHOWN, .token = U64M } }, NONE, NONE,
    { PROG_ID(win_frame, surface), BAD(win_frame, want, 4), BAD(win_frame, want, SMIN) } },
  { WIN_WINDOW_SET, REQ, 0, 48,
    { .window_set = { .surface = 1 } },
    { .window_set = { .surface = PMAX, .what = WIN_SET_ALL, .min_w = C, .min_h = C, .max_w = C, .max_h = C,
                      .level = WIN_LEVEL_FLOATING, .opacity = 65535, .flags = WIN_F_ALL, .frame = WIN_FRAME_NONE } },
    NONE, NONE,
    { PROG_ID(win_window_set, surface), BAD(win_window_set, what, 64), SIZE(win_window_set, min_w),
      SIZE(win_window_set, min_h), SIZE(win_window_set, max_w), SIZE(win_window_set, max_h),
      BAD(win_window_set, level, 0), BAD(win_window_set, level, WIN_LEVEL_COUNT),
      BAD(win_window_set, opacity, 65536), BAD(win_window_set, flags, 1024), BAD(win_window_set, frame, 0),
      BAD(win_window_set, frame, WIN_FRAME_COUNT) } },
  { WIN_WINDOW_TITLE, REQ, 0, 16,
    { .text = { .surface = 1 } }, { .text = { .surface = PMAX, .text_len = WIN_MAX_TITLE } },
    NONE, T(title, WIN_MAX_TITLE), { PROG_ID(win_text, surface) } },
  { WIN_WINDOW_STATE, REQ, 0, 24,
    { .window_state = { .surface = 1 } },
    { .window_state = { .surface = PMAX, .set = WIN_ST_ASK, .output = SMAX } }, NONE, NONE,
    { PROG_ID(win_window_state, surface), BAD(win_window_state, set, 8), BAD(win_window_state, clear, 8),
      BAD(win_window_state, clear, 1), SERV_OPT(win_window_state, output) } },
  { WIN_WINDOW_PLACE, REQ, 0, 32,
    { .window_place = { .surface = 1 } },
    { .window_place = { .surface = PMAX, .what = WIN_PLACE_ALL, .r = { -C, C, C, 0 } } }, NONE, NONE,
    { PROG_ID(win_window_place, surface), BAD(win_window_place, what, 8), COORD(win_window_place, r.x),
      COORD(win_window_place, r.y), SIZE(win_window_place, r.w), SIZE(win_window_place, r.h) } },
  { WIN_WINDOW_ORDER, REQ, 0, 24,
    { .window_order = { .surface = 1 } },
    { .window_order = { .surface = PMAX, .other = PMAX, .below = 1 } }, NONE, NONE,
    { PROG_ID(win_window_order, surface), PROG_OPT(win_window_order, other), BAD(win_window_order, below, 2),
      BAD(win_window_order, pad, 1) } },
  { WIN_WINDOW_AREAS, REQ, 0, 16,
    { .areas = { .surface = 1 } }, { .areas = { .surface = PMAX, .count = WIN_MAX_AREAS } },
    NONE, T(areas_max, WIN_MAX_AREAS * 24), { PROG_ID(win_areas, surface) } },
  { WIN_WINDOW_DRAG, REQ, 0, 24,
    { .window_drag = { .surface = 1 } },
    { .window_drag = { .surface = PMAX, .serial = U32M, .edges = WIN_EDGE_RIGHT | WIN_EDGE_BOTTOM } }, NONE, NONE,
    { PROG_ID(win_window_drag, surface), BAD(win_window_drag, edges, 16), BAD(win_window_drag, edges, 3),
      BAD(win_window_drag, edges, 12), BAD(win_window_drag, edges, 7), BAD(win_window_drag, pad, 1) } },
  { WIN_WINDOW_ACTIVATE, REQ, 0, 24,
    { .serial_req = { .id = 1 } }, { .serial_req = { .id = PMAX, .serial = U32M } }, NONE, NONE,
    { PROG_ID(win_serial_req, id), BAD(win_serial_req, on, 1), BAD(win_serial_req, pad, 1) } },
  { WIN_WINDOW_OWNER, REQ, 0, 24,
    { .window_owner = { .surface = 1 } },
    { .window_owner = { .surface = PMAX, .owner = PMAX - 1, .flags = WIN_OWNER_FLAGS } }, NONE, NONE,
    { PROG_ID(win_window_owner, surface), PROG_OPT(win_window_owner, owner), BAD(win_window_owner, flags, 4),
      BAD(win_window_owner, pad, 1), BAD(win_window_owner, owner, PMAX) } },
  { WIN_WINDOW_ICON, REQ, 0, 16,
    { .window_icon = { .surface = 1 } }, { .window_icon = { .surface = PMAX, .buffer = PMAX } }, NONE, NONE,
    { PROG_ID(win_window_icon, surface), PROG_OPT(win_window_icon, buffer) } },
  OWN_ID_SAMPLE(WIN_WINDOW_ATTENTION, REQ),
  { WIN_POPUP_PLACE, REQ, 0, 64,
    { .popup_place = { .surface = 1, .anchor = { -C, -C, 0, 0 }, .side = WIN_SIDE_BELOW, .align = WIN_ALIGN_START,
                       .off_x = -C, .off_y = -C } },
    { .popup_place = { .surface = PMAX, .serial = U32M, .anchor = { C, C, C, C }, .w = C, .h_fx = C,
                       .side = WIN_SIDE_LEFT, .flags = WIN_POPUP_FLAGS, .align = WIN_ALIGN_END, .off_x = C,
                       .off_y = C } }, NONE, NONE,
    { PROG_ID(win_popup_place, surface), COORD(win_popup_place, anchor.x), COORD(win_popup_place, anchor.y),
      SIZE(win_popup_place, anchor.w), SIZE(win_popup_place, anchor.h), SIZE(win_popup_place, w),
      SIZE(win_popup_place, h_fx), BAD(win_popup_place, side, 0), BAD(win_popup_place, side, WIN_SIDE_COUNT),
      BAD(win_popup_place, flags, 16), BAD(win_popup_place, align, 0), BAD(win_popup_place, align, WIN_ALIGN_COUNT),
      BAD(win_popup_place, pad, 1), COORD(win_popup_place, off_x), COORD(win_popup_place, off_y) } },
  { WIN_MENU, REQ, 0, 24,
    { .menu = { .surface = 0 } },
    { .menu = { .surface = PMAX, .count = WIN_MAX_MENU, .text_len = WIN_MAX_MENU * 2 } },
    NONE, T(menu_max, sizeof menu_max), { PROG_OPT(win_menu, surface), BAD(win_menu, pad, 1) } },
  { WIN_CURSOR, REQ, 0, 16,
    { .cursor = { .surface = 1, .shape = WIN_CUR_NONE } }, { .cursor = { .surface = PMAX, .shape = WIN_CUR_HELP } },
    NONE, NONE,
    { PROG_ID(win_cursor, surface), BAD(win_cursor, shape, 0), BAD(win_cursor, shape, WIN_CUR_COUNT) } },
  { WIN_CURSOR_IMAGE, REQ, 0, 32,
    { .cursor_image = { .surface = 1 } },
    { .cursor_image = { .surface = PMAX, .buffer = PMAX, .scale = WIN_SCALE_MAX, .hot_x = C, .hot_y = C } },
    NONE, NONE,
    { PROG_ID(win_cursor_image, surface), PROG_OPT(win_cursor_image, buffer), BAD(win_cursor_image, scale, 0),
      BAD(win_cursor_image, scale, WIN_SCALE_MIN - 1), BAD(win_cursor_image, scale, WIN_SCALE_MAX + 1),
      BAD(win_cursor_image, buffer, 0),
      BAD(win_cursor_image, pad, 1), COORD(win_cursor_image, hot_x), COORD(win_cursor_image, hot_y) } },
  { WIN_POINTER_CAPTURE, REQ, 0, 24,
    { .serial_req = { .id = 1 } }, { .serial_req = { .id = PMAX, .serial = U32M, .on = 1 } }, NONE, NONE,
    { PROG_ID(win_serial_req, id), BAD(win_serial_req, on, 2), BAD(win_serial_req, pad, 1) } },
  { WIN_POINTER_LOCK, REQ, 0, 32,
    { .pointer_lock = { .surface = 1, .mode = WIN_LOCK_OFF } },
    { .pointer_lock = { .surface = PMAX, .mode = WIN_LOCK_CONFINE, .r = { -C, C, C, C } } }, NONE, NONE,
    { PROG_ID(win_pointer_lock, surface), BAD(win_pointer_lock, mode, WIN_LOCK_COUNT),
      COORD(win_pointer_lock, r.x), COORD(win_pointer_lock, r.y), SIZE(win_pointer_lock, r.w),
      SIZE(win_pointer_lock, r.h), BAD(win_pointer_lock, r.w, 0), BAD(win_pointer_lock, r.h, 0) } },
  { WIN_POINTER_WARP, REQ, 0, 24,
    { .pointer_warp = { .surface = 1, .x = -C, .y = -C } },
    { .pointer_warp = { .surface = PMAX, .serial = U32M, .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_pointer_warp, surface), COORD(win_pointer_warp, x), COORD(win_pointer_warp, y) } },
  { WIN_TEXT_STATE, REQ, 0, 56,
    { .text_state = { .surface = 1, .purpose = WIN_TEXT_OFF, .caret = { -C, -C, 0, 0 } } },
    { .text_state = { .surface = PMAX, .purpose = WIN_TEXT_TERMINAL, .caret = { C, C, C, C },
                      .sel_start = WIN_MAX_TEXT, .sel_end = WIN_MAX_TEXT, .text_len = WIN_MAX_TEXT,
                      .revision = U32M, .flags = WIN_TEXT_RESET } }, NONE, T(text, WIN_MAX_TEXT),
    { PROG_ID(win_text_state, surface), BAD(win_text_state, purpose, WIN_TEXT_COUNT),
      BAD(win_text_state, purpose, WIN_TEXT_PASSWORD), COORD(win_text_state, caret.x),
      COORD(win_text_state, caret.y), SIZE(win_text_state, caret.w), SIZE(win_text_state, caret.h),
      BAD(win_text_state, sel_start, WIN_MAX_TEXT + 1), BAD(win_text_state, sel_end, WIN_MAX_TEXT + 1),
      BAD(win_text_state, sel_end, 0),
      BAD(win_text_state, flags, 2), BAD(win_text_state, pad, 1) } },
  { WIN_OFFER_CREATE, REQ, 0, 32,
    { .offer_create = { .id = 1 } },
    { .offer_create = { .id = PMAX, .count = WIN_MAX_OFFER_TYPES, .types_len = WIN_MAX_TYPES, .actions = WIN_ACTS,
                        .kind = WIN_OFFER_DRAG } },
    NONE, T(types_max, WIN_MAX_TYPES),
    { PROG_ID(win_offer_create, id), BAD(win_offer_create, actions, 8),
      BAD(win_offer_create, kind, WIN_OFFER_KINDS), BAD(win_offer_create, pad, 1) } },
  OWN_ID_SAMPLE(WIN_OFFER_DESTROY, REQ),
  { WIN_CLIPBOARD_SET, REQ, 0, 24,
    { .serial_req = { .id = 0 } }, { .serial_req = { .id = PMAX, .serial = U32M } }, NONE, NONE,
    { PROG_OPT(win_serial_req, id), BAD(win_serial_req, on, 1), BAD(win_serial_req, pad, 1) } },
  { WIN_DRAG_BEGIN, REQ, 0, 32,
    { .drag_begin = { .surface = 1, .hot_x = -C, .hot_y = -C } },
    { .drag_begin = { .surface = PMAX, .serial = U32M, .offer = PMAX, .icon = PMAX, .hot_x = C, .hot_y = C } },
    NONE, NONE,
    { PROG_ID(win_drag_begin, surface), PROG_OPT(win_drag_begin, offer), PROG_OPT(win_drag_begin, icon),
      COORD(win_drag_begin, hot_x), COORD(win_drag_begin, hot_y) } },
  { WIN_OFFER_READ, REQ, 1, 24,
    { .offer_io = { .id = SMIN, .transfer = 1 } },
    { .offer_io = { .id = SMAX, .type = U32M, .transfer = U32M } }, NONE, NONE,
    { SERV_ID(win_offer_io, id), BAD(win_offer_io, transfer, 0), BAD(win_offer_io, pad, 1) } },
  { WIN_OFFER_SENT, REQ, 0, 24,
    { .offer_done = { .id = 1, .transfer = 1 } },
    { .offer_done = { .id = PMAX, .type = U32M, .ok = 1, .transfer = U32M } }, NONE, NONE,
    { PROG_ID(win_offer_done, id), BAD(win_offer_done, ok, 2), BAD(win_offer_done, transfer, 0) } },
  { WIN_DROP_STATUS, REQ, 0, 24,
    { .drop_status = { .offer = SMIN } },
    { .drop_status = { .offer = SMAX, .action = WIN_ACT_LINK, .serial = U32M } }, NONE, NONE,
    { SERV_ID(win_drop_status, offer), BAD(win_drop_status, action, 3), BAD(win_drop_status, action, 5),
      BAD(win_drop_status, action, 8), BAD(win_drop_status, final, 1), BAD(win_drop_status, final, 2) } },
  { WIN_DROP_DONE, REQ, 0, 24,
    { .drop_status = { .offer = SMIN } },
    { .drop_status = { .offer = SMAX, .action = WIN_ACT_MOVE, .serial = U32M } }, NONE, NONE,
    { SERV_ID(win_drop_status, offer), BAD(win_drop_status, action, 6), BAD(win_drop_status, action, 8),
      BAD(win_drop_status, final, 1), BAD(win_drop_status, final, 2) } },

  /* ---- events ---- */
  { WIN_WELCOME, EVT, 1, 40,
    { .welcome = { .version = 1, .state_bytes = sizeof(struct win_state) } },
    { .welcome = { .version = 0xffff, .state_bytes = U32M, .max_surfaces = U32M, .max_buffers = U32M,
                   .max_pools = U32M, .max_offers = U32M, .max_pool_bytes = U64M } }, NONE, NONE,
    { BAD(win_welcome, version, 0), BAD(win_welcome, pad, 1),
      BAD(win_welcome, state_bytes, sizeof(struct win_state) - 1) } },
  { WIN_FATAL, EVT, 0, 24,
    { .fatal = { .code = WIN_E_FORMAT } },
    { .fatal = { .code = WIN_E_VERSION, .op = U32M, .id = U32M, .text_len = WIN_MAX_TEXT } },
    NONE, T(text, WIN_MAX_TEXT), { BAD(win_fatal, code, 0), BAD(win_fatal, code, WIN_E_COUNT) } },
  TOKEN_SAMPLE(WIN_DONE, EVT),
  TOKEN_SAMPLE(WIN_PING, EVT),
  { WIN_OUTPUT, EVT, 0, 72,
    { .output = { .id = SMIN, .flags = WIN_OUT_GONE } },
    { .output = { .id = SMAX, .flags = WIN_OUT_PRIMARY, .place = { -C, C, C, C }, .work = { C, -C, C, C },
                  .scale = WIN_SCALE_MAX, .refresh_mhz = U32M, .px_w = U32M, .px_h = U32M,
                  .name_len = WIN_MAX_NAME } },
    NONE, T(name, WIN_MAX_NAME),
    { SERV_ID(win_output, id), BAD(win_output, flags, 4), BAD(win_output, flags, WIN_OUT_GONE),
      BAD(win_output, flags, 3), BAD(win_output, scale, 0), BAD(win_output, scale, 129), BAD(win_output, scale, 32),
      BAD(win_output, scale, 64), BAD(win_output, scale, WIN_SCALE_MAX + 64),
      COORD(win_output, place.x), COORD(win_output, place.y), SIZE(win_output, place.w), SIZE(win_output, place.h),
      COORD(win_output, work.x), COORD(win_output, work.y), SIZE(win_output, work.w), SIZE(win_output, work.h),
      BAD(win_output, pad, 1) } },
  { WIN_SETTINGS, EVT, 0, 64,
    { .settings = { .text_scale = WIN_SCALE_MIN, .pointer_scale = WIN_SCALE_MIN } },
    { .settings = { .flags = WIN_PREF_FLAGS, .text_scale = WIN_SCALE_MAX, .repeat_delay_ms = U32M, .repeat_ms = U32M,
                    .double_ms = U32M, .pointer_scale = WIN_SCALE_MAX, .full = { C, C, C, C },
                    .merged = { C, C, C, C } } },
    NONE, NONE,
    { BAD(win_settings, flags, 16), BAD(win_settings, text_scale, 0), BAD(win_settings, pointer_scale, 0),
      BAD(win_settings, text_scale, WIN_SCALE_MIN - 1), BAD(win_settings, text_scale, WIN_SCALE_MAX + 1),
      BAD(win_settings, pointer_scale, WIN_SCALE_MIN - 1), BAD(win_settings, pointer_scale, WIN_SCALE_MAX + 1),
      SIZE(win_settings, full[0]), SIZE(win_settings, full[1]), SIZE(win_settings, full[2]),
      SIZE(win_settings, full[3]), SIZE(win_settings, merged[0]), SIZE(win_settings, merged[1]),
      SIZE(win_settings, merged[2]), SIZE(win_settings, merged[3]) } },
  OWN_ID_SAMPLE(WIN_BUFFER_RELEASE, EVT),
  { WIN_FRAME_DRAW, EVT, 0, 40,
    { .frame_event = { .surface = 1 } },
    { .frame_event = { .surface = PMAX, .token = U64M, .time = U64M, .next = U64M } }, NONE, NONE,
    { PROG_ID(win_frame_event, surface), BAD(win_frame_event, flags, 1), BAD(win_frame_event, flags, 2) } },
  { WIN_FRAME_SHOWN, EVT, 0, 40,
    { .frame_event = { .surface = 1 } },
    { .frame_event = { .surface = PMAX, .flags = WIN_SHOWN_FLAGS, .token = U64M, .time = U64M, .next = U64M } },
    NONE, NONE, { PROG_ID(win_frame_event, surface), BAD(win_frame_event, flags, 4) } },
  { WIN_CONFIGURE, EVT, 0, 64,
    { .configure = { .surface = 1, .serial = 1, .r = { -C, -C, 0, 0 }, .scale = WIN_SCALE_MIN } },
    { .configure = { .surface = PMAX, .serial = U32M, .r = { C, C, C, C }, .states = WIN_ST_ALL,
                     .scale = WIN_SCALE_MAX, .output = SMAX, .left = C, .top = C, .right = C, .bottom = C } },
    NONE, NONE,
    { PROG_ID(win_configure, surface), BAD(win_configure, serial, 0), COORD(win_configure, r.x),
      COORD(win_configure, r.y), SIZE(win_configure, r.w), SIZE(win_configure, r.h),
      BAD(win_configure, states, 1024), BAD(win_configure, scale, 0), BAD(win_configure, scale, 129),
      BAD(win_configure, scale, 64), BAD(win_configure, scale, WIN_SCALE_MAX + 64),
      SERV_OPT(win_configure, output), BAD(win_configure, pad, 1), SIZE(win_configure, left),
      SIZE(win_configure, top), SIZE(win_configure, right), SIZE(win_configure, bottom) } },
  OWN_ID_SAMPLE(WIN_CLOSE, EVT),
  OWN_ID_SAMPLE(WIN_POPUP_DONE, EVT),
  { WIN_MENU_CHOSEN, EVT, 0, 24,
    { .menu_event = { .surface = 0, .item = 1 } },
    { .menu_event = { .surface = PMAX, .item = U32M, .serial = U32M } }, NONE, NONE,
    { PROG_OPT(win_menu_event, surface), BADID(win_menu_event, item, 0), BAD(win_menu_event, pad, 1) } },
  { WIN_MENU_OPENING, EVT, 0, 24,
    { .menu_event = { .surface = 0, .item = 1 } },
    { .menu_event = { .surface = PMAX, .item = U32M, .serial = U32M } }, NONE, NONE,
    { PROG_OPT(win_menu_event, surface), BADID(win_menu_event, item, 0), BAD(win_menu_event, pad, 1) } },
  { WIN_FOCUS, EVT, 0, 24,
    { .focus = { .surface = 1 } }, { .focus = { .surface = PMAX, .serial = U32M, .in = 1, .mods = WIN_MODS } },
    NONE, NONE, { PROG_ID(win_focus, surface), BAD(win_focus, in, 2), BAD(win_focus, mods, 64) } },
  { WIN_POINTER, EVT, 0, 40,
    { .pointer = { .surface = 1, .what = WIN_PTR_ENTER, .x = -C, .y = -C } },
    { .pointer = { .surface = PMAX, .serial = U32M, .time = U64M, .what = WIN_PTR_LEAVE, .buttons = U32M - 1,
                   .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_pointer, surface), BAD(win_pointer, what, 0), BAD(win_pointer, what, WIN_PTR_COUNT),
      BAD(win_pointer, buttons, 1), COORD(win_pointer, x), COORD(win_pointer, y) } },
  { WIN_BUTTON, EVT, 0, 48,
    { .button = { .surface = 1, .button = WIN_BTN_LEFT, .clicks = 1, .x = -C, .y = -C } },
    { .button = { .surface = PMAX, .serial = U32M, .time = U64M, .button = WIN_BTN_COUNT - 1, .down = 1,
                  .clicks = U32M, .mods = WIN_MODS, .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_button, surface), BAD(win_button, button, 0), BAD(win_button, button, WIN_BTN_COUNT),
      BAD(win_button, down, 2), BAD(win_button, clicks, 0), BAD(win_button, mods, 64), COORD(win_button, x),
      COORD(win_button, y) } },
  { WIN_SCROLL, EVT, 0, 56,
    { .scroll = { .surface = 1, .phase = WIN_SCROLL_WHEEL, .dx = -C, .dy = -C, .steps_x = INT32_MIN,
                  .steps_y = INT32_MIN } },
    { .scroll = { .surface = PMAX, .serial = U32M, .time = U64M, .phase = WIN_SCROLL_END, .mods = WIN_MODS,
                  .dx = C, .dy = C, .steps_x = INT32_MAX, .steps_y = INT32_MAX, .inverted = 1 } }, NONE, NONE,
    { PROG_ID(win_scroll, surface), BAD(win_scroll, phase, 0), BAD(win_scroll, phase, WIN_SCROLL_COUNT),
      BAD(win_scroll, mods, 64), COORD(win_scroll, dx), COORD(win_scroll, dy), BAD(win_scroll, inverted, 2),
      BAD(win_scroll, pad, 1) } },
  { WIN_RELATIVE, EVT, 0, 40,
    { .relative = { .surface = 1, .dx = -C, .dy = -C, .raw_dx = -C, .raw_dy = -C } },
    { .relative = { .surface = PMAX, .time = U64M, .dx = C, .dy = C, .raw_dx = C, .raw_dy = C } }, NONE, NONE,
    { PROG_ID(win_relative, surface), BAD(win_relative, pad, 1), COORD(win_relative, dx),
      COORD(win_relative, dy), COORD(win_relative, raw_dx), COORD(win_relative, raw_dy) } },
  { WIN_KEY, EVT, 0, 56,
    { .key = { .surface = 1 } },
    { .key = { .surface = PMAX, .serial = U32M, .time = U64M, .code = WIN_KEY_CODES - 1, .state = WIN_KEY_REPEAT,
               .mods = WIN_MODS, .text_len = WIN_MAX_TEXT, .sym = 0x10ffff, .sym_shift = 0x10ffff,
               .sym_latin = 0x10ffff } }, NONE, T(text, WIN_MAX_TEXT),
    { PROG_ID(win_key, surface), BAD(win_key, code, WIN_KEY_CODES), BAD(win_key, state, WIN_KEY_COUNT),
      BAD(win_key, mods, 64), BAD(win_key, sym, 0x110000), BAD(win_key, sym, 0xd800), BAD(win_key, sym, 0xdfff),
      BAD(win_key, sym_shift, 0x110000), BAD(win_key, sym_shift, 0xd800), BAD(win_key, sym_latin, 0x110000),
      BAD(win_key, sym_latin, 0xdfff), BAD(win_key, pad, 1) } },
  { WIN_MODIFIERS, EVT, 0, 24,
    { .modifiers = { .surface = 1 } }, { .modifiers = { .surface = PMAX, .serial = U32M, .mods = WIN_MODS } },
    NONE, NONE, { PROG_ID(win_modifiers, surface), BAD(win_modifiers, mods, 64), BAD(win_modifiers, pad, 1) } },
  OWN_ID_SAMPLE(WIN_CAPTURE_LOST, EVT),
  { WIN_LOCK_STATE, EVT, 0, 16,
    { .lock_state = { .surface = 1 } }, { .lock_state = { .surface = PMAX, .mode = WIN_LOCK_CONFINE } },
    NONE, NONE, { PROG_ID(win_lock_state, surface), BAD(win_lock_state, mode, WIN_LOCK_COUNT) } },
  { WIN_TEXT_PREEDIT, EVT, 0, 40,
    { .text_preedit = { .surface = 1, .sel_start = -1, .sel_end = -1 } },
    { .text_preedit = { .surface = PMAX, .revision = U32M, .sel_start = WIN_MAX_TEXT, .sel_end = WIN_MAX_TEXT,
                        .del_before = U32M, .del_after = U32M, .segments = WIN_MAX_SEGMENTS,
                        .text_len = WIN_MAX_TEXT } },
    NONE, T(preedit_max, sizeof preedit_max),
    { PROG_ID(win_text_preedit, surface), BAD(win_text_preedit, sel_start, -2),
      BAD(win_text_preedit, sel_start, -1), BAD(win_text_preedit, sel_start, WIN_MAX_TEXT + 1),
      BAD(win_text_preedit, sel_end, -2), BAD(win_text_preedit, sel_end, -1),
      BAD(win_text_preedit, sel_end, WIN_MAX_TEXT + 1), BAD(win_text_preedit, sel_end, 0) } },
  { WIN_TEXT_COMMIT, EVT, 0, 32,
    { .text_commit = { .surface = 1 } },
    { .text_commit = { .surface = PMAX, .revision = U32M, .del_before = U32M, .del_after = U32M,
                       .text_len = WIN_MAX_TEXT } }, NONE, T(text, WIN_MAX_TEXT),
    { PROG_ID(win_text_commit, surface), BAD(win_text_commit, pad, 1) } },
  { WIN_OFFER, EVT, 0, 32,
    { .offer_create = { .id = SMIN, .count = 1, .types_len = 2, .kind = WIN_OFFER_CLIPBOARD } },
    { .offer_create = { .id = SMAX, .actions = WIN_ACTS, .kind = WIN_OFFER_DRAG } },
    T(types_lo, 2), NONE,
    { SERV_ID(win_offer_create, id), BAD(win_offer_create, actions, 8), BAD(win_offer_create, kind, 0),
      BAD(win_offer_create, kind, WIN_OFFER_KINDS), BAD(win_offer_create, pad, 1) } },
  { WIN_OFFER_GONE, EVT, 0, 16, { .id = { .id = SMIN } }, { .id = { .id = SMAX } }, NONE, NONE,
    { SERV_ID(win_id, id), BAD(win_id, pad, 1) } },
  { WIN_OFFER_SEND, EVT, 1, 24,
    { .offer_io = { .id = 1, .transfer = 1 } },
    { .offer_io = { .id = PMAX, .type = U32M, .transfer = U32M } }, NONE, NONE,
    { PROG_ID(win_offer_io, id), BAD(win_offer_io, transfer, 0), BAD(win_offer_io, pad, 1) } },
  { WIN_OFFER_READY, EVT, 0, 24,
    { .offer_done = { .id = SMIN, .transfer = 1 } },
    { .offer_done = { .id = SMAX, .type = U32M, .ok = 1, .transfer = U32M } }, NONE, NONE,
    { SERV_ID(win_offer_done, id), BAD(win_offer_done, ok, 2), BAD(win_offer_done, transfer, 0) } },
  OWN_ID_SAMPLE(WIN_OFFER_CANCELLED, EVT),
  { WIN_DROP_OVER, EVT, 0, 40,
    { .drop_over = { .surface = 1, .offer = SMIN, .x = -C, .y = -C } },
    { .drop_over = { .surface = PMAX, .serial = U32M, .offer = SMAX, .actions = WIN_ACTS, .mods = WIN_MODS,
                     .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_drop_over, surface), SERV_ID(win_drop_over, offer), BAD(win_drop_over, actions, 8),
      BAD(win_drop_over, mods, 64), BAD(win_drop_over, pad, 1), COORD(win_drop_over, x),
      COORD(win_drop_over, y) } },
  OWN_ID_SAMPLE(WIN_DROP_LEAVE, EVT),
  { WIN_DROP, EVT, 0, 40,
    { .drop_over = { .surface = 1, .offer = SMIN, .x = -C, .y = -C } },
    { .drop_over = { .surface = PMAX, .serial = U32M, .offer = SMAX, .actions = WIN_ACTS, .mods = WIN_MODS,
                     .x = C, .y = C } }, NONE, NONE,
    { PROG_ID(win_drop_over, surface), SERV_ID(win_drop_over, offer), BAD(win_drop_over, actions, 8),
      BAD(win_drop_over, mods, 64), BAD(win_drop_over, pad, 1), COORD(win_drop_over, x),
      COORD(win_drop_over, y) } },
  { WIN_DROP_RESULT, EVT, 0, 24,
    { .drop_status = { .offer = 1 } },
    { .drop_status = { .offer = PMAX, .action = WIN_ACT_COPY, .final = 1 } }, NONE, NONE,
    { PROG_ID(win_drop_status, offer), BAD(win_drop_status, action, 3), BAD(win_drop_status, action, 8),
      BAD(win_drop_status, final, 2), BAD(win_drop_status, serial, 1) } },
};
#define NSAMPLES (sizeof samples / sizeof samples[0])

static void make_tails(void)
{
    memset(title, 't', sizeof title);
    memset(name, 'n', sizeof name);
    memset(text, 'x', sizeof text);
    for (int i = 0; i <= WIN_MAX_RECTS; i++) rects_max[i] = (struct win_rect){ C, -C, C, C };
    for (int i = 0; i <= WIN_MAX_GLASS; i++)
        glass_max[i] = (struct win_glass){ { -C, C, C, C }, C, WIN_GLASS_LENS, WIN_TOKEN_COUNT - 1, 0 };
    for (int i = 0; i <= WIN_MAX_AREAS; i++) areas_max[i] = (struct win_area){ { C, C, C, C }, WIN_AREA_PLAIN, 0 };
    struct win_menu_item *it = (struct win_menu_item *)menu_max;
    for (int i = 0; i < WIN_MAX_MENU; i++) {
        uint32_t kids = i < 7 ? WIN_MENU_SUBMENU : 0;    /* the first seven have the next under them */
        it[i] = (struct win_menu_item){ U32M, WIN_MENU_CHECKED | kids, (uint16_t)(i < 7 ? i : 7), 1, 1, 0 };
        menu_max[WIN_MAX_MENU * 16 + 2 * i] = 'm';
        menu_max[WIN_MAX_MENU * 16 + 2 * i + 1] = 'k';
    }
    struct win_segment *sg = (struct win_segment *)preedit_max;
    for (uint32_t i = 0; i < WIN_MAX_SEGMENTS; i++)
        sg[i] = (struct win_segment){ i, i + 1, WIN_SEG_DONE, 0 };
    sg[WIN_MAX_SEGMENTS - 1].end = WIN_MAX_TEXT;
    memset(preedit_max + WIN_MAX_SEGMENTS * 16, 'p', WIN_MAX_TEXT);
    /* As many types as there may be, as many bytes as they may have. */
    for (int i = 0; i < WIN_MAX_TYPES; i++) types_max[i] = i % 125 == 124 ? 0 : 'y';
}

/* ---- helpers ---- */
static uint8_t pkt[WIN_PACKET_BYTES], pkt2[WIN_PACKET_BYTES + 64];
static const int32_t some_fds[WIN_PACKET_FDS + 1] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 };

static int put(struct win_writer *w, uint16_t op, const union win_fixed *f, struct tail t, unsigned nfds)
{
    struct win_piece p = { t.p, t.n };
    return win_put(w, op, f, &p, t.n ? 1 : 0, some_fds, nfds);
}

/* One record of a sample in pkt; its length. */
static uint32_t encode(const struct sample *s, int hi)
{
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, s->dir);
    int rc = put(&w, s->op, hi ? &s->hi : &s->lo, hi ? s->thi : s->tlo, s->fds);
    CHECK(rc == WIN_C_OK);
    if (rc) fprintf(stderr, "  encode op %#x %s: %d\n", s->op, hi ? "hi" : "lo", rc);
    return w.len;
}

/* The whole packet, from a heap copy at an odd address so ASan sees any step
 * outside it. WIN_C_END or the error. */
static int read_all(const struct win_table *t, int dir, const void *buf, size_t len, size_t nfds, int *nrec)
{
    uint8_t *h = malloc(len + 1);
    memcpy(h + 1, buf, len);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, dir, h + 1, len, some_fds, nfds);
    if (t) r.table = t;
    int rc, n = 0;
    while ((rc = win_next(&r, &rec)) == WIN_C_OK) n++;
    CHECK(win_next(&r, &rec) == rc);           /* sticky */
    if (nrec) *nrec = n;
    free(h);
    return rc;
}

static void poke(uint8_t *p, unsigned width, uint32_t v)
{
    if (width == 2) { uint16_t s = (uint16_t)v; memcpy(p, &s, 2); }
    else memcpy(p, &v, 4);
}
static uint32_t peek(const uint8_t *p, unsigned width)
{
    uint16_t s; uint32_t v;
    if (width == 2) { memcpy(&s, p, 2); return s; }
    memcpy(&v, p, 4);
    return v;
}

static const struct sample *sample_of(uint16_t op)
{
    for (size_t i = 0; i < NSAMPLES; i++) if (samples[i].op == op) return &samples[i];
    return 0;
}

/* ---- tests ---- */
static void test_table_covers_the_header(void)
{
    CHECK(win_table.n == NSAMPLES);
    for (uint32_t op = 0; op <= 0xffff; op++) {
        const struct win_msg *m = win_msg_find(&win_table, (uint16_t)op);
        const struct sample *s = sample_of((uint16_t)op);
        CHECK(!!m == !!s);
        if (!m || !s) continue;
        CHECK(m->dir == s->dir && m->fds == s->fds && m->now == s->size && m->v1 == s->size);
        CHECK(m->name && m->now % 8 == 0 && m->now <= sizeof(union win_fixed));
    }
    /* Every op of the header's two enums, block by block. */
    static const uint16_t first_last[][2] = {
        { WIN_HELLO, WIN_PONG }, { WIN_POOL_CREATE, WIN_BUFFER_DESTROY }, { WIN_SURFACE_CREATE, WIN_FRAME },
        { WIN_WINDOW_SET, WIN_MENU }, { WIN_CURSOR, WIN_TEXT_STATE }, { WIN_OFFER_CREATE, WIN_DROP_DONE },
        { WIN_WELCOME, WIN_SETTINGS }, { WIN_BUFFER_RELEASE, WIN_BUFFER_RELEASE },
        { WIN_FRAME_DRAW, WIN_FRAME_SHOWN }, { WIN_CONFIGURE, WIN_MENU_OPENING }, { WIN_FOCUS, WIN_TEXT_COMMIT },
        { WIN_OFFER, WIN_DROP_RESULT },
    };
    unsigned n = 0;
    for (size_t i = 0; i < sizeof first_last / sizeof first_last[0]; i++)
        for (unsigned op = first_last[i][0]; op <= first_last[i][1]; op++, n++) CHECK(sample_of((uint16_t)op));
    CHECK(n == NSAMPLES);
}

static void test_round_trips(void)
{
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        for (int hi = 0; hi < 2; hi++) {
            struct tail t = hi ? s->thi : s->tlo;
            uint32_t len = encode(s, hi);
            CHECK(len == s->size + ((t.n + 7) & ~(size_t)7));
            union win_fixed want = hi ? s->hi : s->lo;
            want.h = (struct win_head){ s->op, s->size, len };
            CHECK(memcmp(pkt, &want, s->size) == 0);
            for (size_t k = s->size + t.n; k < len; k++) CHECK(pkt[k] == 0);
            struct win_reader r;
            struct win_record rec;
            win_reader_init(&r, s->dir, pkt, len, some_fds, s->fds);
            int rc = win_next(&r, &rec);
            CHECK(rc == WIN_C_OK);
            if (rc) { fprintf(stderr, "  op %#x %d: read %d\n", s->op, hi, rc); continue; }
            CHECK(rec.op == s->op && rec.wire_fixed == s->size && rec.msg->op == s->op);
            CHECK(memcmp(&rec.f, &want, s->size) == 0);
            CHECK(rec.tail_len == t.n && (!t.n || memcmp(rec.tail, t.p, t.n) == 0));
            CHECK(rec.nfds == s->fds && (!s->fds || rec.fds[0] == some_fds[0]));
            CHECK(win_next(&r, &rec) == WIN_C_END);
        }
    }
}

static void test_writer_fills_in(void)
{
    /* Head, pads, counts and lengths are the writer's work, not the caller's. */
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        uint32_t len = encode(s, 1);
        memcpy(pkt2, pkt, len);
        union win_fixed f = s->hi;
        f.h = (struct win_head){ 0xffff, 0xffff, U32M };
        const struct win_msg *m = win_msg_find(&win_table, s->op);
        if (!m) continue;
        for (int c = 0; c < m->nchecks; c++)
            if (m->checks[c].kind == WIN_CK_PAD)
                poke((uint8_t *)&f + m->checks[c].at, m->checks[c].width, U32M);
        if (m->tail != WIN_TAIL_NONE && m->tail != WIN_TAIL_ARRAY) poke((uint8_t *)&f + m->len_at, 4, 12345);
        if (m->tail == WIN_TAIL_ARRAY || m->tail == WIN_TAIL_TYPES) poke((uint8_t *)&f + m->count_at, 4, 12345);
        struct win_writer w;
        win_writer_init(&w, pkt, sizeof pkt, s->dir);
        memset(pkt, 0xaa, len + 8);
        CHECK(put(&w, s->op, &f, s->thi, s->fds) == WIN_C_OK);
        CHECK(w.len == len && memcmp(pkt, pkt2, len) == 0);
    }
    /* Element pads too, and a tail in pieces. */
    struct win_glass g[2] = { { { 0, 0, 1, 1 }, 2, WIN_GLASS_PANEL, WIN_TOKEN_ACCENT, 0xdead },
                              { { 0, 0, 1, 1 }, 0, 1, 0, 1 } };
    struct win_piece two[2] = { { &g[0], 32 }, { &g[1], 32 } };
    union win_fixed f = { .glass_set = { .surface = 1 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(win_put(&w, WIN_GLASS, &f, two, 2, 0, 0) == WIN_C_OK);
    CHECK(w.len == 24 + 64 && peek(pkt + 12, 4) == 2 && peek(pkt + 24 + 28, 4) == 0 && peek(pkt + 56 + 28, 4) == 0);
    struct win_reader r;
    struct win_record rec;
    struct win_glass out;
    win_reader_init(&r, REQ, pkt, w.len, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK);
    CHECK(win_glass_get(&rec, 0, &out) == 1 && out.radius == 2 && out.variant == WIN_GLASS_PANEL);
    CHECK(out.token == WIN_TOKEN_ACCENT);
    CHECK(win_glass_get(&rec, 2, &out) == 0);
    struct win_rect rc;
    struct win_area ar;
    struct win_segment sg;
    uint32_t n;
    CHECK(win_rect_get(&rec, 0, &rc) == 0 && win_area_get(&rec, 0, &ar) == 0);
    CHECK(win_segment_get(&rec, 0, &sg) == 0 && win_preedit_text(&rec, &n) == 0);
}

static void test_truncations(void)
{
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        for (int hi = 0; hi < 2; hi++) {
            uint32_t len = encode(s, hi);
            /* All of a small one; the ends and a spread of a big one. */
            for (uint32_t n = 0; n < len; n += (n < 96 || n + 24 > len) ? 1 : 61) {
                int nrec;
                CHECK(read_all(0, s->dir, pkt, n, s->fds, &nrec) > 0 && nrec == 0);
            }
        }
    }
}

static void expect_refused(const struct sample *s, int hi, uint32_t len, unsigned at, unsigned width, uint32_t v,
                           int err)
{
    memcpy(pkt2, pkt, len);
    poke(pkt2 + at, width, v);
    int nrec, rc = read_all(0, s->dir, pkt2, len, s->fds, &nrec);
    CHECK(rc == err && nrec == 0);
    if (rc != err || nrec)
        fprintf(stderr, "  op %#x %s at %u = %#x: got %d, want %d\n", s->op, hi ? "hi" : "lo", at, v, rc, err);
}

static void test_hand_written_violations(void)
{
    int n = 0;
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        const struct win_msg *m = win_msg_find(&win_table, s->op);
        if (!m) continue;
        for (int b = 0; b < NBAD && s->bad[b].width; b++, n++) {
            const struct bad *x = &s->bad[b];
            uint32_t len = encode(s, 1);
            expect_refused(s, 1, len, x->at, x->width, x->v, x->err);
            /* The writer refuses the same, except that it writes pads itself. */
            int pad = 0;
            for (int c = 0; c < m->nchecks; c++)
                if (m->checks[c].kind == WIN_CK_PAD && m->checks[c].at == x->at) pad = 1;
            union win_fixed f = s->hi;
            poke((uint8_t *)&f + x->at, x->width, x->v);
            struct win_writer w;
            win_writer_init(&w, pkt2, sizeof pkt2, s->dir);
            int rc = put(&w, s->op, &f, s->thi, s->fds);
            /* A count or length the writer fills in itself can't be wrong. */
            int filled = (m->tail == WIN_TAIL_ARRAY && x->at == m->count_at);
            CHECK(rc == (pad || filled ? WIN_C_OK : x->err));
            if (rc != (pad || filled ? WIN_C_OK : x->err))
                fprintf(stderr, "  writer op %#x at %u = %#x: %d\n", s->op, x->at, x->v, rc);
            CHECK(pad || filled || (w.len == 0 && w.records == 0 && w.nfds == 0));
        }
    }
    CHECK(n > 400);
}

/* Values that break one check of the table, given the record at p. */
static int breakers(const struct win_check *c, const uint8_t *p, uint32_t out[8])
{
    int n = 0;
    switch (c->kind) {
    case WIN_CK_PAD: case WIN_CK_ZERO: out[n++] = 1; out[n++] = c->width == 2 ? 0x8000u : SMIN; break;
    case WIN_CK_RANGE:
        if (c->a > 0) { out[n++] = c->a - 1; out[n++] = 0; }
        if (c->b < (c->width == 2 ? 0xffffu : U32M)) out[n++] = c->b + 1;
        break;
    case WIN_CK_MASK:
        for (int bit = 0; bit < c->width * 8; bit++)
            if (!(c->a >> bit & 1)) { out[n++] = 1u << bit; break; }
        if (!(c->a >> (c->width * 8 - 1) & 1)) out[n++] = 1u << (c->width * 8 - 1);
        break;
    case WIN_CK_I32: out[n++] = c->a - 1; out[n++] = c->b + 1; out[n++] = SMIN; out[n++] = PMAX; break;
    case WIN_CK_ALIGN: out[n++] = 1; out[n++] = c->a / 2; break;
    case WIN_CK_ID:
        if (!c->b) out[n++] = 0;
        if (c->a == WIN_ID_PROGRAM) { out[n++] = SMIN; out[n++] = SMAX; }
        if (c->a == WIN_ID_SERVER) { out[n++] = 1; out[n++] = PMAX; }
        break;
    case WIN_CK_ONEBIT:
        if (c->a & (c->a - 1)) out[n++] = c->a;
        out[n++] = c->a + 1;
        break;
    case WIN_CK_DISJOINT: if (peek(p + c->a, 4)) out[n++] = peek(p + c->a, 4); break;
    case WIN_CK_NOTBOTH: out[n++] = c->a; break;
    case WIN_CK_ATMOST: out[n++] = peek(p + c->a, 4) + 1; break;
    default: CHECK(!"unknown check kind");
    }
    return n;
}

static void break_one(const struct sample *s, int hi, uint32_t len, unsigned base, const struct win_check *c,
                      int *count)
{
    uint32_t v[8];
    /* A field whose bit is not set is 0. */
    if (c->when_mask && !(peek(pkt + base + c->when_at, 4) & c->when_mask)) {
        expect_refused(s, hi, len, base + c->at, c->width, 1, WIN_E_FORMAT);
        (*count)++;
        return;
    }
    int n = breakers(c, pkt + base, v);
    /* Only a range that holds everything has nothing outside it. */
    CHECK(n > 0 || (c->kind == WIN_CK_RANGE && c->a == 0) || (c->kind == WIN_CK_ID && c->a == WIN_ID_EITHER) ||
          (c->kind == WIN_CK_DISJOINT && !hi));
    for (int i = 0; i < n; i++, (*count)++)
        expect_refused(s, hi, len, base + c->at, c->width, v[i], c->kind == WIN_CK_ID ? WIN_E_ID : WIN_E_FORMAT);
}

static void test_table_violations(void)
{
    int n = 0, elems = 0;
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        const struct win_msg *m = win_msg_find(&win_table, s->op);
        if (!m) continue;
        for (int hi = 0; hi < 2; hi++) {
            struct tail t = hi ? s->thi : s->tlo;
            uint32_t len = encode(s, hi);
            for (int c = 0; c < m->nchecks; c++) break_one(s, hi, len, 0, &m->checks[c], &n);
            if (m->elem && t.n) {
                uint32_t count = peek(pkt + m->count_at, 4);
                for (int c = 0; count && c < m->elem->nchecks; c++) {
                    break_one(s, hi, len, m->now, &m->elem->checks[c], &elems);
                    break_one(s, hi, len, m->now + (count - 1) * m->elem->size, &m->elem->checks[c], &elems);
                }
            }
        }
        /* Every conditional check was reached by one of the samples. */
        for (int c = 0; c < m->nchecks; c++)
            if (m->checks[c].when_mask)
                CHECK(peek((const uint8_t *)&s->hi + m->checks[c].when_at, 4) & m->checks[c].when_mask);
    }
    CHECK(n > 500 && elems > 80);
}

static void test_older_and_newer_fixed_parts(void)
{
    static struct win_msg rows[128];
    struct win_table future = { rows, win_table.n };
    CHECK(win_table.n && win_table.n <= 128);
    if (!win_table.n || win_table.n > 128) return;
    memcpy(rows, win_table.msg, win_table.n * sizeof rows[0]);
    for (uint32_t i = 0; i < win_table.n; i++) rows[i].now += 8;
    /* A new field's check must accept the 0 an older peer implies. */
    for (uint32_t i = 0; i < win_table.n; i++)
        for (int c = 0; c < win_table.msg[i].nchecks; c++) CHECK(win_table.msg[i].checks[c].at < win_table.msg[i].v1);

    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        uint32_t len = encode(s, 1), tail = len - s->size;
        /* Older: today's decoder has 8 bytes more than the sender. */
        struct win_reader r;
        struct win_record rec;
        win_reader_init(&r, s->dir, pkt, len, some_fds, s->fds);
        r.table = &future;
        memset(&rec, 0xaa, sizeof rec);
        CHECK(win_next(&r, &rec) == WIN_C_OK);
        CHECK(rec.wire_fixed == s->size && rec.tail_len == s->thi.n && memcmp(&rec.f, pkt, s->size) == 0);
        for (int k = 0; k < 8; k++) CHECK(rec.f.room[s->size + k] == 0);
        CHECK(win_next(&r, &rec) == WIN_C_END);

        /* Newer: 8 bytes we don't know, between the fixed part and the tail. */
        if (len + 8 > WIN_PACKET_BYTES) continue;
        memcpy(pkt2, pkt, s->size);
        memset(pkt2 + s->size, 0, 8);
        memcpy(pkt2 + s->size + 8, pkt + s->size, tail);
        poke(pkt2 + 2, 2, s->size + 8);
        poke(pkt2 + 4, 4, len + 8);
        win_reader_init(&r, s->dir, pkt2, len + 8, some_fds, s->fds);
        CHECK(win_next(&r, &rec) == WIN_C_OK);
        CHECK(rec.wire_fixed == s->size + 8u && rec.tail_len == s->thi.n);
        CHECK(!s->thi.n || rec.tail == pkt2 + s->size + 8);
        CHECK(memcmp(&rec.f.room[8], pkt + 8, s->size - 8) == 0);
        CHECK(win_next(&r, &rec) == WIN_C_END);
        for (int k = 0; k < 8; k++) {
            pkt2[s->size + k] = 1;
            /* Only HELLO's: the versions aren't agreed yet. */
            CHECK(read_all(0, s->dir, pkt2, len + 8, s->fds, 0) == (s->op == WIN_HELLO ? WIN_C_END : WIN_E_FORMAT));
            pkt2[s->size + k] = 0;
        }

        /* Shorter than version 1. */
        len = encode(s, 0);
        memcpy(pkt2, pkt, s->size - 8);
        memcpy(pkt2 + s->size - 8, pkt + s->size, len - s->size);
        poke(pkt2 + 2, 2, s->size - 8);
        poke(pkt2 + 4, 4, len - 8);
        CHECK(read_all(0, s->dir, pkt2, len - 8, s->fds, 0) == WIN_E_FORMAT);
    }
    /* A real older case: a version 1 that had no parent field. */
    memcpy(rows, win_table.msg, win_table.n * sizeof rows[0]);
    for (uint32_t i = 0; i < win_table.n; i++) if (rows[i].op == WIN_SURFACE_CREATE) rows[i].v1 = 16;
    uint32_t old[4] = { WIN_SURFACE_CREATE | 16u << 16, 16, 7, WIN_ROLE_WINDOW };
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, old, 16, 0, 0);
    r.table = &future;
    CHECK(win_next(&r, &rec) == WIN_C_OK);
    CHECK(rec.f.surface_create.id == 7 && rec.f.surface_create.role == 1 && rec.f.surface_create.parent == 0);
    CHECK(read_all(0, REQ, old, 16, 0, 0) == WIN_E_FORMAT);
    old[3] = WIN_ROLE_POPUP;                   /* the rules between fields still hold */
    CHECK(read_all(&future, REQ, old, 16, 0, 0) == WIN_E_ID);
    /* A table that asks for more than the struct holds is not followed. */
    memcpy(rows, win_table.msg, win_table.n * sizeof rows[0]);
    for (uint32_t i = 0; i < win_table.n; i++) rows[i].now = sizeof(union win_fixed) + 8;
    old[3] = WIN_ROLE_WINDOW;
    CHECK(read_all(&future, REQ, old, 16, 0, 0) == WIN_E_FORMAT);
}

static void test_head_and_packet_rules(void)
{
    union win_fixed tok = { .token = { .token = 5 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_OK);
    CHECK(read_all(0, REQ, pkt, 16, 0, 0) == WIN_C_END);
    CHECK(read_all(0, EVT, pkt, 16, 0, 0) == WIN_E_FORMAT);      /* wrong way */
    CHECK(read_all(0, REQ, pkt, 0, 0, 0) == WIN_E_FORMAT);       /* no record */
    struct { unsigned at, width; uint32_t v; } bad[] = {
        { 0, 2, 0 }, { 0, 2, 0x000f }, { 0, 2, 0x4000 }, { 0, 2, 0x5fff }, { 0, 2, 0xffff },  /* no such op */
        { 0, 2, WIN_DONE },                                                                   /* an event */
        { 2, 2, 0 }, { 2, 2, 8 }, { 2, 2, 12 }, { 2, 2, 24 },                                /* fixed */
        { 4, 4, 0 }, { 4, 4, 8 }, { 4, 4, 12 }, { 4, 4, 24 }, { 4, 4, U32M }, { 4, 4, SMIN },  /* size */
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memcpy(pkt2, pkt, 16);
        poke(pkt2 + bad[i].at, bad[i].width, bad[i].v);
        CHECK(read_all(0, REQ, pkt2, 16, 0, 0) == WIN_E_FORMAT);
    }
    /* A record longer than its fixed part and tail say. */
    memcpy(pkt2, pkt, 16);
    memset(pkt2 + 16, 0, 8);
    poke(pkt2 + 4, 4, 24);
    CHECK(read_all(0, REQ, pkt2, 24, 0, 0) == WIN_E_FORMAT);
    /* Leftover bytes after the last record: it is still given, then the error. */
    for (size_t extra = 1; extra < 16; extra++) {
        int nrec;
        memcpy(pkt2, pkt, 16);
        memset(pkt2 + 16, 0, 16);
        CHECK(read_all(0, REQ, pkt2, 16 + extra, 0, &nrec) == WIN_E_FORMAT && nrec == 1);
    }
    /* The error says what it was about. */
    union win_fixed c = { .commit = { .surface = 77 } };
    win_writer_reset(&w);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_COMMIT, &c, (struct tail)NONE, 0) == WIN_C_OK);
    poke(pkt + 16 + 8, 4, SMIN + 9);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, pkt, w.len, 0, 0);
    CHECK(r.err_op == 0 && r.err_id == 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && win_next(&r, &rec) == WIN_E_ID);
    CHECK(r.err_op == WIN_COMMIT && r.err_id == SMIN + 9);
    win_reader_init(&r, REQ, pkt2, 4, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_E_FORMAT && r.err_op == 0 && r.err_id == 0);
    /* Writer: unknown op, wrong direction, tail or pieces where none go. */
    win_writer_reset(&w);
    CHECK(win_put(&w, 0x4000, &tok, 0, 0, 0, 0) == WIN_E_FORMAT);
    CHECK(win_put(&w, WIN_DONE, &tok, 0, 0, 0, 0) == WIN_E_FORMAT);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail){ "x", 1 }, 0) == WIN_E_FORMAT);
    struct win_piece huge[2] = { { "x", SIZE_MAX }, { "x", 2 } };
    CHECK(win_put(&w, WIN_WINDOW_TITLE, &c, huge, 2, 0, 0) == WIN_E_LIMIT && w.len == 0);
}

/* A record no version 1 program knows. */
static size_t unknown(uint8_t *p, uint16_t op, uint16_t fixed, uint32_t size)
{
    memset(p, 0x5a, size);
    poke(p, 2, op);
    poke(p + 2, 2, fixed);
    poke(p + 4, 4, size);
    return size;
}

static void test_unknown_events(void)
{
    const struct sample *done = sample_of(WIN_DONE), *welcome = sample_of(WIN_WELCOME),
                        *fatal = sample_of(WIN_FATAL), *send = sample_of(WIN_OFFER_SEND);
    int n;
    size_t l = encode(done, 0);
    memcpy(pkt2, pkt, l);
    l += unknown(pkt2 + l, 0x80ff, 16, 40);
    memcpy(pkt2 + l, pkt, 16);
    l += 16;
    CHECK(read_all(0, EVT, pkt2, l, 0, &n) == WIN_C_END && n == 2);     /* stepped over */
    CHECK(read_all(0, EVT, pkt2, 56, 0, &n) == WIN_C_END && n == 1);    /* the last one */
    CHECK(read_all(0, EVT, pkt2 + 16, 40, 0, &n) == WIN_C_END && n == 0);   /* the only one */
    CHECK(read_all(0, REQ, pkt2 + 16, 40, 0, 0) == WIN_E_FORMAT);       /* a server steps over nothing */
    /* Its head is still checked, and it takes no descriptor. */
    static const struct { uint16_t op, fixed; uint32_t size; } broken[] = {
        { 0x80ff, 0, 40 }, { 0x80ff, 12, 40 }, { 0x80ff, 48, 40 }, { 0x80ff, 16, 0 }, { 0x80ff, 8, 12 },
        { 0x80ff, 16, 48 }, { 0x7fff, 16, 40 }, { 0x0001, 16, 40 },
    };
    for (size_t i = 0; i < sizeof broken / sizeof broken[0]; i++) {
        unknown(pkt2 + 16, 0x80ff, 16, 40);
        poke(pkt2 + 16, 2, broken[i].op);
        poke(pkt2 + 18, 2, broken[i].fixed);
        poke(pkt2 + 20, 4, broken[i].size);
        CHECK(read_all(0, EVT, pkt2, 56, 0, &n) == WIN_E_FORMAT && n == 1);
    }
    unknown(pkt2 + 16, 0x8007, 8, 8);
    CHECK(read_all(0, EVT, pkt2, 24, 0, &n) == WIN_C_END && n == 1);
    CHECK(read_all(0, EVT, pkt2, 24, 1, &n) == WIN_E_FORMAT && n == 1);
    /* Around records with rules about their place and descriptors. */
    l = unknown(pkt2, 0x9000, 8, 16);
    memcpy(pkt2 + l, pkt, encode(welcome, 0));
    CHECK(read_all(0, EVT, pkt2, l + 40, 1, &n) == WIN_E_ORDER && n == 0);
    size_t f = encode(fatal, 0);
    memcpy(pkt2, pkt, f);
    unknown(pkt2 + f, 0x9000, 8, 16);
    CHECK(read_all(0, EVT, pkt2, f + 16, 0, &n) == WIN_E_ORDER && n == 0);
    l = unknown(pkt2, 0x9000, 8, 16);
    size_t sl = encode(send, 0);
    memcpy(pkt2 + l, pkt, sl);
    CHECK(read_all(0, EVT, pkt2, l + sl, 1, &n) == WIN_C_END && n == 1);
    /* They count among a packet's records. */
    for (l = 0; l < 8u * WIN_PACKET_RECORDS; l += 8) unknown(pkt2 + l, 0x9000, 8, 8);
    CHECK(read_all(0, EVT, pkt2, l, 0, &n) == WIN_C_END && n == 0);
    unknown(pkt2 + l, 0x9000, 8, 8);
    CHECK(read_all(0, EVT, pkt2, l + 8, 0, &n) == WIN_E_LIMIT);
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, EVT);
    CHECK(put(&w, 0x80ff, &done->lo, (struct tail)NONE, 0) == WIN_E_FORMAT);
}

static void test_order_in_a_packet(void)
{
    const struct sample *hello = sample_of(WIN_HELLO), *welcome = sample_of(WIN_WELCOME),
                        *fatal = sample_of(WIN_FATAL), *done = sample_of(WIN_DONE), *sync = sample_of(WIN_SYNC);
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_SYNC, &sync->lo, sync->tlo, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_HELLO, &hello->lo, hello->tlo, 0) == WIN_E_ORDER && w.len == 16);
    win_writer_reset(&w);
    CHECK(put(&w, WIN_HELLO, &hello->lo, hello->tlo, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_SYNC, &sync->lo, sync->tlo, 0) == WIN_C_OK);
    CHECK(read_all(0, REQ, pkt, w.len, 0, 0) == WIN_C_END);
    memcpy(pkt2, pkt + 32, 16);                /* SYNC, then HELLO */
    memcpy(pkt2 + 16, pkt, 32);
    int nrec;
    CHECK(read_all(0, REQ, pkt2, 48, 0, &nrec) == WIN_E_ORDER && nrec == 1);

    win_writer_init(&w, pkt, sizeof pkt, EVT);
    CHECK(put(&w, WIN_WELCOME, &welcome->lo, welcome->tlo, 1) == WIN_C_OK);
    CHECK(put(&w, WIN_WELCOME, &welcome->lo, welcome->tlo, 1) == WIN_E_ORDER);
    CHECK(put(&w, WIN_FATAL, &fatal->lo, fatal->tlo, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_DONE, &done->lo, done->tlo, 0) == WIN_E_ORDER && w.len == 64 && w.records == 2);
    CHECK(read_all(0, EVT, pkt, w.len, 1, 0) == WIN_C_END);
    memcpy(pkt2, pkt + 40, 24);                /* FATAL, then WELCOME */
    memcpy(pkt2 + 24, pkt, 40);
    CHECK(read_all(0, EVT, pkt2, 64, 1, &nrec) == WIN_E_ORDER && nrec == 0);
    win_writer_reset(&w);
    CHECK(put(&w, WIN_DONE, &done->lo, done->tlo, 0) == WIN_C_OK);     /* reset opens it again */
}

static void test_descriptors(void)
{
    for (size_t i = 0; i < NSAMPLES; i++) {
        const struct sample *s = &samples[i];
        uint32_t len = encode(s, 0);
        CHECK(read_all(0, s->dir, pkt, len, s->fds + 1, 0) == WIN_E_FORMAT);
        if (s->fds) CHECK(read_all(0, s->dir, pkt, len, 0, 0) == WIN_E_FORMAT);
        struct win_writer w;
        win_writer_init(&w, pkt2, sizeof pkt2, s->dir);
        CHECK(put(&w, s->op, &s->lo, s->tlo, s->fds + 1) == WIN_E_FORMAT);
        if (s->fds) {
            CHECK(put(&w, s->op, &s->lo, s->tlo, 0) == WIN_E_FORMAT);
            int32_t neg = -1;
            struct win_piece p = { s->tlo.p, s->tlo.n };
            CHECK(win_put(&w, s->op, &s->lo, &p, s->tlo.n ? 1 : 0, &neg, 1) == WIN_E_FORMAT);
        }
    }
    /* In order, 16 in one packet, the 17th waits for the next. */
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    union win_fixed pool = { .pool_create = { .id = 1, .bytes = 4096 } };
    union win_fixed tok = { .token = { .token = 1 } };
    for (int i = 0; i < 16; i++) {
        int32_t fd = 100 + i;
        CHECK(win_put(&w, WIN_POOL_CREATE, &pool, 0, 0, &fd, 1) == WIN_C_OK);
        CHECK(win_put(&w, WIN_SYNC, &tok, 0, 0, 0, 0) == WIN_C_OK);
    }
    uint32_t before = w.len;
    int32_t fd = 116;
    CHECK(win_put(&w, WIN_POOL_CREATE, &pool, 0, 0, &fd, 1) == WIN_C_FULL);
    CHECK(w.len == before && w.nfds == 16 && w.records == 32);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, pkt, w.len, w.fds, w.nfds);
    for (int i = 0; i < 16; i++) {
        CHECK(win_next(&r, &rec) == WIN_C_OK && rec.nfds == 1 && rec.fds[0] == 100 + i);
        CHECK(win_next(&r, &rec) == WIN_C_OK && rec.nfds == 0);
    }
    CHECK(win_next(&r, &rec) == WIN_C_END);
    /* One too few: the record that lacks one is not given. */
    int nrec;
    CHECK(read_all(0, REQ, pkt, w.len, 15, &nrec) == WIN_E_FORMAT && nrec == 30);
    CHECK(read_all(0, REQ, pkt, w.len, 17, &nrec) == WIN_E_LIMIT && nrec == 0);
    /* One too many: the last record is not given. */
    CHECK(read_all(0, REQ, pkt, 24 + 16, 2, &nrec) == WIN_E_FORMAT && nrec == 1);
}

static void test_full_packets(void)
{
    union win_fixed tok = { .token = { .token = 1 } };
    struct win_writer w;
    int nrec;
    /* By records. */
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    for (int i = 0; i < WIN_PACKET_RECORDS; i++) CHECK(win_put(&w, WIN_SYNC, &tok, 0, 0, 0, 0) == WIN_C_OK);
    CHECK(win_put(&w, WIN_SYNC, &tok, 0, 0, 0, 0) == WIN_C_FULL && w.len == 16 * 1024u);
    CHECK(read_all(0, REQ, pkt, w.len, 0, &nrec) == WIN_C_END && nrec == 1024);
    memcpy(pkt2, pkt, w.len);
    memcpy(pkt2 + w.len, pkt, 16);
    CHECK(read_all(0, REQ, pkt2, w.len + 16, 0, &nrec) == WIN_E_LIMIT && nrec == 1024);
    /* By bytes: exactly WIN_PACKET_BYTES fits, and a bigger buffer doesn't
     * make a bigger packet. */
    static uint8_t big[WIN_PACKET_BYTES + 64];
    memset(big, 0xaa, sizeof big);
    win_writer_init(&w, big, sizeof big, REQ);
    union win_fixed t = { .text = { .surface = 1 } };
    struct tail full = { title, 1024 };       /* 16 + 1024 = 1040 bytes */
    int n = 0;
    while (n < 100 && put(&w, WIN_WINDOW_TITLE, &t, full, 0) == WIN_C_OK) n++;
    CHECK(n == WIN_PACKET_BYTES / 1040);
    uint32_t left = WIN_PACKET_BYTES - w.len;
    CHECK(left >= 16 && put(&w, WIN_WINDOW_TITLE, &t, (struct tail){ title, left - 16 }, 0) == WIN_C_OK);
    CHECK(w.len == WIN_PACKET_BYTES && big[WIN_PACKET_BYTES] == 0xaa);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_FULL);
    CHECK(read_all(0, REQ, big, w.len, 0, 0) == WIN_C_END);
    CHECK(read_all(0, REQ, big, WIN_PACKET_BYTES + 8, 0, &nrec) == WIN_E_LIMIT && nrec == 0);
    /* A record that can't fit even alone is never "full". */
    uint8_t small[32];
    win_writer_init(&w, small, sizeof small, REQ);
    CHECK(put(&w, WIN_WINDOW_TITLE, &t, full, 0) == WIN_E_LIMIT);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_FULL && w.len == 32);
    /* Nor when the buffer already holds something. */
    win_writer_reset(&w);
    CHECK(put(&w, WIN_SYNC, &tok, (struct tail)NONE, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_WINDOW_TITLE, &t, full, 0) == WIN_E_LIMIT && w.len == 16);
}

/* One record with a tail: what the writer says, and then the reader too. */
static int tail_case(uint16_t op, const union win_fixed *f, const void *tail, size_t n)
{
    const struct sample *s = sample_of(op);
    static uint8_t out[WIN_PACKET_BYTES];
    struct win_writer w;
    win_writer_init(&w, out, sizeof out, s->dir);
    int rc = put(&w, op, f, (struct tail){ tail, n }, s->fds);
    if (rc == WIN_C_OK) CHECK(read_all(0, s->dir, out, w.len, s->fds, 0) == WIN_C_END);
    else CHECK(w.len == 0);
    return rc;
}

static void test_text_tails(void)
{
    static const struct { const char *s; size_t n; int ok; } u[] = {
#define OK(x) { x, sizeof(x) - 1, 1 }
#define NO(x) { x, sizeof(x) - 1, 0 }
        OK(""), OK("a"), OK("\x7f"), OK("\xc2\x80"), OK("\xdf\xbf"), OK("\xe0\xa0\x80"), OK("\xed\x9f\xbf"),
        OK("\xee\x80\x80"), OK("\xef\xbf\xbf"), OK("\xf0\x90\x80\x80"), OK("\xf4\x8f\xbf\xbf"), OK("abcdefg\xc3\xa9"),
        NO("\0"), NO("ab\0cd"), NO("\x80"), NO("\xbf"), NO("\xc0\x80"), NO("\xc1\xbf"), NO("\xc2"), NO("\xc2\x20"),
        NO("\xc2\xc0"), NO("\xe0\x80\x80"), NO("\xe0\x9f\xbf"), NO("\xed\xa0\x80"), NO("\xed\xbf\xbf"),
        NO("\xe1\x80"), NO("\xe1\x80\x41"), NO("\xf0\x80\x80\x80"), NO("\xf0\x8f\xbf\xbf"), NO("\xf4\x90\x80\x80"),
        NO("\xf5\x80\x80\x80"), NO("\xf1\x80\x80"), NO("\xf1\x80\x80\xc0"), NO("\xf8\x88\x80\x80\x80"), NO("\xff"),
        NO("abcdefg\xc3"),
    };
    static const uint16_t ops[] = { WIN_HELLO, WIN_WINDOW_TITLE, WIN_TEXT_STATE, WIN_FATAL, WIN_OUTPUT, WIN_KEY,
                                    WIN_TEXT_PREEDIT, WIN_TEXT_COMMIT };
    static const uint32_t max[] = { WIN_MAX_NAME, WIN_MAX_TITLE, WIN_MAX_TEXT, WIN_MAX_TEXT, WIN_MAX_NAME,
                                    WIN_MAX_TEXT, WIN_MAX_TEXT, WIN_MAX_TEXT };
    static char long_text[WIN_MAX_TEXT + 8];
    memset(long_text, 'z', sizeof long_text);
    for (size_t o = 0; o < sizeof ops / sizeof ops[0]; o++) {
        union win_fixed f = sample_of(ops[o])->hi;
        if (ops[o] == WIN_TEXT_STATE) f.text_state.sel_start = f.text_state.sel_end = 0;
        if (ops[o] == WIN_TEXT_PREEDIT) {
            f.text_preedit.sel_start = f.text_preedit.sel_end = -1;
            f.text_preedit.segments = 0;
        }
        for (size_t i = 0; i < sizeof u / sizeof u[0]; i++) {
            int rc = tail_case(ops[o], &f, u[i].s, u[i].n);
            CHECK(rc == (u[i].ok ? WIN_C_OK : WIN_E_FORMAT));
            if (rc != (u[i].ok ? WIN_C_OK : WIN_E_FORMAT)) fprintf(stderr, "  text %zu op %#x: %d\n", i, ops[o], rc);
        }
        CHECK(tail_case(ops[o], &f, long_text, max[o]) == WIN_C_OK);
        CHECK(tail_case(ops[o], &f, long_text, max[o] + 1) == WIN_E_LIMIT);
    }
    /* Padding after a tail is zeros. */
    union win_fixed f = { .text = { .surface = 1 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_WINDOW_TITLE, &f, (struct tail){ "abc", 3 }, 0) == WIN_C_OK && w.len == 24);
    for (int i = 19; i < 24; i++) {
        pkt[i] = 1;
        CHECK(read_all(0, REQ, pkt, 24, 0, 0) == WIN_E_FORMAT);
        pkt[i] = 0;
    }
    /* A length that doesn't match the record. */
    poke(pkt + 12, 4, 9);
    CHECK(read_all(0, REQ, pkt, 24, 0, 0) == WIN_E_FORMAT);
    poke(pkt + 12, 4, U32M);
    CHECK(read_all(0, REQ, pkt, 24, 0, 0) == WIN_E_LIMIT);
    poke(pkt + 12, 4, 0);
    CHECK(read_all(0, REQ, pkt, 24, 0, 0) == WIN_E_FORMAT);
    /* A password's text never travels. */
    union win_fixed p = { .text_state = { .surface = 1, .purpose = WIN_TEXT_PASSWORD } };
    CHECK(tail_case(WIN_TEXT_STATE, &p, "secret", 6) == WIN_E_FORMAT);
    CHECK(tail_case(WIN_TEXT_STATE, &p, 0, 0) == WIN_C_OK);
    /* The selection is inside the text. */
    union win_fixed q = { .text_state = { .surface = 1, .purpose = WIN_TEXT_PLAIN, .sel_start = 3, .sel_end = 3 } };
    CHECK(tail_case(WIN_TEXT_STATE, &q, "abc", 3) == WIN_C_OK);
    CHECK(tail_case(WIN_TEXT_STATE, &q, "ab", 2) == WIN_E_FORMAT);
    q.text_state.sel_start = 0;
    q.text_state.sel_end = 4;
    CHECK(tail_case(WIN_TEXT_STATE, &q, "abc", 3) == WIN_E_FORMAT);
    union win_fixed pe = { .text_preedit = { .surface = 1, .sel_start = 3, .sel_end = 3 } };
    CHECK(tail_case(WIN_TEXT_PREEDIT, &pe, "abc", 3) == WIN_C_OK);
    CHECK(tail_case(WIN_TEXT_PREEDIT, &pe, "ab", 2) == WIN_E_FORMAT);
    pe.text_preedit.sel_start = 0;
    CHECK(tail_case(WIN_TEXT_PREEDIT, &pe, "ab", 2) == WIN_E_FORMAT);
    pe.text_preedit.sel_start = 3;
    pe.text_preedit.sel_end = 0;
    CHECK(tail_case(WIN_TEXT_PREEDIT, &pe, "ab", 2) == WIN_E_FORMAT);
}

/* Segments, then the text. */
static int preedit_case(const struct win_segment *sg, uint32_t n, const char *s, size_t len)
{
    static uint8_t t[WIN_PACKET_BYTES];
    memcpy(t, sg, n * sizeof *sg);
    memcpy(t + n * sizeof *sg, s, len);
    union win_fixed f = { .text_preedit = { .surface = 1, .sel_start = -1, .sel_end = -1, .segments = n } };
    return tail_case(WIN_TEXT_PREEDIT, &f, t, n * sizeof *sg + len);
}

static void test_segments(void)
{
    static const struct win_segment good[3] = {
        { 0, 2, WIN_SEG_PLAIN, 0 }, { 2, 2, WIN_SEG_CHOSEN, 0 }, { 3, 6, WIN_SEG_DONE, 0 } };
    CHECK(preedit_case(good, 3, "abcdef", 6) == WIN_C_OK);
    CHECK(preedit_case(good, 3, "abcde", 5) == WIN_E_FORMAT);      /* ends beyond the text */
    CHECK(preedit_case(good, 0, "", 0) == WIN_C_OK);
    struct win_segment b[3];
#define SEG_BAD(i, field, val) do { memcpy(b, good, sizeof b); b[i].field = (val); \
        CHECK(preedit_case(b, 3, "abcdef", 6) == WIN_E_FORMAT); } while (0)
    SEG_BAD(0, style, 0);
    SEG_BAD(2, style, WIN_SEG_COUNT);
    SEG_BAD(0, end, 3);                /* into the next */
    SEG_BAD(2, start, 1);              /* before the one before */
    SEG_BAD(2, start, 7);              /* begins after it ends */
    SEG_BAD(0, start, 3);
    SEG_BAD(2, end, 7);
    SEG_BAD(2, end, U32M);
    static struct win_segment many[WIN_MAX_SEGMENTS + 1];
    for (int i = 0; i <= WIN_MAX_SEGMENTS; i++) many[i] = (struct win_segment){ 0, 0, WIN_SEG_PLAIN, 0 };
    CHECK(preedit_case(many, WIN_MAX_SEGMENTS, "", 0) == WIN_C_OK);
    CHECK(preedit_case(many, WIN_MAX_SEGMENTS + 1, "", 0) == WIN_E_LIMIT);
    union win_fixed f = { .text_preedit = { .surface = 1, .sel_start = -1, .sel_end = -1, .segments = 2 } };
    CHECK(tail_case(WIN_TEXT_PREEDIT, &f, many, 16) == WIN_E_FORMAT);   /* a count the tail can't hold */
    f.text_preedit.segments = U32M;
    CHECK(tail_case(WIN_TEXT_PREEDIT, &f, many, 16) == WIN_E_LIMIT);

    memcpy(b, good, sizeof b);
    for (int i = 0; i < 3; i++) b[i].pad = U32M;
    static uint8_t t[64];
    memcpy(t, b, 48);
    memcpy(t + 48, "abcdef", 6);
    union win_fixed m = { .text_preedit = { .surface = 1, .sel_start = 1, .sel_end = 6, .segments = 3 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, EVT);
    CHECK(put(&w, WIN_TEXT_PREEDIT, &m, (struct tail){ t, 54 }, 0) == WIN_C_OK);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, EVT, pkt, w.len, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && rec.f.text_preedit.text_len == 6 && rec.tail_len == 54);
    struct win_segment out;
    for (uint32_t i = 0; i < 3; i++)
        CHECK(win_segment_get(&rec, i, &out) == 1 && out.start == good[i].start && out.end == good[i].end &&
              out.style == good[i].style && out.pad == 0);
    CHECK(!win_segment_get(&rec, 3, &out));
    uint32_t len = 0;
    const char *s = win_preedit_text(&rec, &len);
    CHECK(s && len == 6 && memcmp(s, "abcdef", 6) == 0);
}

static void test_array_tails(void)
{
    static const struct { uint16_t op; size_t size; uint32_t max; const void *good; } a[] = {
        { WIN_DAMAGE, 16, WIN_MAX_RECTS, rects_max }, { WIN_OPAQUE, 16, WIN_MAX_RECTS, rects_max },
        { WIN_INPUT_AREA, 16, WIN_MAX_RECTS, rects_max }, { WIN_GLASS, 32, WIN_MAX_GLASS, glass_max },
        { WIN_WINDOW_AREAS, 24, WIN_MAX_AREAS, areas_max },
    };
    for (size_t i = 0; i < sizeof a / sizeof a[0]; i++) {
        union win_fixed f = sample_of(a[i].op)->lo;
        if (a[i].op == WIN_DAMAGE) f.rects.all = 0;
        CHECK(tail_case(a[i].op, &f, a[i].good, a[i].size) == WIN_C_OK);
        CHECK(tail_case(a[i].op, &f, a[i].good, a[i].max * a[i].size) == WIN_C_OK);
        CHECK(tail_case(a[i].op, &f, a[i].good, (a[i].max + 1) * a[i].size) == WIN_E_LIMIT);
        CHECK(tail_case(a[i].op, &f, a[i].good, a[i].size - 8) == WIN_E_FORMAT);
        CHECK(tail_case(a[i].op, &f, a[i].good, a[i].size + 1) == WIN_E_FORMAT);
    }
    /* Bad elements, the second of two. */
#define ELEM_BAD(type, array_type, op, fx, field, val) do { array_type e[2]; memcpy(e, type, sizeof e); \
        e[1].field = (val); CHECK(tail_case(op, &fx, e, sizeof e) == WIN_E_FORMAT); } while (0)
    union win_fixed rf = { .rects = { .surface = 1 } }, gf = { .glass_set = { .surface = 1 } },
                    af = { .areas = { .surface = 1 } };
    ELEM_BAD(rects_max, struct win_rect, WIN_DAMAGE, rf, w, 0);
    ELEM_BAD(rects_max, struct win_rect, WIN_DAMAGE, rf, h, 0);
    ELEM_BAD(rects_max, struct win_rect, WIN_DAMAGE, rf, w, -1);
    ELEM_BAD(rects_max, struct win_rect, WIN_OPAQUE, rf, h, C + 1);
    ELEM_BAD(rects_max, struct win_rect, WIN_INPUT_AREA, rf, x, -C - 1);
    ELEM_BAD(rects_max, struct win_rect, WIN_DAMAGE, rf, y, C + 1);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, r.w, 0);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, r.h, 0);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, r.x, C + 1);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, r.y, -C - 1);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, radius, -1);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, radius, C + 1);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, variant, 0);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, variant, WIN_GLASS_COUNT);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, token, WIN_TOKEN_COUNT);
    ELEM_BAD(glass_max, struct win_glass, WIN_GLASS, gf, token, U32M);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, r.w, 0);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, r.h, 0);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, r.x, -C - 1);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, r.y, C + 1);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, kind, 0);
    ELEM_BAD(areas_max, struct win_area, WIN_WINDOW_AREAS, af, kind, WIN_AREA_COUNT);
    /* The iterators. */
    struct win_rect r2[3] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 } };
    struct win_area ar[2] = { { { 1, 2, 3, 4 }, WIN_AREA_CLOSE, 0 }, { { 5, 6, 7, 8 }, WIN_AREA_FILL, 0 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_DAMAGE, &rf, (struct tail){ r2, sizeof r2 }, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_WINDOW_AREAS, &af, (struct tail){ ar, sizeof ar }, 0) == WIN_C_OK);
    struct win_reader r;
    struct win_record rec;
    struct win_rect out;
    struct win_area area;
    struct win_glass glass;
    win_reader_init(&r, REQ, pkt, w.len, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && rec.f.rects.count == 3);
    for (uint32_t i = 0; i < 3; i++) CHECK(win_rect_get(&rec, i, &out) == 1 && memcmp(&out, &r2[i], 16) == 0);
    CHECK(!win_rect_get(&rec, 3, &out) && !win_rect_get(&rec, U32M, &out) && !win_glass_get(&rec, 0, &glass));
    CHECK(win_next(&r, &rec) == WIN_C_OK);
    CHECK(win_area_get(&rec, 1, &area) == 1 && area.kind == WIN_AREA_FILL && area.r.h == 8);
    CHECK(!win_area_get(&rec, 2, &area) && !win_rect_get(&rec, 0, &out));
    uint32_t at = 0, tl;
    const char *type;
    struct win_menu_iter mi = { 0, 0 };
    struct win_menu_item item;
    CHECK(!win_type_next(&rec, &at, &type, &tl) && !win_menu_next(&rec, &mi, &item, &type, &type));
}

/* A menu from lines and their strings. */
static size_t menu(uint8_t *out, const struct win_menu_item *it, uint32_t n, const char *strings, size_t len)
{
    memcpy(out, it, n * sizeof *it);
    memcpy(out + n * sizeof *it, strings, len);
    return n * sizeof *it + len;
}

static int menu_case(const struct win_menu_item *it, uint32_t n, const char *strings, size_t len)
{
    static uint8_t t[WIN_PACKET_BYTES];
    union win_fixed f = { .menu = { .surface = 1, .count = n } };
    return tail_case(WIN_MENU, &f, t, menu(t, it, n, strings, len));
}

static void test_menus(void)
{
    static const struct win_menu_item good[] = {
        { 1, WIN_MENU_SUBMENU, 0, 4, 0, 0 }, { 10, WIN_MENU_MIXED | WIN_MENU_DISABLED, 1, 4, 2, 0 },
        { 0, WIN_MENU_SEPARATOR, 1, 0, 0, 0 }, { 2, WIN_MENU_SUBMENU, 1, 2, 0, 0 }, { 11, 0, 2, 1, 0, 0 },
        { 12, WIN_MENU_CHECKED, 0, 0, 1, 0 },
    };
    static const char strings[] = "FileOpen^O\xc3\xa9uq";
    CHECK(menu_case(good, 6, strings, 14) == WIN_C_OK);
    CHECK(menu_case(good, 0, "", 0) == WIN_C_OK);
    CHECK(menu_case(good, 6, strings, 13) == WIN_E_FORMAT);        /* lengths don't add up */
    CHECK(menu_case(good, 6, strings, 15) == WIN_E_FORMAT);
    CHECK(menu_case(good, 0, "a", 1) == WIN_E_FORMAT);
    struct win_menu_item b[6];
#define MENU_BAD(i, field, val, err) do { memcpy(b, good, sizeof b); b[i].field = (val); \
        CHECK(menu_case(b, 6, strings, 14) == (err)); } while (0)
    MENU_BAD(0, depth, 1, WIN_E_FORMAT);                           /* the first is in the bar */
    MENU_BAD(1, depth, 2, WIN_E_FORMAT);                           /* one more at most */
    MENU_BAD(4, depth, 3, WIN_E_FORMAT);
    MENU_BAD(1, flags, 32, WIN_E_FORMAT);
    MENU_BAD(1, id, 0, WIN_E_ID);
    MENU_BAD(0, id, 0, WIN_E_ID);                                  /* a submenu has one too */
    MENU_BAD(2, id, 1, WIN_E_ID);                                  /* a separator has none */
    MENU_BAD(1, text_len, 3, WIN_E_FORMAT);
    MENU_BAD(1, keys_len, 3, WIN_E_FORMAT);
    MENU_BAD(1, text_len, 0xffff, WIN_E_FORMAT);
    MENU_BAD(1, keys_len, 0xffff, WIN_E_FORMAT);
    /* The é is cut in two by its neighbours: each string is checked alone. */
    memcpy(b, good, sizeof b);
    b[3].text_len = 1; b[4].text_len = 2;
    CHECK(menu_case(b, 6, strings, 14) == WIN_E_FORMAT);
    CHECK(menu_case(good, 6, "FileOpen^O\xc3\xa9\0q", 14) == WIN_E_FORMAT);
    CHECK(menu_case(good, 6, "FileOpen^O\xc3\xa9u\x80", 14) == WIN_E_FORMAT);
    CHECK(menu_case(good, 6, "FileOpen\x80O\xc3\xa9uq", 14) == WIN_E_FORMAT);   /* a shortcut's text */

    /* Depth 7 is the deepest. */
    struct win_menu_item deep[9];
    for (int i = 0; i < 9; i++) deep[i] = (struct win_menu_item){ 1, WIN_MENU_SUBMENU, (uint16_t)i, 0, 0, 0 };
    CHECK(menu_case(deep, 8, "", 0) == WIN_C_OK);
    CHECK(menu_case(deep, 9, "", 0) == WIN_E_FORMAT);
    /* A line with children is a submenu, never a separator. */
    struct win_menu_item kid[2] = { { 1, WIN_MENU_SUBMENU, 0, 0, 0, 0 }, { 2, 0, 1, 0, 0, 0 } };
    CHECK(menu_case(kid, 2, "", 0) == WIN_C_OK);
    CHECK(menu_case(kid, 1, "", 0) == WIN_C_OK);                   /* a submenu may be empty */
    kid[0].flags = 0;
    CHECK(menu_case(kid, 2, "", 0) == WIN_E_FORMAT);
    kid[0] = (struct win_menu_item){ 0, WIN_MENU_SEPARATOR | WIN_MENU_SUBMENU, 0, 0, 0, 0 };
    CHECK(menu_case(kid, 2, "", 0) == WIN_E_FORMAT);
    /* The parent is the line just before, whatever an earlier one was. */
    struct win_menu_item late[4] = { { 1, WIN_MENU_SUBMENU, 0, 0, 0, 0 }, { 2, WIN_MENU_SUBMENU, 1, 0, 0, 0 },
                                     { 3, 0, 0, 0, 0, 0 }, { 4, 0, 1, 0, 0, 0 } };
    CHECK(menu_case(late, 3, "", 0) == WIN_C_OK);
    CHECK(menu_case(late, 4, "", 0) == WIN_E_FORMAT);
    late[0].flags = 0;
    late[0].depth = late[1].depth = 0;
    late[2].flags = WIN_MENU_SUBMENU;
    CHECK(menu_case(late, 4, "", 0) == WIN_C_OK);
    static struct win_menu_item many[WIN_MAX_MENU + 1];
    for (int i = 0; i <= WIN_MAX_MENU; i++) many[i] = (struct win_menu_item){ 1, 0, 0, 0, 0, 0 };
    CHECK(menu_case(many, WIN_MAX_MENU, "", 0) == WIN_C_OK);
    CHECK(menu_case(many, WIN_MAX_MENU + 1, "", 0) == WIN_E_LIMIT);
    /* A count the tail can't hold. */
    union win_fixed f = { .menu = { .surface = 1, .count = 2 } };
    CHECK(tail_case(WIN_MENU, &f, many, 16) == WIN_E_FORMAT);
    f.menu.count = U32M;
    CHECK(tail_case(WIN_MENU, &f, many, 16) == WIN_E_LIMIT);

    /* The iterator, with the writer zeroing the lines' pads. */
    memcpy(b, good, sizeof b);
    for (int i = 0; i < 6; i++) b[i].pad = 0xffff;
    static uint8_t t[256];
    size_t n = menu(t, b, 6, strings, 14);
    union win_fixed m = { .menu = { .surface = 1, .count = 6 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_MENU, &m, (struct tail){ t, n }, 0) == WIN_C_OK);
    CHECK(read_all(0, REQ, pkt, w.len, 0, 0) == WIN_C_END);
    for (int i = 0; i < 6; i++) CHECK(peek(pkt + 24 + 16 * i + 14, 2) == 0);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, pkt, w.len, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && rec.f.menu.count == 6 && rec.f.menu.text_len == 14);
    struct win_menu_iter it = { 0, 0 };
    struct win_menu_item item;
    const char *s, *k, *p = strings;
    for (int i = 0; i < 6; i++) {
        if (win_menu_next(&rec, &it, &item, &s, &k) != 1) { CHECK(!"a line is missing"); break; }
        CHECK(item.id == good[i].id && item.flags == good[i].flags && item.depth == good[i].depth);
        CHECK(item.text_len == good[i].text_len && item.keys_len == good[i].keys_len);
        CHECK(memcmp(s, p, item.text_len) == 0);
        p += item.text_len;
        CHECK(memcmp(k, p, item.keys_len) == 0);
        p += item.keys_len;
    }
    CHECK(win_menu_next(&rec, &it, &item, &s, &k) == 0);
    struct win_rect rc;
    CHECK(!win_rect_get(&rec, 0, &rc));
}

static int types_case(const char *types, size_t n, uint32_t count_on_wire)
{
    /* The writer counts the types itself; a wrong count can only arrive. */
    union win_fixed f = { .offer_create = { .id = 1 } };
    struct win_writer w;
    static uint8_t out[WIN_PACKET_BYTES];
    win_writer_init(&w, out, sizeof out, REQ);
    int rc = put(&w, WIN_OFFER_CREATE, &f, (struct tail){ types, n }, 0);
    if (rc != WIN_C_OK) return rc;
    if (count_on_wire != U32M) poke(out + 12, 4, count_on_wire);
    return read_all(0, REQ, out, w.len, 0, 0) == WIN_C_END ? WIN_C_OK : WIN_E_FORMAT;
}

static void test_types(void)
{
    static const char two[] = "text/plain\0\xc3\xa9/x";
    CHECK(types_case(two, sizeof two, U32M) == WIN_C_OK);
    CHECK(types_case(two, sizeof two, 2) == WIN_C_OK);
    CHECK(types_case(two, sizeof two, 1) == WIN_E_FORMAT);
    CHECK(types_case(two, sizeof two, 3) == WIN_E_FORMAT);
    CHECK(types_case("", 0, U32M) == WIN_C_OK);
    CHECK(types_case("", 0, 1) == WIN_E_FORMAT);
    CHECK(types_case(two, sizeof two - 1, U32M) == WIN_E_FORMAT);   /* the last NUL is missing */
    CHECK(types_case("a", 1, U32M) == WIN_E_FORMAT);
    CHECK(types_case("\0", 1, U32M) == WIN_E_FORMAT);               /* empty */
    CHECK(types_case("a\0\0b\0", 5, U32M) == WIN_E_FORMAT);
    CHECK(types_case("a\0\x80\0", 4, U32M) == WIN_E_FORMAT);
    CHECK(types_case("a\0\xc3\0\xa9\0", 6, U32M) == WIN_E_FORMAT);  /* each alone */
    /* Each type up to WIN_MAX_NAME bytes. */
    static char big[WIN_MAX_TYPES + 2];
    memset(big, 'q', sizeof big);
    big[WIN_MAX_NAME] = 0;
    CHECK(types_case(big, WIN_MAX_NAME + 1, U32M) == WIN_C_OK);
    big[WIN_MAX_NAME] = 'q';
    big[WIN_MAX_NAME + 1] = 0;
    CHECK(types_case(big, WIN_MAX_NAME + 2, U32M) == WIN_E_LIMIT);
    /* Up to WIN_MAX_OFFER_TYPES of them. */
    for (int i = 0; i <= WIN_MAX_OFFER_TYPES; i++) { big[2 * i] = 't'; big[2 * i + 1] = 0; }
    CHECK(types_case(big, 2 * WIN_MAX_OFFER_TYPES, U32M) == WIN_C_OK);
    CHECK(types_case(big, 2 * WIN_MAX_OFFER_TYPES + 2, U32M) == WIN_E_LIMIT);
    /* And up to WIN_MAX_TYPES bytes together. */
    CHECK(types_case(types_max, WIN_MAX_TYPES, U32M) == WIN_C_OK);
    memcpy(big, types_max, WIN_MAX_TYPES);
    big[WIN_MAX_TYPES - 1] = 'y';
    big[WIN_MAX_TYPES] = 0;
    CHECK(types_case(big, WIN_MAX_TYPES + 1, U32M) == WIN_E_LIMIT);

    union win_fixed f = { .offer_create = { .id = SMIN, .actions = 5, .kind = WIN_OFFER_DRAG } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, EVT);
    CHECK(put(&w, WIN_OFFER, &f, (struct tail){ two, sizeof two }, 0) == WIN_C_OK);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, EVT, pkt, w.len, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && rec.f.offer_create.count == 2 &&
          rec.f.offer_create.types_len == sizeof two);
    uint32_t at = 0, len;
    const char *t;
    CHECK(win_type_next(&rec, &at, &t, &len) == 1 && len == 10 && strcmp(t, "text/plain") == 0);
    CHECK(win_type_next(&rec, &at, &t, &len) == 1 && len == 4 && strcmp(t, "\xc3\xa9/x") == 0);
    CHECK(win_type_next(&rec, &at, &t, &len) == 0);
    at = 1000;
    CHECK(win_type_next(&rec, &at, &t, &len) == 0);
}

/* A field counts only with its own bit of `what`: then a bad value is
 * refused, and without that bit the writer writes 0 and the reader insists. */
static void test_conditional_fields(void)
{
    static const struct { uint16_t op; uint8_t at; uint32_t bit, all, bad; } c[] = {
#define F(op, t, f, bit, all, bad) { op, offsetof(struct t, f), bit, all, (uint32_t)(bad) }
#define SET(f, bit, bad) F(WIN_WINDOW_SET, win_window_set, f, bit, WIN_SET_ALL, bad)
        SET(min_w, WIN_SET_MIN, -1), SET(min_h, WIN_SET_MIN, -1), SET(max_w, WIN_SET_MAX, -1),
        SET(max_h, WIN_SET_MAX, -1), SET(level, WIN_SET_LEVEL, 0), SET(opacity, WIN_SET_OPACITY, 65536),
        SET(frame, WIN_SET_FRAME, 0), SET(flags, WIN_SET_FLAGS, 1024),
#define PLACE(f, bit, bad) F(WIN_WINDOW_PLACE, win_window_place, f, bit, WIN_PLACE_ALL, bad)
        PLACE(r.x, WIN_PLACE_POS, C + 1), PLACE(r.y, WIN_PLACE_POS, C + 1), PLACE(r.w, WIN_PLACE_SIZE, -1),
        PLACE(r.h, WIN_PLACE_SIZE, -1),
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        const struct sample *s = sample_of(c[i].op);
        for (int with = 0; with < 2; with++) {
            union win_fixed f = s->hi;
            poke((uint8_t *)&f + 12, 4, with ? c[i].bit : c[i].all & ~c[i].bit);    /* `what` */
            poke((uint8_t *)&f + c[i].at, 4, c[i].bad);
            CHECK(tail_case(c[i].op, &f, 0, 0) == (with ? WIN_E_FORMAT : WIN_C_OK));
            if (with) continue;
            struct win_writer w;
            win_writer_init(&w, pkt, sizeof pkt, REQ);
            CHECK(put(&w, c[i].op, &f, (struct tail)NONE, 0) == WIN_C_OK && peek(pkt + c[i].at, 4) == 0);
            poke(pkt + c[i].at, 4, 1);
            CHECK(read_all(0, REQ, pkt, w.len, 0, 0) == WIN_E_FORMAT);
        }
    }
    /* A lock's rectangle counts only when it confines. */
    union win_fixed l = { .pointer_lock = { .surface = 1, .mode = WIN_LOCK_LOCK, .r = { 5, 5, 0, 0 } } };
    CHECK(tail_case(WIN_POINTER_LOCK, &l, 0, 0) == WIN_C_OK);
    l.pointer_lock.mode = WIN_LOCK_CONFINE;
    CHECK(tail_case(WIN_POINTER_LOCK, &l, 0, 0) == WIN_E_FORMAT);
}

/* HELLO alone is read before the versions are agreed. */
static void test_newer_hello(void)
{
    const struct sample *s = sample_of(WIN_HELLO);
    uint32_t len = encode(s, 1), extra = 200;       /* more than any struct here */
    memcpy(pkt2, pkt, s->size);
    memset(pkt2 + s->size, 0xff, extra);
    memcpy(pkt2 + s->size + extra, pkt + s->size, len - s->size);
    poke(pkt2 + 2, 2, s->size + extra);
    poke(pkt2 + 4, 4, len + extra);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, pkt2, len + extra, 0, 0);
    CHECK(win_next(&r, &rec) == WIN_C_OK && rec.wire_fixed == s->size + extra);
    CHECK(memcmp(&rec.f.hello.magic, pkt + 8, s->size - 8) == 0);
    CHECK(rec.tail_len == s->thi.n && memcmp(rec.tail, s->thi.p, s->thi.n) == 0);
    CHECK(win_next(&r, &rec) == WIN_C_END);
    poke(pkt2 + 8, 4, 0);                           /* what we know is still checked */
    CHECK(read_all(0, REQ, pkt2, len + extra, 0, 0) == WIN_E_FORMAT);
}

/* ATTACH without a buffer says nothing else. */
static void test_detach(void)
{
    static const uint8_t at[] = {
#define A(f) offsetof(struct win_attach, f)
        A(scale), A(src.x), A(src.y), A(src.w), A(src.h), A(dst_w), A(dst_h) };
    union win_fixed f = { .attach = { .surface = 1 } };
    CHECK(tail_case(WIN_ATTACH, &f, 0, 0) == WIN_C_OK);
    for (size_t i = 0; i < sizeof at; i++) {
        union win_fixed g = f;
        poke((uint8_t *)&g + at[i], 4, 1);
        CHECK(tail_case(WIN_ATTACH, &g, 0, 0) == WIN_E_FORMAT);
    }
    union win_fixed src = { .attach = { .surface = 1, .src = { 0, 0, 1, 1 } } };
    union win_fixed dst = { .attach = { .surface = 1, .dst_w = 1, .dst_h = 1 } };
    CHECK(tail_case(WIN_ATTACH, &src, 0, 0) == WIN_E_FORMAT && tail_case(WIN_ATTACH, &dst, 0, 0) == WIN_E_FORMAT);
    src.attach.buffer = dst.attach.buffer = 1;
    src.attach.scale = dst.attach.scale = WIN_SCALE_MIN;
    CHECK(tail_case(WIN_ATTACH, &src, 0, 0) == WIN_C_OK && tail_case(WIN_ATTACH, &dst, 0, 0) == WIN_C_OK);
}

static void test_memory_sizes(void)
{
    static const struct { uint32_t format, w, stride; int ok; } b[] = {
        { WIN_XRGB8888, 3, 12, 1 }, { WIN_XRGB8888, 3, 8, 0 }, { WIN_ARGB8888, 3, 12, 1 }, { WIN_ARGB8888, 3, 8, 0 },
        { WIN_A8, 5, 8, 1 }, { WIN_A8, 5, 4, 0 }, { WIN_A8, 4, 4, 1 }, { WIN_ARGB8888, WIN_MAX_DIM, 65536, 1 },
        { WIN_ARGB8888, WIN_MAX_DIM, 65532, 0 },
    };
    for (size_t i = 0; i < sizeof b / sizeof b[0]; i++) {
        union win_fixed f = { .buffer_create = { .id = 1, .pool = 1, .w = b[i].w, .h_px = 1, .stride = b[i].stride,
                                                 .format = b[i].format } };
        CHECK(tail_case(WIN_BUFFER_CREATE, &f, 0, 0) == (b[i].ok ? WIN_C_OK : WIN_E_FORMAT));
    }
    union win_fixed p = { .pool_create = { .id = 1 } };
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_POOL_CREATE, &p, (struct tail)NONE, 1) == WIN_E_FORMAT);
    p.pool_create.bytes = 1ull << 32;              /* only its upper half */
    CHECK(put(&w, WIN_POOL_CREATE, &p, (struct tail)NONE, 1) == WIN_C_OK);
}

/* Positions in a text fall between characters, a start before its end. */
static void test_text_positions(void)
{
    static const char s[] = "a\xc3\xa9" "b\xf0\x9f\x98\x80";   /* characters start at 0, 1, 3, 4; it ends at 8 */
    static const int inside[9] = { 0, 0, 1, 0, 0, 1, 1, 1, 0 };
    for (int a = 0; a <= 8; a++)
        for (int b = 0; b <= 8; b++) {
            int want = !inside[a] && !inside[b] && a <= b ? WIN_C_OK : WIN_E_FORMAT;
            union win_fixed t = { .text_state = { .surface = 1, .purpose = WIN_TEXT_PLAIN, .sel_start = (uint32_t)a,
                                                  .sel_end = (uint32_t)b } };
            CHECK(tail_case(WIN_TEXT_STATE, &t, s, 8) == want);
            union win_fixed p = { .text_preedit = { .surface = 1, .sel_start = a, .sel_end = b } };
            CHECK(tail_case(WIN_TEXT_PREEDIT, &p, s, 8) == want);
            struct win_segment sg = { (uint32_t)a, (uint32_t)b, WIN_SEG_PLAIN, 0 };
            CHECK(preedit_case(&sg, 1, s, 8) == want);
            /* With segments before the text, the selection still counts in the text. */
            static uint8_t t2[24];
            struct win_segment all = { 0, 8, WIN_SEG_PLAIN, 0 };
            memcpy(t2, &all, 16);
            memcpy(t2 + 16, s, 8);
            p.text_preedit.segments = 1;
            CHECK(tail_case(WIN_TEXT_PREEDIT, &p, t2, 24) == want);
        }
}

static void test_hello_flags(void)
{
    union win_fixed f = sample_of(WIN_HELLO)->lo;
    f.hello.flags = U32M;                      /* none is defined: they are not looked at */
    CHECK(tail_case(WIN_HELLO, &f, 0, 0) == WIN_C_OK);
}

/* A buffer of 0 takes a cursor image's other fields with it. */
static void test_no_cursor_image(void)
{
    static const uint8_t at[] = { offsetof(struct win_cursor_image, scale), offsetof(struct win_cursor_image, hot_x),
                                  offsetof(struct win_cursor_image, hot_y) };
    union win_fixed f = { .cursor_image = { .surface = 1 } };
    CHECK(tail_case(WIN_CURSOR_IMAGE, &f, 0, 0) == WIN_C_OK);
    for (size_t i = 0; i < sizeof at; i++) {
        union win_fixed g = f;
        poke((uint8_t *)&g + at[i], 4, WIN_SCALE_MIN);
        CHECK(tail_case(WIN_CURSOR_IMAGE, &g, 0, 0) == WIN_E_FORMAT);
    }
}

static void test_min_and_max(void)
{
    static const struct { int32_t min, max; int ok; } c[] = {
        { 10, 10, 1 }, { 10, 11, 1 }, { 11, 10, 0 }, { 11, 0, 1 }, { 0, 10, 1 }, { C, C - 1, 0 } };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++)
        for (int high = 0; high < 2; high++) {
            union win_fixed f = { .window_set = { .surface = 1, .what = WIN_SET_MIN | WIN_SET_MAX } };
            if (high) { f.window_set.min_h = c[i].min; f.window_set.max_h = c[i].max; }
            else { f.window_set.min_w = c[i].min; f.window_set.max_w = c[i].max; }
            CHECK(tail_case(WIN_WINDOW_SET, &f, 0, 0) == (c[i].ok ? WIN_C_OK : WIN_E_FORMAT));
        }
}

/* floor(u * scale / 65536 + 1/2): the n with n * 65536 <= u * scale + 32768 < (n + 1) * 65536. */
static void test_pixels(void)
{
    static const struct { int32_t u; uint32_t scale; int32_t px; } c[] = {
        { 0, 256, 0 }, { 127, 256, 0 }, { 128, 256, 1 }, { -128, 256, 0 }, { -129, 256, -1 }, { 384, 256, 2 },
        { -384, 256, -1 }, { -385, 256, -2 }, { 512, 320, 3 }, { -512, 320, -2 }, { 256, 128, 1 }, { -256, 128, 0 },
        { 2 * C, WIN_SCALE_MAX, 1 << 19 }, { -2 * C, WIN_SCALE_MAX, -(1 << 19) },
        { INT32_MAX, WIN_SCALE_MAX, 1 << 26 }, { INT32_MIN, WIN_SCALE_MAX, -(1 << 26) },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        CHECK(win_px(c[i].u, c[i].scale) == c[i].px);
        if (win_px(c[i].u, c[i].scale) != c[i].px)
            fprintf(stderr, "  px case %zu: %d\n", i, win_px(c[i].u, c[i].scale));
    }
    int bad = 0;
    for (uint32_t scale = WIN_SCALE_MIN; scale <= WIN_SCALE_MAX; scale += WIN_FX / 4)
        for (int32_t u = -3000; u <= 3000; u++) {
            long long n = win_px(u, scale), v = (long long)u * scale + 32768;
            bad += !(n * 65536 <= v && v < (n + 1) * 65536);
        }
    CHECK(bad == 0);
}

static void test_buffer_fits(void)
{
    const uint64_t top = (uint64_t)U32M * U32M;
    CHECK(win_buffer_fits(0, 4, 1, 4) && !win_buffer_fits(0, 4, 1, 3) && !win_buffer_fits(1, 4, 1, 4));
    CHECK(win_buffer_fits(64, 256, 16, 64 + 4096) && !win_buffer_fits(64, 256, 16, 63 + 4096));
    CHECK(win_buffer_fits(8, 0, 0, 8) && !win_buffer_fits(9, 0, 0, 8));
    CHECK(win_buffer_fits(0, U32M, U32M, top) && !win_buffer_fits(0, U32M, U32M, top - 1));
    CHECK(win_buffer_fits(U64M - top, U32M, U32M, U64M) && !win_buffer_fits(U64M - top + 1, U32M, U32M, U64M));
    CHECK(!win_buffer_fits(U64M - 10, 4096, 1, 100) && !win_buffer_fits(U64M, 1, 1, U64M));
    CHECK(win_buffer_fits(U64M, 0, 0, U64M));
}

/* A packet is read through before anything is done with it. */
static void test_check_packet(void)
{
    const struct sample *sync = sample_of(WIN_SYNC), *pool = sample_of(WIN_POOL_CREATE),
                        *commit = sample_of(WIN_COMMIT);
    struct win_writer w;
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    CHECK(put(&w, WIN_SYNC, &sync->lo, sync->tlo, 0) == WIN_C_OK);
    CHECK(put(&w, WIN_POOL_CREATE, &pool->lo, pool->tlo, 1) == WIN_C_OK);
    CHECK(put(&w, WIN_COMMIT, &commit->lo, commit->tlo, 0) == WIN_C_OK);
    struct win_reader r;
    struct win_record rec;
    win_reader_init(&r, REQ, pkt, w.len, some_fds, 1);
    CHECK(win_check_packet(&r) == WIN_C_OK);
    for (int i = 0; i < 3; i++) CHECK(win_next(&r, &rec) == WIN_C_OK);     /* still at the start */
    CHECK(win_next(&r, &rec) == WIN_C_END);
    /* The descriptors are counted: one short, one over. */
    for (unsigned nfds = 0; nfds <= 2; nfds += 2) {
        win_reader_init(&r, REQ, pkt, w.len, some_fds, nfds);
        CHECK(win_check_packet(&r) == WIN_E_FORMAT && win_next(&r, &rec) == WIN_E_FORMAT);
    }
    /* A broken last record: nothing is handed out. */
    poke(pkt + w.len - 8, 4, SMIN);
    win_reader_init(&r, REQ, pkt, w.len, some_fds, 1);
    CHECK(win_check_packet(&r) == WIN_E_ID && r.err_op == WIN_COMMIT && r.err_id == SMIN);
    CHECK(win_next(&r, &rec) == WIN_E_ID);
    win_reader_init(&r, REQ, pkt, 0, 0, 0);
    CHECK(win_check_packet(&r) == WIN_E_FORMAT);
}

/* ---- fuzz ---- */
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (uint32_t)((rng >> 16) % n);
}

static unsigned accepted, refused, records_seen;
static volatile unsigned sink;

static void touch(const void *p, size_t n)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) sink += b[i];
}

/* Read a packet; if all of it is accepted, writing the same records must give
 * the same bytes (without the zero bytes of a newer fixed part, and without
 * the events that were stepped over). */
static void fuzz_one(const uint8_t *src, size_t len, size_t nfds)
{
    static uint8_t out[WIN_PACKET_BYTES], want[WIN_PACKET_BYTES];
    uint8_t *h = malloc(len ? len : 1);
    memcpy(h, src, len);
    for (int dir = REQ; dir <= EVT; dir++) {
        struct win_reader r;
        struct win_record rec;
        struct win_writer w;
        win_reader_init(&r, dir, h, len, some_fds, nfds);
        win_writer_init(&w, out, sizeof out, dir);
        size_t wl = 0;
        int rc, good = 1;
        struct win_reader first = r;
        int verdict = win_check_packet(&first);
        CHECK(verdict != WIN_C_OK || (first.at == 0 && first.used == 0 && first.records == 0 && !first.err));
        while ((rc = win_next(&r, &rec)) == WIN_C_OK) {
            records_seen++;
            touch(rec.tail, rec.tail_len);
            struct win_rect rc_; struct win_glass g; struct win_area a; struct win_menu_item it;
            struct win_segment sg;
            for (uint32_t i = 0; win_rect_get(&rec, i, &rc_); i++) sink += (unsigned)rc_.w;
            for (uint32_t i = 0; win_glass_get(&rec, i, &g); i++) sink += g.variant;
            for (uint32_t i = 0; win_area_get(&rec, i, &a); i++) sink += a.kind;
            for (uint32_t i = 0; win_segment_get(&rec, i, &sg); i++) sink += sg.end;
            struct win_menu_iter mi = { 0, 0 };
            const char *s, *k;
            while (win_menu_next(&rec, &mi, &it, &s, &k)) { touch(s, it.text_len); touch(k, it.keys_len); }
            uint32_t ta = 0, tl;
            while (win_type_next(&rec, &ta, &s, &tl)) touch(s, tl + 1);
            if ((s = win_preedit_text(&rec, &tl))) touch(s, tl);

            uint32_t size = rec.wire_fixed + ((rec.tail_len + 7) & ~7u), fixed = rec.msg->now;
            const uint8_t *from = h + r.at - size;
            uint32_t body = size - rec.wire_fixed;
            memcpy(want + wl, from, fixed);
            memcpy(want + wl + fixed, from + rec.wire_fixed, body);
            poke(want + wl + 2, 2, fixed);
            poke(want + wl + 4, 4, fixed + body);
            wl += fixed + body;

            struct win_piece p = { rec.tail, rec.tail_len };
            if (win_put(&w, rec.op, &rec.f, &p, rec.tail_len ? 1 : 0, rec.fds, rec.nfds) != WIN_C_OK) good = 0;
        }
        CHECK(verdict == (rc == WIN_C_END ? WIN_C_OK : rc));
        CHECK(rc == WIN_C_END || (first.err == rc && first.err_op == r.err_op && first.err_id == r.err_id));
        if (rc == WIN_C_END) {
            accepted++;
            CHECK(good);
            CHECK(r.at == len && w.len == wl && memcmp(out, want, wl) == 0);
            CHECK(w.nfds == nfds && memcmp(w.fds, some_fds, nfds * 4) == 0);
        } else {
            refused++;
            CHECK(rc > 0 && rc < WIN_E_COUNT);
        }
    }
    free(h);
}

/* Small packets of every kind, for the mutator. */
#define CORPUS 256
#define CORPUS_BYTES 640
static struct { uint8_t b[CORPUS_BYTES]; uint32_t len, nfds; } corpus[CORPUS];
static unsigned ncorpus;

static void keep(const struct win_writer *w)
{
    if (w->len > CORPUS_BYTES || !w->len || ncorpus == CORPUS) return;
    memcpy(corpus[ncorpus].b, w->buf, w->len);
    corpus[ncorpus].len = w->len;
    corpus[ncorpus++].nfds = w->nfds;
}

static void make_corpus(void)
{
    struct win_writer w;
    for (size_t i = 0; i < NSAMPLES; i++)
        for (int hi = 0; hi < 2; hi++) {
            win_writer_init(&w, pkt, sizeof pkt, samples[i].dir);
            put(&w, samples[i].op, hi ? &samples[i].hi : &samples[i].lo, hi ? samples[i].thi : samples[i].tlo,
                samples[i].fds);
            keep(&w);
        }
    static const struct win_menu_item it[] = { { 3, WIN_MENU_SUBMENU, 0, 4, 0, 0 }, { 10, 0, 1, 4, 2, 0 },
                                               { 0, WIN_MENU_SEPARATOR, 1, 0, 0, 0 } };
    static uint8_t m[128];
    size_t mn = menu(m, it, 3, "FileOpen^O", 10);
    union win_fixed f = { .menu = { .surface = 1, .count = 3 } };
    win_writer_init(&w, pkt, sizeof pkt, REQ);
    put(&w, WIN_MENU, &f, (struct tail){ m, mn }, 0);
    keep(&w);
    union win_fixed of = { .offer_create = { .id = 1, .actions = 3 } };
    win_writer_reset(&w);
    put(&w, WIN_OFFER_CREATE, &of, (struct tail){ "text/plain\0a/b", 15 }, 0);
    keep(&w);
    union win_fixed gf = { .glass_set = { .surface = 1 } };
    win_writer_reset(&w);
    put(&w, WIN_GLASS, &gf, (struct tail){ glass_max, 96 }, 0);
    keep(&w);
    union win_fixed ts = { .text_state = { .surface = 1, .purpose = 1, .sel_start = 1, .sel_end = 4 } };
    win_writer_reset(&w);
    put(&w, WIN_TEXT_STATE, &ts, (struct tail){ "h\xc3\xa9llo \xf0\x9f\x98\x80", 11 }, 0);
    keep(&w);
    static const struct win_segment sg[2] = { { 0, 2, WIN_SEG_PLAIN, 0 }, { 3, 5, WIN_SEG_DONE, 0 } };
    memcpy(m, sg, 32);
    memcpy(m + 32, "kanji", 5);
    union win_fixed pe = { .text_preedit = { .surface = 1, .sel_start = 1, .sel_end = 4, .segments = 2 } };
    win_writer_init(&w, pkt, sizeof pkt, EVT);
    put(&w, WIN_TEXT_PREEDIT, &pe, (struct tail){ m, 37 }, 0);
    keep(&w);
    /* Several records, with descriptors among them. */
    for (int k = 0; k < 24; k++) {
        int dir = k & 1 ? EVT : REQ;
        win_writer_init(&w, pkt, CORPUS_BYTES, dir);
        for (int tries = 0; tries < 12; tries++) {
            const struct sample *s = &samples[rnd(NSAMPLES)];
            if (s->dir == dir && s->tlo.n < 64) put(&w, s->op, &s->lo, s->tlo, s->fds);
        }
        keep(&w);
    }
}

static uint32_t edge_value(void)
{
    static const uint32_t e[] = { 0, 1, 2, 3, 7, 8, 16, 24, 63, 64, 128, 256, 1024, 4000, 4001, 65535, 65536,
                                  C, C + 1, -C, -C - 1, PMAX, SMIN, U32M, WIN_MAGIC, 0xd800, 0x10ffff };
    return e[rnd(sizeof e / sizeof e[0])];
}

static void test_fuzz_mutated(void)
{
    static uint8_t b[2 * CORPUS_BYTES + 64];
    make_corpus();
    CHECK(ncorpus > 150);
    if (!ncorpus) return;
    accepted = refused = records_seen = 0;
    for (int i = 0; i < 300000; i++) {
        unsigned c = rnd(ncorpus);
        uint32_t len = corpus[c].len, nfds = corpus[c].nfds;
        memcpy(b, corpus[c].b, len);
        for (uint32_t n = 1 + rnd(4); n; n--) {
            switch (rnd(13)) {
            case 0: b[rnd(len)] ^= (uint8_t)(1u << rnd(8)); break;
            case 1: b[rnd(len)] = (uint8_t)rnd(256); break;
            case 2: case 3: case 4:
                if (len >= 4) { uint32_t v = edge_value(); memcpy(b + 4 * rnd(len / 4), &v, 4); }
                break;
            case 5:
                if (len >= 4) { uint32_t at = 4 * rnd(len / 4); poke(b + at, 4, peek(b + at, 4) + rnd(17) - 8); }
                break;
            case 6: len = 1 + rnd(len); break;
            case 7: {                          /* another packet after it */
                unsigned d = rnd(ncorpus);
                if (len + corpus[d].len <= sizeof b) {
                    memcpy(b + len, corpus[d].b, corpus[d].len);
                    len += corpus[d].len;
                    nfds += corpus[d].nfds;
                }
                break;
            }
            case 8: nfds = rnd(3) ? nfds + rnd(3) - 1 : rnd(18); if (nfds > 17) nfds = 17; break;
            case 9: {                          /* a newer peer's longer fixed part */
                uint16_t fixed;
                if (len >= 8 && len + 8 <= sizeof b && (memcpy(&fixed, b + 2, 2), fixed >= 8) && fixed <= len &&
                    peek(b + 4, 4) <= len) {
                    memmove(b + fixed + 8, b + fixed, len - fixed);
                    memset(b + fixed, 0, 8);
                    if (!rnd(8)) b[fixed + rnd(8)] = 1;
                    poke(b + 2, 2, fixed + 8u);
                    poke(b + 4, 4, peek(b + 4, 4) + 8);
                    len += 8;
                }
                break;
            }
            case 10: if (len + 16 <= sizeof b) len += (uint32_t)unknown(b + len, 0x9000, 8, 16); break;
            default: break;                    /* some stay as they were */
            }
        }
        fuzz_one(b, len, nfds);
    }
    printf("  mutated: 300000 packets, %u accepted, %u refused, %u records\n", accepted, refused, records_seen);
    CHECK(accepted > 30000 && refused > 30000);
}

static void test_fuzz_random(void)
{
    static uint8_t b[1024];
    accepted = refused = records_seen = 0;
    for (int i = 0; i < 300000; i++) {
        uint32_t len = 0, nfds = 0;
        if (i < 100000) {                      /* nothing but noise */
            len = rnd(128);
            for (uint32_t k = 0; k < len; k++) b[k] = (uint8_t)rnd(256);
            nfds = rnd(3);
        } else {                               /* a believable head, then noise */
            for (uint32_t n = 1 + rnd(3); n && win_table.n; n--) {
                const struct win_msg *m = &win_table.msg[rnd(win_table.n)];
                uint32_t tail = m->tail ? 8 * rnd(9) : 0, size = m->now + tail;
                if (len + size > sizeof b) break;
                for (uint32_t at = 8; at + 4 <= size; at += 4) {
                    uint32_t v = rnd(3) == 0 ? 0 : rnd(3) == 0 ? edge_value() : rnd(2) ? 1 + rnd(3) : SMIN + rnd(3);
                    if (at >= m->now && rnd(2)) v = 0x41414141u;
                    memcpy(b + len + at, &v, 4);
                }
                if (m->tail == WIN_TAIL_ARRAY && m->elem) poke(b + len + m->count_at, 4, tail / m->elem->size);
                if (m->tail == WIN_TAIL_TEXT) poke(b + len + m->len_at, 4, tail - (tail ? rnd(8) : 0));
                poke(b + len, 4, m->op | (uint32_t)m->now << 16);
                poke(b + len + 4, 4, size);
                len += size;
                nfds += m->fds;
            }
        }
        fuzz_one(b, len, nfds);
    }
    printf("  random: 300000 packets, %u accepted, %u refused, %u records\n", accepted, refused, records_seen);
    CHECK(accepted > 3000);
}

int main(void)
{
    make_tails();
    test_table_covers_the_header();
    test_round_trips();
    test_writer_fills_in();
    test_truncations();
    test_hand_written_violations();
    test_table_violations();
    test_older_and_newer_fixed_parts();
    test_head_and_packet_rules();
    test_unknown_events();
    test_order_in_a_packet();
    test_descriptors();
    test_full_packets();
    test_text_tails();
    test_segments();
    test_array_tails();
    test_menus();
    test_types();
    test_newer_hello();
    test_detach();
    test_memory_sizes();
    test_text_positions();
    test_hello_flags();
    test_no_cursor_image();
    test_min_and_max();
    test_pixels();
    test_buffer_fits();
    test_check_packet();
    test_conditional_fields();
    test_fuzz_mutated();
    test_fuzz_random();
    CHECK_DONE("win_codec");
}
