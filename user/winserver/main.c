/* The window server's loop (ws.h): wait, then one call per part, always in
 * this order. Also who is connected. main() is in server.c. Our own code.
 *
 *   take_connections   new programs from the way in
 *   (input: G9.4)
 *   take_packets       each program's turn; every change goes through route()
 *   end_programs       those that left or broke a rule
 *   show               compose what changed, and show it
 *   send               what each program has to be told
 *
 * As showing comes before sending, a DONE says that everything committed
 * before its SYNC has been handed to the screen, if the screen took it. (From
 * G9.3 on frames have their own times, and FRAME_SHOWN says it.) */
#include "ws.h"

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
    return WS_OK;
}

static void show(struct ws *w) {
    struct ws_damage *d = &w->scene.damage;
    const struct ws_sys *s = w->sys;
    if (!d->n || w->now < w->show_after) return;
    uint64_t t0 = s->now(s->u);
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
        break;
    case WS_AGAIN: w->show_after = w->now + WS_RETRY_NS; break;
    case WS_STALE:                              /* another size: the next turn draws it anew */
        if (take_screen(w) != WS_OK) w->stop = WS_BAD;
        break;
    default: w->stop = WS_BAD;
    }
}

/* ---- programs ---- */
/* Every part that wants to know of changes has its line here, before the scene:
 * it may still say where a window goes. */
static void route(struct ws *w, const struct ws_change *ch) {
    if (ch->kind == WS_NEW && ch->s->role == WIN_ROLE_WINDOW) {
        ch->s->want.states = WIN_ST_ACTIVE;     /* no size: the program's own choice. From G9.5 on wm.c's */
        session_configure(w, ch->s);
    }
    scene_change(&w->scene, ch);
}

/* And every part that wants to know of a button going down has one here:
 *   popup.c (G9.7), wm.c (G9.5) */
int ws_pressed(struct ws *w, const struct ws_press *p) {
    (void)w, (void)p;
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

/* A program connects by sending one end of a channel it made, and nothing
 * else (win_client.h). */
static void take_connections(struct ws *w) {
    if (w->now < w->connect_after) return;
    w->connect_after = 0;
    for (int i = 0; i < WS_TURN_CONNECTS; i++) {
        struct ws_msg *m = &w->msg;
        int r = receive(w, w->connect);
        if (r != WS_OK) {
            if (r == WS_GONE) w->stop = 1;      /* nobody holds the other end any more */
            if (r == WS_NOMEM) w->connect_after = w->now + WS_RETRY_NS;
            return;
        }
        if (m->nfds == 1 && !m->len) {
            struct ws_client *c = 0;
            if (w->nclients == WS_MAX_CLIENTS) session_refuse(w, m->fds[0], WIN_E_LIMIT, "too many programs");
            else if (!(c = session_new(w, m->fds[0], m->pid))) session_refuse(w, m->fds[0], WIN_E_MEMORY, "no memory");
            if (c) {
                w->client[w->nclients++] = c;
                m->fds[0] = -1;
            }
        }
        close_fds(w);
    }
}

/* Also the first look at a new program's channel: one that isn't a channel
 * says so here, before anything waits on it. */
static void take_packets(struct ws *w) {
    for (int i = 0; i < w->nclients; i++) {
        struct ws_client *c = w->client[i];
        if (w->now < c->read_after) continue;
        c->read_after = 0;
        for (int k = 0; k < WS_TURN_PACKETS && !c->over; k++) {
            struct ws_change ch;
            int r = receive(w, c->ch);
            if (r == WS_AGAIN) break;
            if (r == WS_NOMEM) {                /* the message is still there: again after a pause */
                c->read_after = w->now + WS_RETRY_NS;
                break;
            }
            if (r != WS_OK) {
                c->over = 1;
                break;
            }
            session_packet(w, c);
            while (session_step(w, c, &ch)) route(w, &ch);
            close_fds(w);
        }
    }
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
static uint64_t next_deadline(const struct ws *w) {
    uint64_t t = w->scene.damage.n ? w->show_after : WS_NEVER;   /* in the past: at once */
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
        if (!c->read_after) it[n++] = (struct ws_wait){ c->ch, WS_READ | (out_waits(c) ? WS_WRITE : 0), 0 };
    }
    if (w->sys->wait(w->sys->u, it, n, next_deadline(w)) != WS_OK) w->stop = WS_BAD;
    if (it[0].got) w->stop = 1;
    w->now = w->sys->now(w->sys->u);
}

int ws_open(struct ws *w, const struct ws_sys *sys, int32_t connect, int32_t life) {
    __builtin_memset(w, 0, sizeof *w);
    w->sys = sys;
    w->connect = connect;
    w->life = life;
    /* Frames are drawn from G9.6 on: until then they take no room. */
    w->settings = (struct win_settings){ .flags = WIN_PREF_DARK, .text_scale = WIN_FX, .repeat_delay_ms = 400,
                                         .repeat_ms = 33, .double_ms = 400, .pointer_scale = WIN_FX };
    return take_screen(w);
}

int ws_turn(struct ws *w) {
    wait(w);
    if (w->stop) return 0;
    take_connections(w);
    take_packets(w);
    end_programs(w);
    show(w);
    send(w);
    return !w->stop;
}

void ws_close(struct ws *w) {
    while (w->nclients) end_program(w, w->nclients - 1);
}
