/* What a program can learn of what the user does elsewhere: nothing. Every scene is run twice, once
 * without and once with keys typed into another program, or the pointer used on other windows, or both.
 * All that program B can see has to be the same: its events with their times and serials and how they are put in
 * packets, its state page, when its connections close, and when each of those comes: a server that tells
 * something late, when a key wakes it up, says that there was a key. So this test's machine sleeps as the real
 * one does (fake.h, next and happen): a turn runs only when something is ready or a deadline has come.
 *
 * In half of the scenes a turn takes no time, and every time has to be exactly the same. In the others a
 * frame takes COST to show, as on a real machine. Then B is told later what comes up meanwhile, and that is the only
 * difference there may be: what it is told is the same, and the time of a frame too. In some B reads slowly
 * and the kernel has no memory now and then. An argument sets how many scenes. Our own code. */
#include <stdarg.h>
#include "ws_prog.h"
#include "input.h"
#include "seat.h"

#define MS 1000000ull
enum { KBD, MOUSE, TABLET };
#define PROGS 7                        /* 0 is A, who is typed to; 1 is B; 2 another; 3 to 6 cover the screen */
#define CHILD 7                        /* a process of B's that dies while B holds its channel */
#define WINS 3
#define STEPS 160
#define COST 150000ull             /* ns */
#define LATE (16 * COST)               /* so much later at most: one after the other */
#define FEW 3                          /* messages that wait for a slow B at most */
#define SW 160
#define SH 100

static uint32_t any_of(uint32_t *s, uint32_t n) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s % n;
}

/* ---- a scene ---- */
enum { MOVE, PRESS, RELEASE, WHEEL, ASK, DIE, READ };
enum { KEYS = 1, POINTER = 2 };        /* what there is elsewhere */
struct step { uint64_t at; int what, who; uint32_t r[5]; };
static struct step step[STEPS];
static struct { uint64_t at; int code, hold; } typed[STEPS];
static int nstep, nkey, elsewhere;     /* the next of each; elsewhere: this is the run with that */
static int vary, slow;                 /* the scene's: KEYS, POINTER; B reads only now and then */
static uint64_t cost, when;            /* the time a frame takes; when what happens now was to happen */
static struct { int on, x, y; uint64_t back; } trip;     /* the pointer is elsewhere, and was here */
static int down_code;                  /* held just now, or 0 */
static uint64_t up_at;
static struct prog pr[PROGS + 1];
static struct { int shown, frames; } win[PROGS][WINS];
static uint32_t serial, frames;        /* B's last press or key, and how many FRAMEs it asked for */
static int child_full, child_gone, typed_n, echoes;     /* full: the child's channel is, and nobody reads it */

/* Not just before a frame is begun: a request that comes while the server is busy may miss it. That is the time things
 * take, not what this test is for. */
static uint64_t aside(uint64_t t) {
    uint64_t begin = PACE_EVERY_NS - PACE_SLACK_NS - cost, at = t % PACE_EVERY_NS;
    return at < begin && at + 4 * cost >= begin ? t + 4 * cost : t;
}
/* A slow B's request finds the kernel without memory: 1 to read it, 2 to answer it. */
static int no_room(const struct step *s) { return s->r[4] % 7 == 0 ? 2 : s->r[4] % 7 < 3; }
static void scene(uint32_t seed) {
    uint64_t t = 100 * MS;
    uint32_t s = seed * 2654435761u | 1, k = seed * 40503u + 77;
    for (int i = 0; i < 20; i++) any_of(&s, 2), any_of(&k, 2);
    for (int i = 0; i < STEPS; i++) {
        uint32_t w = any_of(&s, 100);
        t = aside(t + 4 * cost + (any_of(&s, 6) ? any_of(&s, 30000000) : any_of(&s, 1500) * MS));
        step[i] = (struct step){ .at = t, .what = w < 25 ? MOVE : w < 35 ? PRESS : w < 47 ? RELEASE : w < 53 ? WHEEL : ASK };
        w = any_of(&s, 10);
        step[i].who = w < 2 ? 0 : w < 7 ? 1 : w < 8 ? 2 : 3 + (int)any_of(&s, 4);
        for (int j = 0; j < 5; j++) step[i].r[j] = any_of(&s, 1u << 30);
        if (slow && any_of(&s, 8) == 0) step[i].what = READ;
        /* It reads while the server waits for memory to read from it (ask). */
        if (slow && i && step[i - 1].what == ASK && step[i - 1].who == 1 && no_room(&step[i - 1]) == 1) {
            step[i].what = READ;
            t = step[i].at = aside(step[i - 1].at + 4 * cost + any_of(&s, 3000000));
        }
    }
    step[STEPS / 3].what = DIE;
    uint64_t end = t;
    t = 100 * MS;
    for (int i = 0; i < STEPS; i++) {
        t = aside(t + 4 * cost + (any_of(&k, 5) ? any_of(&k, 40000000) : any_of(&k, 1200) * MS));
        static const int codes[] = { KEY_A, KEY_Q, KEY_LEFTSHIFT, KEY_ENTER, KEY_CAPSLOCK, KEY_LEFTCTRL, 48, 49 };
        typed[i].at = t < end ? t : ~0ull;
        typed[i].code = codes[any_of(&k, 8)];
        typed[i].hold = (int)(any_of(&k, 4) ? any_of(&k, 90) : any_of(&k, 900));
    }
}

/* ---- what happens ---- */
static void ev(int dev, uint16_t type, uint16_t code, int32_t value) {
    fake_event(dev, (struct ws_input){ .time = when, .type = type, .code = code, .value = value });
}
static void key(int code, int value) { ev(KBD, 1, (uint16_t)code, value); ev(KBD, 0, 0, 0); }
static struct { long left_out, captured, full, trips, clicks, left, no_memory, waited, both; } reached;
static int b_types(void) { return ws.seat->focus && ws.seat->focus->client->pid == 2; }

static void echo(void) {               /* A shows what was typed, sometimes asking for the frame */
    for (uint32_t i = 0; i < WINS; i++) {
        if (!win[0][i].shown) continue;
        PUT(&pr[0], WIN_DAMAGE, rects, .surface = i + 1, .all = 1);
        if (echoes % 3 == 0 && !win[0][i].frames) {
            PUT(&pr[0], WIN_FRAME, frame, .surface = i + 1, .want = WIN_WANT_SHOWN, .token = 1000 + i);
            win[0][i].frames++;
        }
        commit(&pr[0], i + 1);
        go(&pr[0]);
        echoes++;
        return;
    }
}
static void let_go(void) {
    if (!down_code) return;
    key(down_code, 0);
    if (down_code == KEY_CAPSLOCK) key(KEY_CAPSLOCK, 1), key(KEY_CAPSLOCK, 0);       /* the light goes back */
    down_code = 0;
}
static void type_one(void) {
    int i = nkey++;
    /* What B is typed to is its own, and so are the modifiers that are held when it is pressed on:
     * let_go comes before every press. */
    if (b_types()) return;
    let_go();
    key(typed[i].code, 1);
    down_code = typed[i].code;
    up_at = when + (uint64_t)typed[i].hold * MS;
    typed_n++;
    echo();
}

/* The pointer goes somewhere else, does something there, and comes back before anything else happens. Not if that is B's
 * business: where the pointer is B's, was B's to begin with, or B could count it among its own clicks. */
static int is_b(const struct ws_surface *f) { return f && f->client->pid == 2; }
/* B asked for something that is read later: that may put a window of its under the pointer, wherever it is then. */
static int b_asks(void) {
    for (int j = 0; j < ws.nclients; j++) if (ws.client[j]->pid == 2 && ws.client[j]->read_after) return 1;
    return 0;
}
static void tablet(int32_t x, int32_t y) {
    ev(TABLET, 3, 0, (int32_t)((int64_t)x * 65536 / SW));
    ev(TABLET, 3, 1, (int32_t)((int64_t)y * 65536 / SH));
    ev(TABLET, 0, 0, 0);
}
static void go_elsewhere(int i) {
    const struct seat *t = ws.seat;
    uint32_t part, k = (uint32_t)typed[i].at ^ (uint32_t)typed[i].hold * 7919u;
    int32_t x = (int32_t)(any_of(&k, SW)), y = (int32_t)(any_of(&k, SH));
    uint64_t back = aside(typed[i].at + 1 * MS + any_of(&k, 9000000));
    if (trip.on || !t->seen || t->buttons || is_b(t->on) || is_b(t->capture) || is_b(scene_at(&ws.scene, x, y, &part))) return;
    if (nstep < STEPS && step[nstep].at <= back + 4 * cost) return;
    if (b_asks()) return;
    trip.on = 1, trip.x = t->x, trip.y = t->y, trip.back = back;
    tablet(x, y);
    int click = !b_types();
    for (int j = nstep; j < STEPS && step[j].at <= typed[i].at + 500 * MS; j++) click &= step[j].what != PRESS;
    if (click) {
        for (int down = 1; down >= 0; down--) ev(TABLET, 1, BTN_LEFT, down), ev(TABLET, 0, 0, 0);
        reached.clicks++;
    }
    if (any_of(&k, 3) == 0) ev(TABLET, 2, 8, 1), ev(TABLET, 0, 0, 0);
    reached.trips++;
}

/* A move that takes the pointer from B goes somewhere else first. */
static void leave_b(int32_t x, int32_t y, uint32_t k) {
    const struct seat *t = ws.seat;
    uint32_t part;
    uint64_t back = aside(when + 1 * MS);
    int32_t x1 = (int32_t)(k % SW), y1 = (int32_t)(k / SW % SH);
    if (!(elsewhere & POINTER) || trip.on || b_asks() || !is_b(t->on) || t->buttons || t->capture) return;
    if (is_b(scene_at(&ws.scene, x, y, &part)) || is_b(scene_at(&ws.scene, x1, y1, &part))) return;
    if (nstep < STEPS && step[nstep].at <= back + 4 * cost) return;
    trip.on = 1, trip.x = x, trip.y = y, trip.back = back;
    tablet(x1, y1);
    reached.left++;
}

static void ask(const struct step *s) {
    int p = s->who;
    uint32_t i = s->r[0] % WINS, id = i + 1;
    struct prog *q = &pr[p];
    if (p >= 3) i = 0, id = 1;
    if (p >= 3) {                /* one that covers everything, and costs; it comes and goes */
        win[p][i].shown = !win[p][i].shown;
        PUT(q, WIN_ATTACH, attach, .surface = id, .buffer = win[p][i].shown ? 9 : 0, .scale = win[p][i].shown ? WIN_FX : 0,
            .dst_w = win[p][i].shown ? SW * WIN_FX : 0, .dst_h = win[p][i].shown ? SH * WIN_FX : 0);
        commit(q, id);
    } else switch (s->r[1] % 12) {
    case 0: case 1: case 2: case 3:
        PUT(q, WIN_WINDOW_PLACE, window_place, .surface = id, .what = WIN_PLACE_POS,
            .r = { ((int32_t)(s->r[2] % (SW + 20)) - 20) * WIN_FX, ((int32_t)(s->r[3] % (SH + 20)) - 20) * WIN_FX, 0, 0 });
        break;
    case 4: case 5: case 6:
        win[p][i].shown = s->r[2] % 5 != 0;
        /* B's are see-through, so they can be left out of a frame. */
        attach(q, id, !win[p][i].shown ? 0 : p == 1 ? 4 + s->r[3] % 3 : 1 + s->r[3] % 3);
        if (win[p][i].frames < 2 && s->r[4] % 2) {
            PUT(q, WIN_FRAME, frame, .surface = id, .want = 1 + s->r[4] / 2 % 3, .token = ++frames);
            win[p][i].frames++;
        }
        commit(q, id);
        break;
    case 7: PUT(q, WIN_WINDOW_ORDER, window_order, .surface = id, .below = s->r[2] % 2); break;
    case 8: case 9:
        /* A press elsewhere refuses it, so B may know of that one. */
        if (p == 1 && serial && !(vary & POINTER)) PUT(q, WIN_POINTER_CAPTURE, serial_req, .id = id, .serial = serial, .on = s->r[2] % 5 != 0);
        else PUT(q, WIN_SYNC, token, .token = s->r[2]);
        break;
    case 10: PUT(q, WIN_CURSOR, cursor, .surface = id, .shape = 1 + s->r[2] % 20); break;
    case 11: PUT(q, WIN_WINDOW_SET, window_set, .surface = id, .what = WIN_SET_FLAGS, .flags = s->r[2] % 2 ? WIN_F_NO_FOCUS : 0); break;
    }
    if (slow && p == 1 && no_room(s)) {
        if (no_room(s) == 1) fake.no_recv = 1;
        else fake.no_send = 1;
        reached.no_memory++;
    }
    go(q);
}

/* What is first. Of two at the same time what happens anyway. */
static uint64_t next(void) {
    uint64_t t = nstep < STEPS ? step[nstep].at : ~0ull;
    if (elsewhere && nkey < STEPS && typed[nkey].at < t) t = typed[nkey].at;
    if (down_code && up_at < t) t = up_at;
    if (trip.on && trip.back < t) t = trip.back;
    return t;
}
static void read_b(int most);
static void happen(void) {
    when = next();
    if (trip.on && trip.back == when) {
        trip.on = 0;
        tablet(trip.x, trip.y);
        return;
    }
    if (down_code && up_at == when) {
        let_go();
        return;
    }
    if (elsewhere && nkey < STEPS && typed[nkey].at == when) {
        if ((elsewhere & POINTER) && (!(elsewhere & KEYS) || nkey % 2)) go_elsewhere(nkey++);
        else type_one();
        return;
    }
    const struct step *s = &step[nstep++];
    switch (s->what) {
    case READ:
        for (int i = 0; i < ws.nclients; i++) reached.both += ws.client[i]->pid == 2 && ws.client[i]->read_after && out_waits(ws.client[i]);
        read_b(1 + (int)(s->r[0] % 6));
        break;
    case MOVE:
        if (s->r[0] % 2) ev(MOUSE, 2, s->r[1] % 2, (int32_t)(s->r[2] % 41) - 20), ev(MOUSE, 0, 0, 0);
        else {
            leave_b((int32_t)(s->r[1] % SW), (int32_t)(s->r[2] % SH), s->r[3]);
            if (!trip.on) tablet((int32_t)(s->r[1] % SW), (int32_t)(s->r[2] % SH));
        }
        break;
    case PRESS:
        let_go();
        when++;                                 /* after it, by the devices' own times */
        if (fake.now < when) fake.now = when;
        ev(MOUSE, 1, (uint16_t)(BTN_LEFT + s->r[0] % 2), 1);
        ev(MOUSE, 0, 0, 0);
        break;
    case RELEASE:
        ev(MOUSE, 1, BTN_LEFT, 0);
        ev(MOUSE, 1, BTN_LEFT + 1, 0);
        ev(MOUSE, 0, 0, 0);
        break;
    case WHEEL: ev(MOUSE, 2, 8, s->r[0] % 2 ? 1 : -1), ev(MOUSE, 0, 0, 0); break;
    case ASK: ask(s); break;
    case DIE: fake.dead = CHILD + 1; break;
    }
}

/* ---- what B sees ---- */
#define NOTES 20000
static struct seen { uint64_t at, time; char text[200]; } seen[2][NOTES];      /* when; a time it was told; what */
static int nseen[2];
static uint32_t page_seq;
static void note(int run, uint64_t at, uint64_t time, const char *f, ...) {
    struct seen *n = &seen[run][nseen[run] < NOTES - 1 ? nseen[run]++ : NOTES - 1];
    va_list ap;
    n->at = at;
    n->time = time;
    va_start(ap, f);
    vsnprintf(n->text, sizeof n->text, f, ap);
    va_end(ap);
}
static void words(char *to, size_t room, const void *from, size_t bytes) {
    uint32_t v;
    size_t n = 0;
    to[0] = 0;
    for (size_t i = 0; i + 4 <= bytes && n < room; i += 4) {
        memcpy(&v, (const uint8_t *)from + i, 4);
        n += (size_t)(v ? snprintf(to + n, room - n, " %x", v) : snprintf(to + n, room - n, "."));
    }
    CHECK(n < room);
}
static const struct win_state *page(void) {
    for (int i = 0; i < ws.nclients; i++)
        if (ws.client[i]->pid == 2) return ws.client[i]->state;
    abort();
}
/* What came for p, so many messages at most; what B got is noted as it is, with the time the server wrote it. PINGs are
 * answered. */
static void read_some(int run, int p, int most) {
    int32_t fds[WIN_PACKET_FDS];
    struct prog *q = &pr[p];
    while (most--) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)q->in, sizeof q->in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        if (sys_channel_read(q->ch, &m, 0)) return;
        if (p == 1) note(run, fake.read_at, 0, "packet");
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, q->in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        while (win_next(&rd, &rec) == WIN_C_OK) {
            if (rec.op == WIN_FATAL) {
                fprintf(stderr, "program %d: FATAL %u, op %x: %.*s\n", p, rec.f.fatal.code, rec.f.fatal.op, (int)rec.tail_len, (const char *)rec.tail);
                abort();
            }
            if (rec.op == WIN_PING) PUT(q, WIN_PONG, token, .token = rec.f.token.token);
            if (rec.op == WIN_FRAME_SHOWN || rec.op == WIN_FRAME_DRAW) win[p][rec.f.frame_event.surface - 1].frames = 0;
            if (p != 1) continue;
            if (rec.op == WIN_BUTTON && rec.f.button.down) serial = rec.f.button.serial;
            if (rec.op == WIN_KEY) CHECK(!"a key for B");
            /* Every byte of it: whatever a later event may tell besides. A time may be that of a turn, so it has one's
             * tolerance; a frame's is its own. */
            uint64_t *t = rec.op == WIN_POINTER ? &rec.f.pointer.time : rec.op == WIN_BUTTON ? &rec.f.button.time : rec.op == WIN_SCROLL ? &rec.f.scroll.time : 0, time = t ? *t : 0;
            char all[170];
            if (t) *t = 0;
            words(all, sizeof all, (const uint8_t *)&rec.f + sizeof(struct win_head), rec.msg->now - sizeof(struct win_head));
            note(run, fake.read_at, time, "%s%s", rec.msg->name, all);
        }
        for (uint64_t i = 0; i < m.nfds; i++) sys_close(fds[i]);
        if (q->w.len) go(q);
    }
}

static int run_now;
static void read_b(int most) { read_some(run_now, 1, most); }
static int child_there(void) {
    for (int i = 0; i < ws.nclients; i++)
        if (ws.client[i]->pid == CHILD + 1) return 1;
    return 0;
}
/* The child asks and never reads. */
static void fill_child(void) {
    const struct ws_client *c = 0;
    for (int i = 0; i < ws.nclients; i++)
        if (ws.client[i]->pid == CHILD + 1) c = ws.client[i];
    for (int i = 0; i < 1000 && !out_waits(c); i++) {
        PUT(&pr[CHILD], WIN_SYNC, token, .token = 1);
        go(&pr[CHILD]);
        CHECK(turn());
    }
    CHECK(out_waits(c));
}
static void run_scene(int run) {
    run_now = run;
    elsewhere = run ? vary : 0;
    nstep = nkey = down_code = child_gone = trip.on = 0;
    serial = frames = page_seq = 0;
    when = 0;
    memset(win, 0, sizeof win);
    up_with(3, SW, SH);
    ws.pace->every = PACE_EVERY_NS;
    ws.pace->n = PACE_RECENT;                   /* the frames so far took as long: how early one is begun stays the same */
    for (int i = 0; i < PACE_RECENT; i++) ws.pace->recent[i] = cost;
    ws.pace->window = PACE_SLACK_NS + cost;
    for (int p = 0; p <= PROGS; p++) {
        in(&pr[p], p + 1);
        for (uint32_t b = 1; b <= 3; b++) picture(&pr[p], b, b == 1 ? 60 : b == 2 ? 90 : 30, b == 1 ? 40 : b == 2 ? 30 : 70);
        for (uint32_t b = 4; b <= 6; b++)
            PUT(&pr[p], WIN_BUFFER_CREATE, buffer_create, .id = b, .pool = b - 3, .w = b == 4 ? 60 : b == 5 ? 90 : 30,
                .h_px = b == 4 ? 40 : b == 5 ? 30 : 70, .stride = (b == 4 ? 60 : b == 5 ? 90 : 30) * 4 + 64, .format = WIN_ARGB8888);
        PUT(&pr[p], WIN_BUFFER_CREATE, buffer_create, .id = 9, .pool = 1, .w = 8, .h_px = 8, .stride = 304, .format = WIN_ARGB8888);
        for (uint32_t i = 1; i <= (p < 3 ? WINS : 1); i++) window(&pr[p], i);
        if (p >= 3 && p < PROGS) PUT(&pr[p], WIN_INPUT_AREA, rects, .surface = 1);
        go(&pr[p]);
        CHECK(turn());
        read_some(run, p, 1000);
    }
    if (child_full) fill_child();
    nseen[run] = 0;
    fake.flush_ns = cost;
    fake.queue = slow ? FEW : 0;
    fake.poor = pr[1].ch;
    fake.next = next;
    fake.happen = happen;
    int had = 0;
    for (int last = 0; !last;) {
        int no_more = next() == ~0ull;
        CHECK(turn());
        last = no_more && fake.deadline == WS_NEVER;
        CHECK(!ws.seat->stale && chosen());     /* nothing is left for the next wake-up to tell */
        for (int p = 0; p < PROGS; p++) if (p != 1 || !slow) read_some(run, p, 1000);
        for (int i = 0; i < ws.nclients; i++) reached.waited += slow && ws.client[i]->pid == 2 && out_waits(ws.client[i]);
        const struct win_state *s = page();
        if (s->seq != page_seq) {
            page_seq = s->seq;
            char all[190];
            words(all, sizeof all, s, sizeof *s);
            note(run, fake.now, 0, "page%s", all);
        }
        if (!child_gone) {
            struct c2o_msg m = { (uint64_t)(uintptr_t)pr[PROGS].in, sizeof pr[PROGS].in, 0, 0, 0, 0 };
            while (!child_full && !sys_channel_read(pr[PROGS].ch, &m, 0)) m.len = sizeof pr[PROGS].in;
            /* Who holds the other end can wait for that. */
            if (!child_there()) child_gone = 1, note(run, fake.now, 0, "the child's connection closed");
        }
        int has = ws.seat->capture && ws.seat->capture->client->pid == 2;
        reached.captured += has && !had;
        had = has;
        for (int i = 0; i < ws.nclients; i++)
            if (ws.client[i]->pid == 2) for (int k = 0; k < WINS; k++) reached.left_out += win[1][k].shown && scene_left_out(&ws.client[i]->surface[k]);
    }
    fake.next = 0;
    if (slow) read_b(1000);
    fake.no_recv = fake.no_send = 0;
    fake.queue = fake.poor = 0;
    fake.flush_ns = 0;
    for (int p = 0; p <= PROGS; p++) end(&pr[p]);
    fake.dead = 0;
    CHECK(turn());
    CHECK(turn());
    down();
}

/* Times are the same, or as late as the work may make them. */
static int near(uint64_t a, uint64_t b) { return a == b || (cost && (a < b ? b - a : a - b) <= LATE); }
static int same(const struct seen *a, const struct seen *b) { return near(a->at, b->at) && near(a->time, b->time) && !strcmp(a->text, b->text); }
static void differs(uint32_t n, int i) {
    static const char *const what[] = { "keys", "the pointer", "both" };
    fprintf(stderr, "scene %u (%s elsewhere, a frame takes %llu us%s%s): B sees it\n", n, what[vary - 1], (unsigned long long)cost / 1000,
            slow ? ", B is slow" : "", child_full ? ", the child reads nothing" : "");
    for (int k = i ? i - 1 : 0; k <= i; k++)
        for (int run = 0; run < 2; run++) {
            const struct seen *s = &seen[run][k];
            if (k < nseen[run]) fprintf(stderr, "  %s %llu %llu %s\n", run ? "with:   " : "without:", (unsigned long long)s->at, (unsigned long long)s->time, s->text);
        }
}

int main(int argc, char **argv) {
    uint32_t scenes = argc > 1 ? (uint32_t)atol(argv[1]) : 960, bad = 0;
    size_t notes = 0;
    for (uint32_t n = 1; n <= scenes && bad < 5; n++) {
        /* Every kind with every other, in turn. */
        child_full = n % 2;
        vary = 1 + (int)(n / 2 % 3);
        cost = n / 6 % 2 * COST;
        slow = (int)(n / 12 % 2);
        scene(n);
        reached.full += child_full;
        for (int run = 0; run < 2; run++) {
            run_scene(run);
            CHECK(nseen[run] < NOTES - 1);
            notes += (size_t)nseen[run];
        }
        int i = 0;
        while (i < nseen[0] && i < nseen[1] && same(&seen[0][i], &seen[1][i])) i++;
        CHECK(i == nseen[0] && i == nseen[1]);
        if (i < nseen[0] || i < nseen[1]) differs(n, i), bad++;
    }
    printf("quiet: %u scenes twice, %d keys typed, %ld trips of the pointer, %ld clicks elsewhere, %ld other ways to leave B, B was told %zu things; %ld captures, %ld turns with a "
           "window left out, %ld with a full channel, %ld times no memory, %ld both\n", scenes, typed_n, reached.trips, reached.clicks, reached.left, notes, reached.captured,
           reached.left_out, reached.waited, reached.no_memory, reached.both);
    CHECK(argc > 1 || (typed_n > 10000 && reached.trips > 2000 && reached.clicks > 500 && reached.left > 300 && reached.captured > 50 && reached.left_out > 100 &&
                       reached.waited > 1000 && reached.no_memory > 1000 && reached.both > 500));
    CHECK_DONE("test_ws_quiet");
}
