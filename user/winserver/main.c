/* The window server's loop (ws.h): wait, then one call per part, always in
 * this order. Also who is connected. main() is in server.c. Our own code.
 *
 *   take_connections   new programs from the way in
 *   seat_input         what the keyboard and pointer did
 *   take_packets       each program's turn; every change goes through route()
 *   end_programs       those that left or broke a rule
 *   seat_settle        the pointer is on what is there now
 *   send               what each program has to be told
 *   show               when it is time for a frame: compose what changed, show it, and answer who asked for it
 *
 * Frames have their own times (pace.c): what a program committed is on the
 * screen when FRAME_SHOWN says so. DONE only says that it was handled. */
#include "pace.h"
#include "seat.h"

static struct pace pace;
static struct seat seat;

/* ---- the screen ---- */
/* A buffer for the screen as it is now. All of it has to be drawn. */
static int take_screen(struct ws *w) {
    int r = w->sys->screen(w->sys->u, &w->screen);
    if (r != WS_OK) return r;
    const struct ws_screen *d = &w->screen;
    uint32_t scale = WIN_FX;                    /* chosen from the size in G9.8 */
    struct win_rect all = { 0, 0, (int32_t)((int64_t)d->w * WIN_FX * WIN_FX / scale),
                            (int32_t)((int64_t)d->h * WIN_FX * WIN_FX / scale) };
    w->output = (struct win_output){ .id = WS_OUTPUT_ID, .flags = WIN_OUT_PRIMARY, .place = all, .work = all, .scale = scale,
                                     .refresh_mhz = 60000, .px_w = (uint32_t)d->w, .px_h = (uint32_t)d->h };
    scene_resize(&w->scene, d->w, d->h, scale);
    seat_resize(w);
    return WS_OK;
}

/* 1: who asked for a frame has its answer. */
static int show(struct ws *w) {
    struct ws_damage *d = &w->scene.damage;
    const struct ws_sys *s = w->sys;
    uint64_t due = pace_due(w);
    if (due == WS_NEVER || w->now < due) return 0;
    uint64_t t0 = s->now(s->u);
    if (!d->n) {                                /* nothing looks different, but somebody asked */
        pace_made(w, 0, t0, t0, t0);
        return 1;
    }
    scene_limit(&w->scene);
    for (int i = 0; i < d->n; i++) compose_box(&w->scene, &w->screen, d->box[i]);
    uint64_t t1 = s->now(s->u);
    int r = s->flush(s->u, &w->screen, d->box, d->n);
    uint64_t t2 = s->now(s->u);
    switch (r) {
    case WS_OK:
        d->n = 0;
        w->stats.frames++;
        w->stats.compose_ns += t1 - t0;
        w->stats.flush_ns += t2 - t1;
        if (t1 - t0 > w->stats.compose_max) w->stats.compose_max = t1 - t0;
        if (t2 - t1 > w->stats.flush_max) w->stats.flush_max = t2 - t1;
        pace_made(w, 1, t0, t1, t2);
        seat_shown(w, t2);
        return 1;
    case WS_AGAIN: w->show_after = w->now + WS_RETRY_NS; break;
    case WS_STALE:                              /* another size: the next turn draws it anew */
        if (take_screen(w) != WS_OK) w->stop = WS_BAD;
        break;
    default: w->stop = WS_BAD;
    }
    return 0;
}

/* ---- programs ---- */
/* Every part that wants to know of changes has its line here, before the scene:
 * it may still say where a window goes. */
static void route(struct ws *w, const struct ws_change *ch) {
    if (ch->kind == WS_NEW && ch->s->role == WIN_ROLE_WINDOW) {
        ch->s->want.states = WIN_ST_ACTIVE;     /* no size: the program's own choice. From G9.5 on wm.c's */
        session_configure(w, ch->s);
    }
    pace_change(w, ch);
    seat_change(w, ch);
    scene_change(&w->scene, ch);
}

/* Until the window rules say who has the keyboard (G9.5): the window that was pressed last, as
 * long as it is there. Then nobody, until the next press: what is typed on must not go to a window the
 * user never chose. Only without a pointer it is the topmost that may have it. What others put on the
 * screen doesn't count: they could take the keyboard away with it (scene_there). */
static int may_type(const struct ws *w, const struct ws_surface *f) {
    return !(f->set.flags & WIN_F_NO_FOCUS) && scene_there(&w->scene, f);
}
static void who_types(struct ws *w) {
    struct ws_surface *f = seat_focused(w);
    if (!seat_present(w) || !w->seat->stale || (f && may_type(w, f))) return;
    for (f = seat_pointer(w) ? 0 : w->scene.top; f && !may_type(w, f);) f = f->below;
    seat_focus(w, f);
}

/* And every part that wants to know of a button going down has one here:
 *   popup.c (G9.7), wm.c (G9.5) */
int ws_pressed(struct ws *w, const struct ws_press *p) {
    struct ws_surface *f = p->s;
    while (f && f->role != WIN_ROLE_WINDOW) f = f->parent;
    if (f && may_type(w, f)) seat_focus(w, f);
    return 0;
}

/* The next message on this channel into w->msg. */
static int receive(struct ws *w, int32_t ch) {
    w->msg = (struct ws_msg){ .buf = w->packet };
    return w->sys->recv(w->sys->u, ch, &w->msg);
}

static void close_fds(struct ws *w) {
    struct ws_msg *m = &w->msg;
    for (uint32_t i = 0; i < m->nfds; i++)
        if (m->fds[i] >= 0) w->sys->close(w->sys->u, m->fds[i]);
}

/* ---- turns ----
 * Reading what programs sent ends WS_TURN_NS after the wait, the first half of
 * it at most for new connections: then what has changed is shown and events go
 * out, however much is still waiting. If there is a packet, at least one is read. */
#define WS_TURN_NS    2000000ull
#define WS_TURN_BYTES (256u << 10)             /* of one program, besides WS_TURN_PACKETS */
static int spent(const struct ws *w, uint64_t ns) { return w->sys->now(w->sys->u) - w->now >= ns; }

/* One packet from c, if there is one: its length, or -1: nothing for now. */
static int64_t take_packet(struct ws *w, struct ws_client *c) {
    struct ws_change ch;
    int r = receive(w, c->ch);
    if (r != WS_OK) {
        if (r == WS_NOMEM) c->read_after = w->now + WS_RETRY_NS;   /* it is still there: again after a pause */
        else if (r != WS_AGAIN) c->over = 1;
        /* HELLO was written before the channel was sent: this one only takes a place. */
        else if (!c->hello) session_fail(w, c, WIN_E_ORDER, WIN_HELLO, 0, "HELLO has to be there already");
        return -1;
    }
    session_packet(w, c);
    while (session_step(w, c, &ch)) route(w, &ch);
    close_fds(w);
    return w->msg.len;
}

static void end_programs(struct ws *w);

/* Whether one more connection is too many, for this process or in all. */
static int is_full(const struct ws *w, int32_t pid) {
    int its = 0;
    for (int i = 0; i < w->nclients; i++) its += w->client[i]->pid == pid;
    return w->nclients == WS_MAX_CLIENTS || its >= WS_PROCESS_CLIENTS;
}

/* There is no place left: those that are over make room. New connections are
 * taken before packets, so an end that was closed just before may not have been
 * seen yet. What such a program sent last isn't read any more: with its end
 * closed, everything it had is gone anyway (win_proto.h).
 * This is one call for all of them. Asking for each whether its process is gone,
 * and only another one holds the channel, is one for each: `dead` says whether to. */
static void make_room(struct ws *w, int dead) {
    struct ws_wait it[WS_MAX_CLIENTS];
    int n = 0;
    for (int i = 0; i < w->nclients; i++) it[n++] = (struct ws_wait){ w->client[i]->ch, 0, 0 };
    w->sys->wait(w->sys->u, it, n, 0);          /* only looks; if that fails, nothing is known of them */
    for (int i = 0; i < n; i++)
        if ((it[i].got & WS_HUP) || (dead && !w->sys->alive(w->sys->u, w->client[i]->pid))) w->client[i]->over = 1;
    end_programs(w);
}

/* A program connects by sending one end of a channel it made, and nothing
 * else (win_client.h). Its first packet is read at once: so one that isn't a
 * channel says so before anything waits on it. */
static void take_connections(struct ws *w) {
    int looked = 0;
    if (w->now < w->connect_after) return;
    w->connect_after = 0;
    for (int i = 0; i < WS_TURN_CONNECTS && !(i && spent(w, WS_TURN_NS / 2)); i++) {
        struct ws_msg *m = &w->msg;
        int r = receive(w, w->connect);
        if (r != WS_OK) {
            if (r == WS_GONE) w->stop = 1;      /* nobody holds the other end any more */
            if (r == WS_NOMEM) w->connect_after = w->now + WS_RETRY_NS;
            return;
        }
        if (m->nfds == 1 && !m->len) {
            struct ws_client *c = 0;
            if (is_full(w, m->pid)) make_room(w, !looked++);
            if (is_full(w, m->pid)) session_refuse(w, m->fds[0], WIN_E_LIMIT, "too many connections");
            else if (!(c = session_new(w, m->fds[0], m->pid))) session_refuse(w, m->fds[0], WIN_E_MEMORY, "no memory");
            if (c) {
                w->client[w->nclients++] = c;
                take_packet(w, c);              /* w->msg is another message now */
                continue;
            }
        }
        close_fds(w);
    }
}

static void take_packets(struct ws *w) {
    int i = 0, any = 0;                         /* one was read: from then on time counts */
    for (; i < w->nclients && !(any && spent(w, WS_TURN_NS)); i++) {
        struct ws_client *c = w->client[i];
        int64_t n, bytes = 0;
        if (w->now < c->read_after) continue;
        c->read_after = 0;
        for (int k = 0; k < WS_TURN_PACKETS && bytes < WS_TURN_BYTES && !c->over && !(k && spent(w, WS_TURN_NS)); k++) {
            if ((n = take_packet(w, c)) < 0) break;
            any = 1;
            bytes += n;
        }
    }
    /* Time was up: the next turn begins with those that had none. */
    struct ws_client *had[WS_MAX_CLIENTS];
    int rest = w->nclients - i;
    if (!rest) return;
    for (int k = 0; k < i; k++) had[k] = w->client[k];
    for (int k = 0; k < rest; k++) w->client[k] = w->client[k + i];
    for (int k = 0; k < i; k++) w->client[rest + k] = had[k];
}

static void end_program(struct ws *w, int i) {
    struct ws_client *c = w->client[i];
    struct ws_change ch;
    out_send(w, c);                             /* the FATAL, if it can still be told */
    while (session_unmake(w, c, &ch)) route(w, &ch);
    session_free(w, c);
    w->client[i] = w->client[--w->nclients];
}

static void end_programs(struct ws *w) {
    for (int i = w->nclients - 1; i >= 0; i--)
        if (w->client[i]->over) end_program(w, i);
}

static void send(struct ws *w) {
    for (int i = 0; i < w->nclients; i++) out_send(w, w->client[i]);
}

/* ---- the loop ---- */
static uint64_t sooner(uint64_t a, uint64_t b) { return a < b ? a : b; }

/* When something has to be done even if nothing comes in. */
static uint64_t next_deadline(struct ws *w) {
    uint64_t t = sooner(pace_due(w), seat_deadline(w));   /* the next frame's; in the past: at once */
    if (w->connect_after) t = sooner(t, w->connect_after);
    for (int i = 0; i < w->nclients; i++) {
        const struct ws_client *c = w->client[i];
        if (c->over) return 0;                  /* found out after end_programs had its turn */
        t = sooner(t, out_deadline(c));
        if (c->read_after) t = sooner(t, c->read_after);
    }
    return t;
}

static void wait(struct ws *w) {
    struct ws_wait it[WS_WAIT_MAX];
    int n = 0;
    it[n++] = (struct ws_wait){ w->life, WS_READ, 0 };
    /* A channel there was no memory to read has something for us all the time: it
     * would only keep us awake. */
    if (!w->connect_after) it[n++] = (struct ws_wait){ w->connect, WS_READ, 0 };
    for (int i = 0; i < w->nclients; i++) {
        const struct ws_client *c = w->client[i];
        uint32_t want = (c->read_after ? 0 : WS_READ) | (out_waits(c) ? WS_WRITE : 0);
        /* Room for its events is waited for in any case: else they'd go out when something else wakes us up. */
        if (want) it[n++] = (struct ws_wait){ c->ch, want, 0 };
    }
    n += seat_wait(w, it + n);
    if (w->sys->wait(w->sys->u, it, n, next_deadline(w)) != WS_OK) w->stop = WS_BAD;
    if (it[0].got) w->stop = 1;
    w->now = w->sys->now(w->sys->u);
}

int ws_open(struct ws *w, const struct ws_sys *sys, int32_t connect, int32_t life) {
    __builtin_memset(w, 0, sizeof *w);
    w->sys = sys;
    w->connect = connect;
    w->life = life;
    w->pace = &pace;
    pace_open(&pace);
    /* Frames are drawn from G9.6 on: until then they take no room. */
    w->settings = (struct win_settings){ .flags = WIN_PREF_DARK, .text_scale = WIN_FX, .repeat_delay_ms = 400,
                                         .repeat_ms = 33, .double_ms = 400, .pointer_scale = WIN_FX };
    int r = take_screen(w);
    return seat_open(w, &seat) != WS_OK ? WS_BAD : r;
}

int ws_turn(struct ws *w) {
    wait(w);
    if (w->stop) return 0;
    seat_input(w);
    take_connections(w);
    take_packets(w);
    end_programs(w);
    /* Now, not when a frame is drawn: a window that is left out hears that the pointer has gone, and would
     * learn when there was a frame, and so when something else was drawn. */
    if (w->scene.changed) scene_choose(&w->scene);
    who_types(w);
    seat_settle(w);
    /* Before the frame: how long that takes says how much is drawn, also for others. */
    send(w);
    if (show(w)) send(w);
    return !w->stop;
}

void ws_close(struct ws *w) {
    while (w->nclients) end_program(w, w->nclients - 1);
}
