/* One program's events on their way out (ws.h): queued here, sent when the loop
 * comes round to it, as many to a packet as fit. The program is never waited
 * for. While it doesn't read, events that only say how things are now replace
 * the older ones (win_proto.h, "A full channel"); nothing else is dropped, and
 * a full queue ends the connection.
 *
 * Also whether it still answers. After input it gets a PING, at most one a
 * second; if no PONG has come after 5 s it is `silent`, until it does. And
 * whether its process is still there: another one may hold its end of the
 * channel open. That is looked up once a second, but only when there is something
 * new to tell it. Not whenever the loop runs, nor as long as something waits for a
 * full channel: who holds the channel would see when the loop ran, and that may be
 * for a key that somebody types elsewhere. Our own code. */
#include "ws.h"

#define SECOND 1000000000ull
#define ANSWER_NS (5 * SECOND)

/* What an event is about: its op and the id behind its head, if it can be joined.
 * All others: the op alone. */
#define KEY(op, id) ((uint64_t)(op) << 32 | (id))
#define KEY_OP(k)   ((uint16_t)((k) >> 32))
#define JOINS       (1ull << 63)
#define HAS_FD      (1ull << 62)

/* Something the program should react to: the answer to a PING tells whether it
 * does. */
static int is_input(uint16_t op) { return op >= WIN_CLOSE; }

void out_init(struct ws_client *c) { c->out.at[0] = 0; }

static void empty(struct ws_out *o) { o->from = o->n = o->gone = o->at[0] = 0; }

void out_drop(struct ws *w, struct ws_client *c) {
    struct ws_out *o = &c->out;
    for (uint32_t i = 0; i < o->nfds; i++) w->sys->close(w->sys->u, o->fds[i]);
    o->nfds = 0;
    empty(o);
}

/* The two may overlap; records are multiples of 8 bytes. */
static void move_down(uint8_t *to, const uint8_t *from, uint32_t size) {
    for (uint32_t i = 0; i < size; i += 8) {
        uint64_t v;
        __builtin_memcpy(&v, from + i, 8);
        __builtin_memcpy(to + i, &v, 8);
    }
}

/* The events still there, without gaps, from the start of the queue on. */
static void pack(struct ws_out *o) {
    uint32_t n = 0, to = 0;
    if (!o->from && !o->gone) return;
    for (uint32_t i = o->from; i < o->n; i++) {
        uint32_t at = o->at[i], size = o->at[i + 1] - at;
        if (!o->key[i]) continue;
        if (to != at) move_down(o->q + to, o->q + at, size);
        o->key[n] = o->key[i];
        o->at[n++] = to;                        /* n <= i: at[i + 1] is still as it was */
        to += size;
    }
    o->at[n] = to;
    o->n = n;
    o->from = o->gone = 0;
}

/* What there is, as far as there is room in the channel. */
static void deliver(struct ws *w, struct ws_client *c) {
    struct ws_out *o = &c->out;
    if (w->now < o->retry) return;
    o->retry = 0;
    if (o->gone) pack(o);
    while (o->from < o->n) {
        uint32_t end = o->from, start = o->at[end], nfds = 0;
        for (; end < o->n && o->at[end + 1] - start <= WIN_PACKET_BYTES; end++) nfds += (o->key[end] & HAS_FD) != 0;
        switch (w->sys->send(w->sys->u, c->ch, o->q + start, o->at[end] - start, o->fds, nfds)) {
        case WS_OK: break;
        case WS_AGAIN: return;                  /* the loop waits for room */
        case WS_NOMEM: o->retry = w->now + WS_RETRY_NS; return;
        default: c->over = 1; return;
        }
        o->from = end;
        o->nfds -= nfds;
        for (uint32_t i = 0; i < o->nfds; i++) o->fds[i] = o->fds[i + nfds];
    }
    empty(o);
}

/* ---- joining ---- */
static int32_t sum(int32_t a, int32_t b) {
    int64_t v = (int64_t)a + b;
    return v > WIN_FX_MAX ? WIN_FX_MAX : v < -WIN_FX_MAX ? -WIN_FX_MAX : (int32_t)v;
}

/* The key of the record at p. */
static uint64_t key_of(uint16_t op, const union win_fixed *f) {
    switch (op) {
    case WIN_SETTINGS: return JOINS | KEY(op, 0);
    case WIN_OUTPUT: return (f->output.flags & WIN_OUT_GONE ? 0 : JOINS) | KEY(op, f->output.id);
    case WIN_CONFIGURE:
    case WIN_FRAME_DRAW:
    case WIN_RELATIVE: return JOINS | KEY(op, f->id.id);
    case WIN_POINTER: return f->pointer.what == WIN_PTR_MOVE ? JOINS | KEY(op, f->id.id) : KEY(op, 0);
    case WIN_SCROLL: return f->scroll.phase == WIN_SCROLL_MOVE ? JOINS | KEY(op, f->id.id) : KEY(op, 0);
    default: return KEY(op, 0);
    }
}

/* The last event of all may take the place of an older one that hasn't been sent. */
static void join(struct ws_out *o) {
    uint32_t last = o->n - 1, i = last, size = o->at[last + 1] - o->at[last];
    uint64_t k = o->key[last];
    if (!(k & JOINS)) return;
    /* A move only that of just before: what lies between happened at a place. */
    int only_last = KEY_OP(k) >= WIN_FOCUS;
    for (;;) {
        if (i-- == o->from) return;
        if (o->key[i] == k) break;
        if ((o->key[i] | JOINS) == k) return;   /* that screen went in between */
        if (only_last && KEY_OP(o->key[i]) >= WIN_FOCUS) return;
    }
    uint8_t *old = o->q + o->at[i], *new = o->q + o->at[last];
    union win_fixed a, b;
    switch (KEY_OP(k)) {
    case WIN_SETTINGS:
    case WIN_OUTPUT:                            /* where it was: a CONFIGURE after it may name it */
        if (size != o->at[i + 1] - o->at[i]) return;
        __builtin_memcpy(old, new, size);
        o->n--;
        return;
    case WIN_SCROLL:
        __builtin_memcpy(&a, old, sizeof a.scroll);
        __builtin_memcpy(&b, new, sizeof b.scroll);
        if (a.scroll.mods != b.scroll.mods || a.scroll.inverted != b.scroll.inverted) return;
        b.scroll.dx = sum(a.scroll.dx, b.scroll.dx);
        b.scroll.dy = sum(a.scroll.dy, b.scroll.dy);
        b.scroll.steps_x = sum(a.scroll.steps_x, b.scroll.steps_x);
        b.scroll.steps_y = sum(a.scroll.steps_y, b.scroll.steps_y);
        __builtin_memcpy(new, &b, sizeof b.scroll);
        break;
    case WIN_RELATIVE:
        __builtin_memcpy(&a, old, sizeof a.relative);
        __builtin_memcpy(&b, new, sizeof b.relative);
        b.relative.dx = sum(a.relative.dx, b.relative.dx);
        b.relative.dy = sum(a.relative.dy, b.relative.dy);
        b.relative.raw_dx = sum(a.relative.raw_dx, b.relative.raw_dx);
        b.relative.raw_dy = sum(a.relative.raw_dy, b.relative.raw_dy);
        __builtin_memcpy(new, &b, sizeof b.relative);
        break;
    }
    o->key[i] = 0;
    o->gone++;
}

/* ---- queueing ---- */
/* One more at the end: 1, or 0: there is no room for it as things are. */
static int add(struct ws_out *o, uint16_t op, const void *fixed, const struct win_piece *tail, int32_t fd) {
    uint32_t at = o->at[o->n];
    unsigned nfds = fd >= 0;
    struct win_writer p;
    if (o->n == WS_OUT_EVENTS + 1 || o->nfds + nfds > WIN_PACKET_FDS) return 0;
    win_writer_init(&p, o->q + at, WS_OUT_BYTES - at, WIN_DIR_EVENT);
    if (win_put(&p, op, fixed, tail, 1, &fd, nfds) != WIN_C_OK) return 0;
    o->key[o->n] = key_of(op, fixed) | (nfds ? HAS_FD : 0);
    o->at[++o->n] = at + p.len;
    join(o);
    if (o->n - o->from - o->gone > WS_OUT_EVENTS) {
        o->n--;                                 /* the last one, as nothing was joined */
        return 0;
    }
    if (nfds) o->fds[o->nfds++] = fd;
    return 1;
}

void out_put(struct ws *w, struct ws_client *c, uint16_t op, const void *fixed, const void *tail, size_t n, int32_t fd) {
    struct ws_out *o = &c->out;
    struct win_piece p = { tail, n };
    if (!c->over) {
        o->news = 1;
        if (is_input(op)) o->input = 1;
        if (add(o, op, fixed, &p, fd)) return;
        deliver(w, c);
        pack(o);
        if (add(o, op, fixed, &p, fd)) return;
        c->over = 1;                            /* a full queue: it doesn't read */
    }
    if (fd >= 0) w->sys->close(w->sys->u, fd);
}

/* ---- is it still there? ---- */
static void look_after(struct ws *w, struct ws_client *c) {
    struct ws_out *o = &c->out;
    if (o->news && w->now - o->looked >= SECOND) {
        o->looked = w->now;
        if (!w->sys->alive(w->sys->u, c->pid)) c->over = 1;
    }
    if (o->waiting) {
        if (c->pong == o->ping) o->waiting = c->silent = 0;
        else if (w->now - o->pinged >= ANSWER_NS) c->silent = 1;
    }
    if (!o->input || o->waiting || (o->ping && w->now - o->pinged < SECOND)) return;
    struct win_token t = { .token = ++o->ping };
    o->pinged = w->now;
    o->waiting = 1;
    o->input = 0;
    out_put(w, c, WIN_PING, &t, 0, 0, -1);
}

void out_send(struct ws *w, struct ws_client *c) {
    look_after(w, c);
    c->out.news = 0;                            /* looked or not: a later turn isn't this program's */
    deliver(w, c);
}

/* Room is only worth waiting for when room is what is missing. */
int out_waits(const struct ws_client *c) { return c->out.from < c->out.n && !c->out.retry; }

uint64_t out_deadline(const struct ws_client *c) {
    const struct ws_out *o = &c->out;
    uint64_t t = o->retry ? o->retry : WS_NEVER, p = WS_NEVER;
    if (o->waiting && !c->silent) p = o->pinged + ANSWER_NS;
    if (o->input && !o->waiting) p = o->pinged + SECOND;
    return p < t ? p : t;
}
