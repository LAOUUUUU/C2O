/* The pointer and the keyboard (ws.h, seat.h): what the devices say, and which
 * program hears of it.
 *
 *   the pointer   the window under it. While a button is held: the one it was
 *                 pressed on (hold), wherever the pointer is. POINTER_CAPTURE keeps
 *                 it for a window without a button. A grab is the server's own:
 *                 then no program has it, or only a popup's
 *   the keyboard  the window with the focus, nobody else
 *
 * A program is told only of what is its own. Moves are looked at once a turn, or
 * when something happens at a place; so a turn costs one look at the windows,
 * however many moves there were.
 *
 * The devices' events are taken in the order in which they happened, whichever device they
 * are from: a click says where the next key goes.
 *
 * A program must not learn when somebody types elsewhere. So it is told a time of the pointer's
 * alone, never the last event's; and everything there is to tell goes out in the turn that made it so: what is
 * left for later comes with the next wake-up, and that may be a key (test_ws_quiet.c).
 *
 * What is down is kept for each device. One that is gone or lost events has nothing
 * down any more: a key could else stay down for ever. Our own code. */
#include "pace.h"
#include "seat.h"

static int bit(const uint8_t *m, uint32_t n) { return m[n / 8] >> n % 8 & 1; }
static void set_bit(uint8_t *m, uint32_t n, int on) { m[n / 8] = (uint8_t)((m[n / 8] & ~(1u << n % 8)) | (unsigned)on << n % 8); }

static int is_down(const struct seat *t, uint32_t code) {
    for (int i = 0; i < t->ndev; i++)
        if (bit(t->dev[i].held, code)) return 1;
    return 0;
}

/* ---- places ---- */
static int32_t limited(int64_t v, int64_t most) { return (int32_t)(v > most ? most : v < -most ? -most : v); }
/* Pixels from a window's corner, in its units. */
static int32_t to_units(const struct ws *w, int64_t px) {
    int64_t n = px * WIN_FX * WIN_FX, k = w->scene.scale;
    return limited(n >= 0 ? n / k : -((k - 1 - n) / k), WIN_FX_MAX);
}
/* px and py hold also for a window that shows nothing now. */
static int32_t on_window_x(const struct ws *w, const struct ws_surface *s) { return to_units(w, (int64_t)w->seat->x - s->px); }
static int32_t on_window_y(const struct ws *w, const struct ws_surface *s) { return to_units(w, (int64_t)w->seat->y - s->py); }

/* ---- what programs are sent ---- */
/* c got a press or a key: it may ask for something because of it. */
static void remember(struct ws *w, struct ws_client *c, uint32_t serial) {
    struct seat_client *o = c->seat_own;
    if (!o) {
        if (!(o = session_room(w, c, sizeof *o, 0, 0))) return;
        *o = (struct seat_client){ 0 };
        c->seat_own = o;
    }
    o->did[o->next % SEAT_RECENT].serial = serial;
    o->did[o->next++ % SEAT_RECENT].time = w->now;
    o->act = w->seat->acts;
    o->press = w->seat->presses;
}

/* The modifiers, for a program that has the keyboard: they say when somebody types, and
 * something of what. */
static uint32_t mods_for(const struct seat *t, const struct ws_client *c) { return t->focus && t->focus->client == c ? t->mods : 0; }

/* x, y: on s. LEAVE has the last place it was told: where the pointer is now is none of its business. */
static void put_pointer(struct ws *w, struct ws_surface *s, uint32_t what, int32_t x, int32_t y, uint64_t time) {
    struct win_pointer e = { .surface = s->id, .serial = session_serial(s->client), .time = time, .what = what,
                             .buttons = w->seat->buttons, .x = x, .y = y };
    out_put(w, s->client, WIN_POINTER, &e, 0, 0, -1);
}

static void put_button(struct ws *w, struct ws_surface *s, uint32_t button, int down, uint64_t time) {
    struct seat *t = w->seat;
    struct win_button e = { .surface = s->id, .serial = session_serial(s->client), .time = time, .button = button,
                            .down = (uint32_t)down, .clicks = t->click.n && t->click.button == button ? t->click.n : 1, .mods = down ? t->mods : mods_for(t, s->client),
                            .x = on_window_x(w, s), .y = on_window_y(w, s) };
    if (down) {
        t->press[button].c = s->client;
        t->press[button].serial = e.serial;
        remember(w, s->client, e.serial);
    }
    out_put(w, s->client, WIN_BUTTON, &e, 0, 0, -1);
}

static void put_key(struct ws *w, uint32_t code, uint32_t state, uint64_t time) {
    struct seat *t = w->seat;
    struct ws_client *c = t->focus->client;
    struct keymap_key k = keymap_us(code, t->mods);
    struct win_key e = { .surface = t->focus->id, .serial = session_serial(c), .time = time, .code = code, .state = state,
                         .mods = t->mods, .sym = k.sym, .sym_shift = k.sym_shift, .sym_latin = k.sym };
    char text = (char)k.types;
    e.text_len = state != WIN_KEY_UP && k.types;
    if (state == WIN_KEY_DOWN) remember(w, c, e.serial);
    out_put(w, c, WIN_KEY, &e, &text, e.text_len, -1);
}

static void lost(struct ws *w, struct ws_surface *s) {
    struct win_id e = { .id = s->id };
    out_put(w, s->client, WIN_CAPTURE_LOST, &e, 0, 0, -1);
}

/* ---- who has the pointer ---- */
/* s, or the popup it is on, is `to`. */
static int is_on(const struct ws_surface *s, const struct ws_surface *to) {
    for (; s; s = s->parent) {
        if (s == to) return 1;
        if (s->role == WIN_ROLE_WINDOW) return 0;       /* its parent is its owner */
    }
    return 0;
}

static int grab_is_ours(const struct seat *t) { return t->grabbed && !t->grab.to; }

/* f, at whose part the pointer is, or who else has the pointer now. */
static struct ws_surface *whose(const struct seat *t, struct ws_surface *f, uint32_t part) {
    if (part != WS_ON_CONTENT) f = 0;
    if (t->grabbed) return t->grab.to && is_on(f, t->grab.to) ? f : 0;
    if (t->pressed) return t->hold;
    return t->capture ? t->capture : f;
}

static int is_control(uint32_t part) { return part >= WS_ON_CLOSE && part <= WS_ON_FILL; }

/* For whoever draws frames. While the pointer is somebody's, it is on nothing else. */
static void point(struct ws *w, struct ws_surface *f, uint32_t part) {
    struct seat *t = w->seat;
    int down = 0;
    if (t->pressed) {
        down = f && t->left.f == f && t->left.part == part;
        if (!down) f = 0;
    } else if (t->grabbed || t->capture) f = 0;
    if (!f) part = WS_ON_NOTHING;
    struct ws_surface *old = w->scene.pointed.f;
    uint32_t was = w->scene.pointed.part;
    if (old == f && was == part && w->scene.pointed.down == down) return;
    if (old && is_control(was)) scene_damage(&w->scene, old->whole);
    if (f && is_control(part)) scene_damage(&w->scene, f->whole);
    w->scene.pointed.f = f;
    w->scene.pointed.part = part;
    w->scene.pointed.down = down;
}

/* The edge or corner a frame is resized by. */
static uint32_t edge_cursor(uint32_t part) {
    if (part < WS_ON_EDGE) return WIN_CUR_ARROW;
    uint32_t e = part & WIN_EDGES;
    int side = (e & (WIN_EDGE_LEFT | WIN_EDGE_RIGHT)) != 0, end = (e & (WIN_EDGE_TOP | WIN_EDGE_BOTTOM)) != 0;
    if (side && end) return !(e & WIN_EDGE_LEFT) == !(e & WIN_EDGE_TOP) ? WIN_CUR_SIZE_DOWN : WIN_CUR_SIZE_UP;
    return side ? WIN_CUR_SIZE_H : end ? WIN_CUR_SIZE_V : WIN_CUR_ARROW;
}

/* Tells who has the pointer where it is, and who had it that it has gone. time: when what
 * led to that happened.
 * Returns what is at its place, whoever has it. */
static struct ws_surface *look(struct ws *w, uint32_t *part, uint64_t time) {
    struct seat *t = w->seat;
    *part = WS_ON_NOTHING;
    t->at = 0;
    if (!t->seen) return 0;
    struct ws_surface *f = scene_at(&w->scene, t->x, t->y, part), *s = whose(t, f, *part);
    if (t->on && t->on != s) put_pointer(w, t->on, WIN_PTR_LEAVE, t->on_x, t->on_y, time);
    if (s) {
        int32_t x = on_window_x(w, s), y = on_window_y(w, s);
        if (t->on != s) put_pointer(w, s, WIN_PTR_ENTER, x, y, time);
        else if (x != t->on_x || y != t->on_y) put_pointer(w, s, WIN_PTR_MOVE, x, y, time);
        t->on_x = x;
        t->on_y = y;
    }
    t->on = s;
    point(w, f, *part);
    return f;
}

/* Whoever had the pointer beyond what lies under it loses it. */
static void take_away(struct ws *w) {
    struct seat *t = w->seat;
    struct ws_surface *s = t->pressed ? t->hold : 0, *c = t->capture;
    t->hold = t->capture = 0;
    t->stale = 1;
    for (uint32_t b = 0; b < WIN_BTN_COUNT; b++) t->press[b].c = 0;
    if (s) lost(w, s);
    if (c && c != s) lost(w, c);
}

/* ---- the calls of the other parts ---- */
void seat_grab(struct ws *w, const struct ws_grab *g) {
    struct seat *t = w->seat;
    struct ws_grab old = t->grab, new = *g;     /* g may be the one there is */
    int had = t->grabbed;
    take_away(w);
    t->grab = new;
    t->grabbed = 1;
    t->grab_x = -1;                             /* it hasn't been told where the pointer is */
    t->stale = 1;
    if (had && old.end) old.end(w, old.u, 1);   /* the last thing: it may do anything */
}

/* The server's own grab hears of every place, the last one too. */
static void follow(struct ws *w) {
    struct seat *t = w->seat;
    if (!grab_is_ours(t) || !t->grab.move || (t->grab_x == t->x && t->grab_y == t->y)) return;
    t->grab_x = t->x;
    t->grab_y = t->y;
    t->grab.move(w, t->grab.u, t->x, t->y);
}

static void ungrab(struct seat *t) {
    t->grab = (struct ws_grab){ 0 };
    t->grabbed = 0;
    t->stale = 1;
}

void seat_release(struct ws *w, const void *u) {
    if (w->seat->grabbed && w->seat->grab.u == u) ungrab(w->seat);
}

int seat_held(const struct ws *w, const struct ws_client *c, uint32_t serial) {
    for (uint32_t b = 1; b < WIN_BTN_COUNT; b++)
        if (serial && w->seat->press[b].c == c && w->seat->press[b].serial == serial) return 1;
    return 0;
}

/* c got this press or key (serial 0: any) a short while ago. */
static int is_new(const struct ws *w, const struct seat_client *o, uint32_t serial) {
    for (uint32_t i = 0; i < SEAT_RECENT && i < o->next; i++)
        if ((!serial || o->did[i].serial == serial) && w->now - o->did[i].time < SEAT_RECENT_NS) return 1;
    return 0;
}

/* Not once the user has gone on to something else. */
int seat_recent(const struct ws *w, const struct ws_client *c, uint32_t serial) {
    const struct seat_client *o = c->seat_own;
    return o && o->act == w->seat->acts && is_new(w, o, serial);
}

struct ws_surface *seat_focused(const struct ws *w) { return w->seat->focus; }

void seat_focus(struct ws *w, struct ws_surface *s) {
    struct seat *t = w->seat;
    struct ws_surface *old = t->focus;
    if (s == old) return;
    /* It counts every key as up. Those still down stay unknown to the next one. */
    __builtin_memset(t->told, 0, sizeof t->told);
    t->repeat = 0;
    t->focus = s;
    t->told_mods = t->mods;
    t->stale = 1;
    for (int in = 0; in < 2; in++) {
        struct ws_surface *k = in ? s : old;
        if (!k) continue;
        struct win_focus e = { .surface = k->id, .serial = session_serial(k->client), .in = (uint32_t)in, .mods = in ? t->mods : 0 };
        out_put(w, k->client, WIN_FOCUS, &e, 0, 0, -1);
    }
}

/* ---- the pointer's devices ---- */
/* How many quick presses in a row this is, on what is at the pointer. */
static uint32_t count_clicks(struct ws *w, const struct ws_surface *s, uint32_t button, uint64_t time) {
    struct seat *t = w->seat;
    int64_t near = win_px(SEAT_NEAR * WIN_FX, w->scene.scale), dx = (int64_t)t->x - t->click.x, dy = (int64_t)t->y - t->click.y;
    int again = t->click.n && t->click.s == s && t->click.button == button && time - t->click.time <= w->settings.double_ms * 1000000ull &&
                dx <= near && dx >= -near && dy <= near && dy >= -near;
    uint32_t n = again && t->click.n < ~0u ? t->click.n + 1 : 1;
    t->click.s = s;
    t->click.button = button;
    t->click.n = n;
    t->click.time = time;
    t->click.x = t->x;
    t->click.y = t->y;
    return n;
}

/* Something the user does where the pointer is: what is there. On anything that isn't the
 * program's it ends a capture: a program can't keep the user from the other windows. */
static struct ws_surface *look_here(struct ws *w, uint32_t *part, uint64_t time) {
    struct seat *t = w->seat;
    struct ws_surface *f = look(w, part, time);
    if (t->pressed || !t->capture || (f && *part == WS_ON_CONTENT && f->client == t->capture->client)) return f;
    take_away(w);
    return look(w, part, time);
}

static void press(struct ws *w, uint32_t button, uint64_t time) {
    struct seat *t = w->seat;
    uint32_t part;
    struct ws_surface *f = look_here(w, &part, time);
    t->acts++;
    t->presses++;
    t->buttons |= 1u << button;
    if (grab_is_ours(t)) return;
    struct ws_press p = { f, part, button, count_clicks(w, f, button, time), t->mods, t->x, t->y };
    if (t->pressed && !t->grabbed) {            /* one more button, beside the one that is held */
        if (t->hold) put_button(w, t->hold, button, 1, time);
        return;
    }
    t->pressed = 1;
    t->hold = 0;                                /* nobody's until the other parts have been asked */
    if (button == WIN_BTN_LEFT && f && part != WS_ON_CONTENT) t->left.f = f, t->left.part = part;
    if (ws_pressed(w, &p) || grab_is_ours(t)) return;
    /* They may have changed what is there. */
    t->pressed = 0;
    look(w, &part, time);
    t->pressed = 1;
    t->hold = t->on;
    if (t->hold) put_button(w, t->hold, button, 1, time);
}

/* The button is up, or counts as up. */
static void unpress(struct ws *w, uint32_t button, uint64_t time) {
    struct seat *t = w->seat;
    uint32_t part;
    follow(w);
    look(w, &part, time);
    t->buttons &= ~(1u << button);
    /* Who heard of the press hears of its end, and nobody else. While a popup has the
     * pointer: whichever of its popups is there, as it may have opened under a held
     * button. */
    struct ws_surface *s = t->grabbed && t->on ? t->on : t->press[button].c ? t->hold : 0;
    if (s) put_button(w, s, button, 0, time);
    t->press[button].c = 0;
    if (button == WIN_BTN_LEFT) t->left.f = 0;
    t->stale = 1;
    if (t->buttons) return;
    t->pressed = 0;
    t->hold = 0;
    if (!grab_is_ours(t)) return;
    struct ws_grab g = t->grab;
    ungrab(t);
    if (g.end) g.end(w, g.u, 0);
}

static void scroll(struct ws *w, const int32_t steps[2], uint64_t time) {
    struct seat *t = w->seat;
    uint32_t part;
    look_here(w, &part, time);
    if (!t->on) return;
    /* A wheel turned away from the hand: up, and up is negative. */
    struct win_scroll e = { .surface = t->on->id, .serial = session_serial(t->on->client), .time = time,
                            .phase = WIN_SCROLL_WHEEL, .mods = mods_for(t, t->on->client), .steps_x = steps[0], .steps_y = -steps[1] };
    e.dx = e.steps_x * SEAT_NOTCH * WIN_FX / 120;
    e.dy = e.steps_y * SEAT_NOTCH * WIN_FX / 120;
    out_put(w, t->on->client, WIN_SCROLL, &e, 0, 0, -1);
}

static void forget_moves(struct seat_device *d) {
    d->dx = d->dy = 0;
    d->ax = d->ay = -1;
    d->wheel[0] = d->wheel[1] = d->fine[0] = d->fine[1] = 0;
}

static int32_t inside(int64_t v, int32_t size) { return v < 0 ? 0 : v >= size ? size - 1 : (int32_t)v; }

/* What the device moved so far happens now. */
static void move(struct ws *w, struct seat_device *d, uint64_t time) {
    struct seat *t = w->seat;
    int64_t x = (int64_t)t->x + d->dx, y = (int64_t)t->y + d->dy;
    if (d->ax >= 0) x = ((int64_t)d->ax * w->scene.w + 32768) >> 16;
    if (d->ay >= 0) y = ((int64_t)d->ay * w->scene.h + 32768) >> 16;
    int any = d->dx || d->dy || d->ax >= 0 || d->ay >= 0;
    d->dx = d->dy = 0;
    d->ax = d->ay = -1;
    if (!any) return;
    x = inside(x, w->scene.w);
    y = inside(y, w->scene.h);
    if (t->seen && x == t->x && y == t->y) return;
    t->seen = 1;
    t->x = (int32_t)x;
    t->y = (int32_t)y;
    t->stale = 1;
    t->at = time;
    if (!t->moved) t->moved = time;
}

/* The end of one report. A device that has both counts of a wheel says the same with
 * each: the fine one counts. */
#define MOST_STEPS (120 * 100)                 /* in one report: more is nonsense */
static void synced(struct ws *w, struct seat_device *d, uint64_t time) {
    int32_t steps[2];
    move(w, d, time);
    for (int i = 0; i < 2; i++) steps[i] = limited(d->fine[i] ? d->fine[i] : (int64_t)d->wheel[i] * 120, MOST_STEPS);
    forget_moves(d);
    if (steps[0] || steps[1]) scroll(w, steps, time);
}

/* ---- the keyboard's ---- */
static uint32_t mods_now(const struct seat *t) {
    uint32_t m = t->mods & (WIN_MOD_CAPS | WIN_MOD_NUM);
    for (uint32_t code = 0; code < KEY_NOT_FROM; code++)
        if (keymap_mod(code) && is_down(t, code)) m |= keymap_mod(code);
    return m;
}

static int is_lock(uint32_t code) { return code == KEY_CAPS || code == KEY_NUM || code == 70; }

/* Ctrl, Alt and Backspace held for a second end the desktop, whatever programs do.
 * For now: the last word on which keys do it is G9.9's. Backspace has to
 * come last, and no program hears of that one. */
static int leaving(const struct seat *t) {
    return (t->mods & WIN_MOD_CTRL) && (t->mods & WIN_MOD_ALT) && is_down(t, KEY_BACKSPACE);
}

static void tell_mods(struct ws *w) {
    struct seat *t = w->seat;
    t->stale = 1;
    if (!t->focus || t->mods == t->told_mods) return;
    struct win_modifiers e = { .surface = t->focus->id, .serial = session_serial(t->focus->client), .mods = t->mods };
    t->told_mods = t->mods;
    out_put(w, t->focus->client, WIN_MODIFIERS, &e, 0, 0, -1);
}

static void key(struct ws *w, uint32_t code, int down, uint64_t time) {
    struct seat *t = w->seat;
    t->mods = mods_now(t);
    t->acts += (uint32_t)down;
    if (down && code == KEY_BACKSPACE && leaving(t)) {
        t->leave_at = w->now + SEAT_LEAVE_NS;
        t->repeat = 0;
        return;
    }
    if (!leaving(t)) t->leave_at = 0;
    if (!down && t->repeat == code) t->repeat = 0;
    if (t->focus && (down || bit(t->told, code))) {
        put_key(w, code, down ? WIN_KEY_DOWN : WIN_KEY_UP, time);
        set_bit(t->told, code, down);
        if (down && !keymap_mod(code) && !is_lock(code) && w->settings.repeat_ms) {
            t->repeat = code;
            t->repeat_at = w->now + w->settings.repeat_delay_ms * 1000000ull;
        }
    }
    tell_mods(w);
}

/* A key or button of this device went down or up. */
static void changed(struct ws *w, struct seat_device *d, uint32_t code, int down, uint64_t time) {
    struct seat *t = w->seat;
    int was = is_down(t, code);
    set_bit(d->held, code, down);
    if (is_down(t, code) == was) return;        /* another one holds it too, or it says nothing new */
    if (code < KEY_NOT_FROM || code >= KEY_NOT_TO) {
        key(w, code, down, time);
        return;
    }
    move(w, d, time);                           /* so far: the press is where the pointer is by now */
    if (down) press(w, code - BTN_FIRST + WIN_BTN_LEFT, time);
    else unpress(w, code - BTN_FIRST + WIN_BTN_LEFT, time);
}

/* Nothing of this device is down any more, as far as we know. */
static void let_go(struct ws *w, struct seat_device *d, uint64_t time) {
    forget_moves(d);
    for (uint32_t code = 0; code < KEY_CODES; code++)
        if (bit(d->held, code)) changed(w, d, code, 0, time);
}

/* The kernel counts a press of a lock key when it comes, whichever keyboard it is on and
 * whether the key is held elsewhere or repeats. So do we, when we read it. */
static void lock_key(struct seat *t, const struct seat_device *d, uint32_t code) {
    if (!(d->kind & WS_DEV_KEYS) || (code != KEY_CAPS && code != KEY_NUM)) return;
    t->mods ^= code == KEY_CAPS ? WIN_MOD_CAPS : WIN_MOD_NUM;
    t->ask = 1;                                 /* to be sure */
}

static int32_t plus(int32_t a, int32_t b) { return limited((int64_t)a + b, 1 << 24); }

static void event(struct ws *w, struct seat_device *d, const struct ws_input *e) {
    struct seat *t = w->seat;
    switch (e->type) {
    case 0:
        if (e->dropped) {
            let_go(w, d, e->time);
            t->ask = 1;                         /* a lock key may have been among them */
        } else synced(w, d, e->time);
        break;
    case 1:                                     /* 2 is the device's own repeat: ours is the same for all of them */
        if (e->value != 0 && e->value != 1) break;
        if (e->value) lock_key(t, d, e->code);
        if (e->code < KEY_NOT_FROM || (e->code >= KEY_NOT_TO && e->code < KEY_CODES) || (uint32_t)(e->code - BTN_FIRST) < BTN_CODES)
            changed(w, d, e->code, e->value, e->time);
        tell_mods(w);
        break;
    case 2:
        if (e->code == 0) d->dx = plus(d->dx, e->value);
        if (e->code == 1) d->dy = plus(d->dy, e->value);
        if (e->code == 6) d->wheel[0] = plus(d->wheel[0], e->value);
        if (e->code == 8) d->wheel[1] = plus(d->wheel[1], e->value);
        if (e->code == 12) d->fine[0] = plus(d->fine[0], e->value);
        if (e->code == 11) d->fine[1] = plus(d->fine[1], e->value);
        break;
    case 3:
        if (e->value < 0 || e->value > 65535) break;
        if (e->code == 0) d->ax = e->value;
        if (e->code == 1) d->ay = e->value;
        break;
    }
}

/* ---- the turn ---- */
int seat_open(struct ws *w, struct seat *s) {
    int32_t fds[WS_MAX_INPUTS];
    __builtin_memset(s, 0, sizeof *s);
    w->seat = s;
    int n = w->sys->inputs ? w->sys->inputs(w->sys->u, fds, WS_MAX_INPUTS) : 0;
    if (n < 0) return WS_BAD;
    s->ndev = n;
    for (int i = 0; i < s->ndev; i++) {
        s->dev[i].fd = fds[i];
        s->dev[i].kind = w->sys->device ? w->sys->device(w->sys->u, fds[i]) & (WS_DEV_KEYS | WS_DEV_POINTER) : 0;
        forget_moves(&s->dev[i]);
    }
    s->x = w->scene.w / 2;                      /* where a mouse starts from */
    s->y = w->scene.h / 2;
    s->ask = 1;
    w->scene.cursor = (struct ws_paint){ .draw = cursor_draw, .u = &s->cursor };
    return WS_OK;
}

int seat_present(const struct ws *w) { return w->seat->ndev > 0; }
static int is_there(const struct seat *t, uint32_t kind) {
    for (int i = 0; i < t->ndev; i++)
        if (t->dev[i].fd >= 0 && (t->dev[i].kind & kind)) return 1;
    return 0;
}
int seat_pointer(const struct ws *w) { return is_there(w->seat, WS_DEV_POINTER); }

int seat_wait(const struct ws *w, struct ws_wait *it) {
    int n = 0;
    for (int i = 0; i < w->seat->ndev; i++)
        if (w->seat->dev[i].fd >= 0) it[n++] = (struct ws_wait){ w->seat->dev[i].fd, WS_READ, 0 };
    return n;
}

/* A device that can't be read any more. The others go on; but without a keyboard there would
 * be no way out: then the desktop ends, and the console has what is left. */
static void unplugged(struct ws *w, struct seat_device *d) {
    struct seat *t = w->seat;
    d->fd = -1;
    let_go(w, d, w->now);
    t->stale = 1;
    if ((d->kind & WS_DEV_KEYS) && !is_there(t, WS_DEV_KEYS)) w->stop = WS_BAD;
}

/* Reads what d has, if all that was read of it has happened. There is no more only when a read gives
 * nothing: the kernel may give fewer than asked for, and what is left would come after later events of other
 * devices. A device may never stop: what it has beyond so many rounds waits for the next turn. */
static void refill(struct ws *w, struct seat_device *d) {
    if (d->fd < 0 || d->dry || d->at < d->n) return;
    int n = w->sys->input(w->sys->u, d->fd, d->ev, SEAT_AT_ONCE);
    d->at = d->sure = 0;
    d->n = (uint16_t)(n > 0 ? n : 0);
    d->dry = n <= 0 || ++d->rounds >= SEAT_ROUNDS;
    if (n < 0) unplugged(w, d);
}

/* Whose event is next: the earliest there is; of two at the same time the earlier device's.
 * What came after this turn's beginning isn't taken before the next one: a device that was read before
 * may have had something in between that isn't known yet. */
static struct seat_device *earliest(struct ws *w) {
    struct seat *t = w->seat;
    struct seat_device *best = 0;
    for (struct seat_device *d = t->dev; d < t->dev + t->ndev; d++) {
        refill(w, d);
        if (d->at < d->n && (d->at < d->sure || d->ev[d->at].time <= w->now) && (!best || d->ev[d->at].time < best->ev[best->at].time)) best = d;
    }
    return best;
}

static int is_left(const struct seat *t) {      /* something was read that is for the next turn */
    for (int i = 0; i < t->ndev; i++)
        if (t->dev[i].at < t->dev[i].n) return 1;
    return 0;
}

/* The lights as the kernel has them count presses that we haven't read yet. So they are only
 * good if there is nothing to read after they were looked up. If there is, the next turn tries again. */
static void ask_lights(struct ws *w) {
    struct seat *t = w->seat;
    uint32_t v = 0;
    if (!t->ask) return;
    for (int i = 0; i < t->ndev && !(v & WS_DEV_KEYS); i++)
        if (w->sys->device && t->dev[i].fd >= 0) v = w->sys->device(w->sys->u, t->dev[i].fd);
    for (int i = 0; i < t->ndev; i++) {
        t->dev[i].dry = 0;
        refill(w, &t->dev[i]);
    }
    if (is_left(t)) return;
    t->ask = 0;
    if (!(v & WS_DEV_KEYS)) return;             /* no keyboard to ask */
    t->mods = (t->mods & ~(WIN_MOD_CAPS | WIN_MOD_NUM)) | (v & WS_DEV_CAPS ? WIN_MOD_CAPS : 0) | (v & WS_DEV_NUM ? WIN_MOD_NUM : 0);
    tell_mods(w);
}

void seat_input(struct ws *w) {
    struct seat *t = w->seat;
    int behind = t->focus && out_waits(t->focus->client);     /* from before: it doesn't read */
    for (struct seat_device *d = t->dev; d < t->dev + t->ndev; d++) d->sure = d->n, d->rounds = 0, d->dry = 0;
    for (struct seat_device *d; (d = earliest(w));) event(w, d, &d->ev[d->at++]);
    ask_lights(w);
    if (t->leave_at && w->now >= t->leave_at) w->stop = SEAT_LEFT;
    /* One at most, however late we are. A program that hasn't taken what there is gets
     * no more: a held key would fill its queue, and end it. */
    if (t->repeat && w->now >= t->repeat_at) {
        if (!behind) put_key(w, t->repeat, WIN_KEY_REPEAT, w->now);
        t->repeat_at = w->now + w->settings.repeat_ms * 1000000ull;
    }
}

uint64_t seat_deadline(const struct ws *w) {
    const struct seat *t = w->seat;
    if (is_left(t)) return 0;
    uint64_t a = t->leave_at ? t->leave_at : WS_NEVER, b = t->repeat ? t->repeat_at : WS_NEVER;
    return a < b ? a : b;
}

/* POINTER_CAPTURE: for the program that has the pointer now, and only if the user just
 * did something with it, and pressed on nothing else since. That something was typed elsewhere doesn't refuse
 * it: the program would find out. */
static int may_capture(const struct ws *w, const struct ws_client *c, uint32_t serial) {
    const struct seat_client *o = c->seat_own;
    return seat_held(w, c, serial) || (serial && o && o->press == w->seat->presses && is_new(w, o, serial));
}
static void captured(struct ws *w, struct ws_surface *s, const struct win_serial_req *q) {
    struct seat *t = w->seat;
    t->stale = 1;
    if (!q->on) {
        if (t->capture == s) t->capture = 0;
    } else if (!t->grabbed && t->on && t->on->client == s->client && s->role == WIN_ROLE_WINDOW &&
               scene_there(&w->scene, s) && may_capture(w, s->client, q->serial)) {
        t->capture = s;
    }
}

/* s goes: nothing of it may stay here. It isn't told: its id names nothing now. */
static void gone(struct ws *w, struct ws_surface *s) {
    struct seat *t = w->seat;
    if (t->focus == s) {
        __builtin_memset(t->told, 0, sizeof t->told);
        t->focus = 0;
        t->repeat = 0;
    }
    if (t->on == s) t->on = 0;
    if (t->capture == s) t->capture = 0;
    if (t->hold == s) {                         /* the button is still held: nobody's until it is up */
        t->hold = 0;
        for (uint32_t b = 0; b < WIN_BTN_COUNT; b++) t->press[b].c = 0;
    }
    if (t->left.f == s) t->left.f = 0;
    if (t->click.s == s) t->click.n = 0;
    if (t->grabbed && t->grab.to == s) ungrab(t);
    if (w->scene.pointed.f == s) w->scene.pointed.f = 0, w->scene.pointed.part = WS_ON_NOTHING, w->scene.pointed.down = 0;
    if (t->cursor.s == s) cursor_hide(w, &t->cursor);
}

/* The pointer's picture, as whoever has it wants it. */
static void show_cursor(struct ws *w, struct ws_surface *f, uint32_t part) {
    struct seat *t = w->seat;
    const struct ws_surface *s = t->on;
    uint32_t shape = s ? s->cursor.shape : f && !t->pressed && !t->grabbed ? edge_cursor(part) : WIN_CUR_ARROW;
    if (t->grabbed && t->grab.cursor) s = 0, shape = t->grab.cursor;
    if (!t->seen) return;
    cursor_set(w, &t->cursor, t->x, t->y, shape ? shape : WIN_CUR_ARROW, s && s->cursor.buffer ? s : 0);
}

void seat_change(struct ws *w, const struct ws_change *ch) {
    struct seat *t = w->seat;
    struct ws_surface *s = ch->s;
    t->stale = 1;
    if (ch->kind == WS_GONE_SURFACE) gone(w, s);
    if (ch->kind == WS_ASK && ch->op == WIN_POINTER_CAPTURE) captured(w, s, &ch->rec->f.serial_req);
    /* Another picture, perhaps in the same buffer: it is drawn anew. Its buffer may be
     * gone, so nothing may draw the old one. */
    if (ch->kind == WS_SET && !(ch->rec && ch->op != WIN_CURSOR_IMAGE) && t->cursor.s == s) cursor_hide(w, &t->cursor);
}

/* ---- the state pages ---- */
static void tell_state(struct ws *w, struct ws_client *c) {
    const struct seat *t = w->seat;
    struct win_state v = { 0 }, *p = c->state;
    if (!p) return;
    int has = t->on && t->on->client == c, types = t->focus && t->focus->client == c;
    if (has) {
        v.flags |= WIN_STATE_POINTER;
        v.x = to_units(w, t->x);
        v.y = to_units(w, t->y);
        v.pointer_surface = t->on->id;
        v.buttons = t->buttons;
    }
    if (types) {
        v.flags |= WIN_STATE_FOCUSED;
        v.mods = t->mods;
        v.focus_surface = t->focus->id;
        __builtin_memcpy(v.keys, t->told, sizeof v.keys);
    }
    v.seq = p->seq;                             /* only we write there */
    uint32_t a[sizeof v / 4], b[sizeof v / 4], news = 0;
    __builtin_memcpy(a, &v, sizeof v);
    __builtin_memcpy(b, p, sizeof v);
    for (size_t i = 0; i < sizeof v / 4; i++) news |= a[i] ^ b[i];
    if (!news) return;
    /* Odd while it is being written. */
    __atomic_store_n(&p->seq, v.seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __builtin_memcpy((uint8_t *)p + sizeof p->seq, (const uint8_t *)&v + sizeof v.seq, sizeof v - sizeof v.seq);
    __atomic_store_n(&p->seq, v.seq + 2, __ATOMIC_RELEASE);
}

void seat_settle(struct ws *w) {
    struct seat *t = w->seat;
    uint32_t part;
    if (!t->stale) return;
    /* What isn't on the screen keeps nothing. */
    if (t->capture && !scene_there(&w->scene, t->capture)) take_away(w);
    follow(w);                                  /* it may do anything: what that changes is told now, too */
    t->stale = 0;
    struct ws_surface *f = look(w, &part, t->at ? t->at : w->now);
    show_cursor(w, f, part);
    if (!w->scene.damage.n) t->moved = 0;       /* nothing of it is seen */
    if (t->moved) pace_hurry(w);
    for (int i = 0; i < w->nclients; i++) tell_state(w, w->client[i]);
}

void seat_resize(struct ws *w) {
    struct seat *t = w->seat;
    if (!t) return;                             /* before it was opened */
    t->x = inside(t->x, w->scene.w);
    t->y = inside(t->y, w->scene.h);
    t->cursor.at = (struct ws_box){ 0 };        /* all is drawn again anyway */
    t->stale = 1;
}

void seat_shown(struct ws *w, uint64_t time) {
    struct seat *t = w->seat;
    if (t->moved) pace_moved(w->pace, time > t->moved ? time - t->moved : 0);
    t->moved = 0;
}
