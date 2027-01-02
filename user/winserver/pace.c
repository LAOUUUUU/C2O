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
        /* Told with the first frame that hasn't begun, whether there was one for the time before it or
         * not: that there was says that something else was drawn, perhaps a letter that was typed. Only
         * what it was told itself counts. */
        o->due = 0;
        if (w->pace->every) {
            o->due = (w->now + w->pace->window) / w->pace->every + 1;
            if (o->due <= o->told) o->due = o->told + 1;
        }
        if (!w->pace->waiting || o->due < w->pace->told) w->pace->told = o->due;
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
    s->pace_own->told = s->pace_own->due;
    done_waiting(w->pace, s->pace_own);
}

/* ---- when ---- */
/* The time the next frame is for if something has changed: the first that is still to come and has none. */
static uint64_t next_time(const struct pace *p, uint64_t now) {
    uint64_t k = now / p->every + 1;
    return k > p->made ? k : p->made + 1;
}
static uint64_t begin(const struct pace *p, uint64_t k) { return k * p->every - p->window; }

uint64_t pace_due(struct ws *w) {
    struct pace *p = w->pace;
    uint64_t t = WS_NEVER;
    /* Chosen once: who wakes up too late for it shows it late, and doesn't wait
     * for the next time, to be late for that too. */
    if (w->scene.damage.n && !p->next && p->every) p->next = next_time(p, w->now);
    if (!w->scene.damage.n && !p->waiting) return WS_NEVER;
    if (!p->every) t = 0;
    if (p->next) t = begin(p, p->next);
    if (p->every && p->waiting && begin(p, p->told) < t) t = begin(p, p->told);
    return t > w->show_after ? t : w->show_after;
}

/* A frame waits for its time, so that programs that draw together are shown together. After a
 * rest nobody else draws, and a hand feels every ms: so one for the time that is running,
 * if that had none. Still at most one for each time. Who waits to be told of a frame is told no
 * earlier: it would learn when the pointer moves, also over other windows. */
void pace_hurry(struct ws *w) {
    struct pace *p = w->pace;
    uint64_t k = p->every ? w->now / p->every : 0;
    if (k > p->made) p->next = k;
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
    uint64_t n = 0;
    for (uint32_t i = 0; i < PACE_STEPS; i++) n += p->took[kind][i];
    uint64_t rest = (n * percent + 99) / 100;
    for (uint32_t i = 0; i < PACE_STEPS; i++) {
        if (p->took[kind][i] >= rest) return rest ? step_end(i) : 0;
        rest -= p->took[kind][i];
    }
    return 0;
}

void pace_moved(struct pace *p, uint64_t ns) { p->took[PACE_POINTER][step_of(ns / 1000)]++; }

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
    uint64_t k = p->next && begin(p, p->next) <= w->now ? p->next : 0;
    if (p->waiting && p->told > k && begin(p, p->told) <= w->now) k = p->told;
    if (k > p->made) p->made = k;
    p->next = 0;
    if (drawn) {
        uint64_t t[] = { t1 - t0, t2 - t1, t2 - t0 };
        for (int i = PACE_COMPOSE; i <= PACE_WORK; i++) p->took[i][step_of(t[i] / 1000)]++;
        p->recent[p->n++ % PACE_RECENT] = t2 - t0;
        if (p->n >= PACE_RECENT) set_window(p);
    }
    /* Those whose time has come. */
    p->told = 0;
    for (struct ws_surface *f = p->waiting, *n; f; f = n) {
        n = f->pace_own->next;
        /* Its own time: when the frame was done, or that none was drawn, says what others did. */
        if (f->pace_own->due <= k || !p->every) answer(w, f, p->every ? f->pace_own->due * p->every : t2);
        else if (!p->told || f->pace_own->due < p->told) p->told = f->pace_own->due;
    }
}
