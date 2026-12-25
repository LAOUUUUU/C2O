/* The pace of frames (pace.h): one for each 60th of a second at most, begun so
 * that it is ready in time and has everything that came until then. Nothing to
 * do: no frame, and no wake-up. Our own code. */
#include "pace.h"

void pace_open(struct pace *p) {
    __builtin_memset(p, 0, sizeof *p);
    p->every = PACE_EVERY_NS;
    p->window = PACE_WINDOW_NS;
}

/* ---- who waits for a frame ---- */
static void done_waiting(struct pace *p, struct pace_surface *o) {
    if (!o->waits) return;
    if (o->prev) o->prev->pace_own->next = o->next;
    else p->waiting = o->next;
    if (o->next) o->next->pace_own->prev = o->prev;
    else p->last = o->prev;
    o->waits = 0;
}

void pace_change(struct ws *w, const struct ws_change *ch) {
    struct ws_surface *s = ch->s;
    struct pace_surface *o = s ? s->pace_own : 0;
    if (ch->kind == WS_COMMIT) {
        if (!o) {
            if (!(o = session_room(w, ch->c, sizeof *o, ch->op, s->id))) return;
            *o = (struct pace_surface){ 0 };
            s->pace_own = o;
        }
        if (!s->nframes || o->waits) return;
        o->waits = 1;
        o->next = 0;
        o->prev = w->pace->last;
        if (o->prev) o->prev->pace_own->next = s;
        else w->pace->waiting = s;
        w->pace->last = s;
    } else if (ch->kind == WS_GONE_SURFACE && o) {
        done_waiting(w->pace, o);
        heap_free(o, &ch->c->room);
        s->pace_own = 0;
    }
}

/* All that was committed so far is on the screen, or never will be. Only the
 * last commit was shown, and only if the surface shows anything at all. */
static void answer(struct ws *w, struct ws_surface *s, uint64_t time) {
    while (s->nframes) {
        struct ws_token t = s->frame[0];
        struct win_frame_event e = { .surface = s->id, .token = t.token };
        session_answered(s, 0);
        if (t.want & WIN_WANT_SHOWN) {
            int shown = t.commit == s->commits && scene_shown(&w->scene, s);
            e.flags = shown ? WIN_SHOWN_HANDED : WIN_SHOWN_DISCARDED;
            e.time = shown ? time : 0;
            out_put(w, s->client, WIN_FRAME_SHOWN, &e, 0, 0, -1);
        }
        if (t.want & WIN_WANT_DRAW) {
            e.flags = 0;
            e.time = time;
            out_put(w, s->client, WIN_FRAME_DRAW, &e, 0, 0, -1);
        }
    }
    done_waiting(w->pace, s->pace_own);
}

/* ---- when ---- */
/* The time the next frame is for: the first that is still to come and has none. */
static uint64_t next_time(const struct pace *p, uint64_t now) {
    uint64_t k = now / p->every + 1;
    return k > p->made ? k : p->made + 1;
}

uint64_t pace_due(struct ws *w) {
    struct pace *p = w->pace;
    if (!w->scene.damage.n && !p->waiting) {
        p->next = 0;
        return WS_NEVER;
    }
    /* Chosen once: who wakes up too late for it shows it late, and doesn't wait
     * for the next time, to be late for that too. */
    if (p->every && !p->next) p->next = next_time(p, w->now);
    uint64_t t = p->every ? p->next * p->every - p->window : 0;
    return t > w->show_after ? t : w->show_after;
}

/* ---- how long it took ---- */
static uint32_t step_of(uint64_t us) {
    if (us < 16) return (uint32_t)us;
    if (us >> 20) return PACE_STEPS - 1;        /* a second or more */
    uint32_t e = 63 - (uint32_t)__builtin_clzll(us);
    return (e - 4) * 16 + (uint32_t)(us >> (e - 4));
}
static uint32_t step_end(uint32_t i) {          /* the longest that falls in it */
    if (i < 32) return i;
    uint32_t e = i / 16 - 1;
    return ((i % 16 + 17) << e) - 1;
}

uint32_t pace_took(const struct pace *p, int kind, uint32_t percent) {
    uint64_t rest = ((uint64_t)p->n * percent + 99) / 100;
    for (uint32_t i = 0; i < PACE_STEPS; i++) {
        if (p->took[kind][i] >= rest) return rest ? step_end(i) : 0;
        rest -= p->took[kind][i];
    }
    return 0;
}

/* The next frames are begun as early as 95 of the last 100 needed. (Of 64: the
 * fourth longest.) Never before most of the last frame's time is over: what
 * comes in then would have to wait for the next. */
static void set_window(struct pace *p) {
    uint64_t top[4] = { 0 };
    for (int i = 0; i < PACE_RECENT; i++) {
        uint64_t v = p->recent[i];
        for (int k = 0; k < 4; k++)
            if (v > top[k]) {
                uint64_t t = top[k];
                top[k] = v;
                v = t;
            }
    }
    p->window = top[3] + PACE_SLACK_NS;
    if (p->window > p->every * 3 / 4) p->window = p->every * 3 / 4;
}

void pace_made(struct ws *w, int drawn, uint64_t t0, uint64_t t1, uint64_t t2) {
    struct pace *p = w->pace;
    if (p->next) p->made = p->next;
    p->next = 0;
    if (drawn) {
        uint64_t t[PACE_KINDS] = { t1 - t0, t2 - t1, t2 - t0 };
        for (int i = 0; i < PACE_KINDS; i++) p->took[i][step_of(t[i] / 1000)]++;
        p->recent[p->n++ % PACE_RECENT] = t2 - t0;
        if (p->n >= PACE_RECENT) set_window(p);
    }
    while (p->waiting) answer(w, p->waiting, t2);
}
