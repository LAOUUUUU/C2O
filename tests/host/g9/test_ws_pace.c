/* The pace of frames (G9.3): when one is made, which FRAME requests it answers
 * and how, how early it is begun, and the times kept for the line the server
 * prints. Our own code. */
#include "ws_prog.h"

#define EVERY PACE_EVERY_NS
/* The frames' times count here, and nothing happens by itself. */
static void start(void) {
    up();
    ws.pace->every = EVERY;
    fake.now = 10 * EVERY + 1;                  /* right after a frame's time; nothing was made for the next */
}
static void frame(struct prog *p, uint32_t s, uint64_t token, uint32_t want) {
    PUT(p, WIN_FRAME, frame, .surface = s, .want = want, .token = token);
}
static void all_new(struct prog *p, uint32_t s) { PUT(p, WIN_DAMAGE, rects, .surface = s, .all = 1); }

/* What p was told of frames: "S11 X12 D12": shown, never shown, draw. */
static uint64_t told_time;
static const char *told(struct prog *p) {
    static char line[4096];
    int32_t fds[WIN_PACKET_FDS];
    size_t n = 0;
    line[0] = 0;
    for (;;) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)p->in, sizeof p->in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        if (sys_channel_read(p->ch, &m, 0)) return line;
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, p->in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        while (win_next(&rd, &rec) == WIN_C_OK) {
            const struct win_frame_event *e = &rec.f.frame_event;
            char c = rec.op == WIN_FRAME_DRAW ? 'D' : rec.op != WIN_FRAME_SHOWN ? 0 : e->flags == WIN_SHOWN_HANDED ? 'S' :
                     e->flags == WIN_SHOWN_DISCARDED ? 'X' : '?';
            if (!c) continue;
            n += (size_t)snprintf(line + n, sizeof line - n, "%s%c%llu", n ? " " : "", c, (unsigned long long)e->token);
            if (c != 'X') told_time = e->time;
            else CHECK(!e->time);
        }
    }
}
static void one_window(struct prog *p, int32_t pid) {
    in(p, pid);
    window(p, 1);
    picture(p, 1, 40, 30);
    attach(p, 1, 1);
}

static void test_times(void) {
    start();
    one_window(&A, 100);
    commit(&A, 1);
    go(&A);
    unsigned n = fake.flushes;
    turn();
    CHECK(fake.flushes == n);                   /* it waits for its time: 7 ms before the next one */
    turn();
    CHECK(fake.deadline == 11 * EVERY - PACE_WINDOW_NS);
    fake.now = 11 * EVERY - PACE_WINDOW_NS - 1;
    turn();
    CHECK(fake.flushes == n);
    fake.now++;
    turn();
    CHECK(fake.flushes == n + 1);
    turn();
    CHECK(fake.deadline == WS_NEVER);           /* nothing more: asleep */
    /* Only one for each time, however much comes. */
    all_new(&A, 1);
    commit(&A, 1);
    go(&A);
    turn();
    turn();
    CHECK(fake.flushes == n + 1 && fake.deadline == 12 * EVERY - PACE_WINDOW_NS);
    fake.now = 12 * EVERY - PACE_WINDOW_NS;
    turn();
    CHECK(fake.flushes == n + 2);
    /* What comes inside the window, with nothing made for that time: at once. */
    fake.now = 20 * EVERY - 1000;
    all_new(&A, 1);
    commit(&A, 1);
    go(&A);
    turn();
    CHECK(fake.flushes == n + 3);
    /* Woken too late for it: shown at once, not a time later. And the next one is
     * for the next time there is. */
    fake.now = 25 * EVERY + 10;
    all_new(&A, 1);
    commit(&A, 1);
    go(&A);
    turn();
    CHECK(fake.flushes == n + 3);
    fake.now = 26 * EVERY + 3000000;
    turn();
    CHECK(fake.flushes == n + 4);
    n++;
    all_new(&A, 1);
    commit(&A, 1);
    go(&A);
    turn();
    turn();
    CHECK(fake.flushes == n + 3 && fake.deadline == 27 * EVERY - PACE_WINDOW_NS);
    fake.now = fake.deadline;
    turn();
    n++;
    /* Nobody waits any more: the time chosen for them is forgotten. */
    in(&B, 101);
    window(&B, 1);
    frame(&B, 1, 1, WIN_WANT_DRAW);
    commit(&B, 1);
    go(&B);
    turn();
    CHECK(ws.pace->next == 28);
    end(&B);
    turn();
    turn();
    CHECK(!ws.pace->next && fake.deadline == WS_NEVER && fake.flushes == n + 3);
    /* The screen was busy when its time came: again after the pause, and it still counts for then. */
    fake.now = 30 * EVERY - 1000;
    all_new(&A, 1);
    frame(&A, 1, 5, WIN_WANT_SHOWN);
    commit(&A, 1);
    go(&A);
    fake.flush_result = WS_AGAIN;
    turn();
    turn();
    CHECK(fake.flushes == n + 3 && fake.deadline == fake.now + WS_RETRY_NS);
    CHECK_STR(told(&A), "");
    fake.now += WS_RETRY_NS;
    turn();
    CHECK(fake.flushes == n + 4 && ws.pace->made == 30);
    CHECK_STR(told(&A), "S5");
    end(&A);
    down();
}

static void test_answers(void) {
    start();
    one_window(&A, 100);
    frame(&A, 1, 11, WIN_WANT_SHOWN | WIN_WANT_DRAW);
    frame(&A, 1, 12, WIN_WANT_DRAW);
    commit(&A, 1);
    frame(&A, 1, 13, WIN_WANT_SHOWN);           /* for the next commit, which hasn't come */
    go(&A);
    turn();
    CHECK_STR(told(&A), "");
    fake.now = 11 * EVERY - 5;
    turn();
    CHECK_STR(told(&A), "S11 D12");
    CHECK(told_time == 11 * EVERY - 5);
    fake.now = 12 * EVERY - 5;
    turn();
    CHECK_STR(told(&A), "");
    /* Three commits for one frame: only the last is ever shown. In order. */
    all_new(&A, 1);
    commit(&A, 1);
    frame(&A, 1, 14, WIN_WANT_SHOWN | WIN_WANT_DRAW);
    commit(&A, 1);
    frame(&A, 1, 15, WIN_WANT_SHOWN);
    commit(&A, 1);
    go(&A);
    turn();
    CHECK_STR(told(&A), "X13 X14 D14 S15");
    /* Nothing looks different: no frame is drawn, but who asked is told. */
    unsigned n = fake.flushes, counted = ws.pace->n;
    uint64_t frames = ws.stats.frames;
    frame(&A, 1, 16, WIN_WANT_SHOWN);
    commit(&A, 1);
    go(&A);
    turn();
    turn();
    CHECK(fake.deadline == 13 * EVERY - PACE_WINDOW_NS);
    CHECK_STR(told(&A), "");
    fake.now = 13 * EVERY - 5;
    turn();
    CHECK_STR(told(&A), "S16");
    CHECK(fake.flushes == n && ws.stats.frames == frames && ws.pace->n == counted);
    /* A window without content, and a kind of surface that isn't shown yet:
     * never shown, but the asking goes on at the same pace. */
    fake.now = 14 * EVERY - 5;
    attach(&A, 1, 0);
    frame(&A, 1, 17, WIN_WANT_SHOWN | WIN_WANT_DRAW);
    commit(&A, 1);
    PUT(&A, WIN_SURFACE_CREATE, surface_create, .id = 2, .role = WIN_ROLE_SUB, .parent = 1);
    attach(&A, 2, 1);
    frame(&A, 2, 18, WIN_WANT_SHOWN | WIN_WANT_DRAW);
    commit(&A, 2);
    go(&A);
    turn();
    CHECK_STR(told(&A), "X17 D17 X18 D18");
    CHECK(!ws.pace->waiting);
    /* Five times in a row, never more than four at once. The last FRAME_DRAW
     * of a surface takes the place of those before it (win_proto.h). */
    for (uint32_t i = 0; i < 5; i++) {
        for (uint32_t k = 0; k < WIN_MAX_FRAMES; k++) frame(&A, 1, 100 + k, WIN_WANT_DRAW);
        commit(&A, 1);
        go(&A);
        fake.now += EVERY;
        turn();
        CHECK_STR(told(&A), "D103");
    }
    end(&A);
    down();
}

/* Who waits may go in any order; the others are still told. */
static void test_gone(void) {
    for (uint32_t gone = 1; gone <= 3; gone++) {
        start();
        in(&A, 100);
        in(&B, 101);
        for (uint32_t i = 1; i <= 3; i++) {
            window(&A, i);
            frame(&A, i, i, WIN_WANT_DRAW);
            commit(&A, i);
        }
        go(&A);
        window(&B, 1);
        frame(&B, 1, 9, WIN_WANT_DRAW);
        commit(&B, 1);
        go(&B);
        turn();
        PUT(&A, WIN_SURFACE_DESTROY, id, .id = gone);
        go(&A);
        fake.now = 11 * EVERY - 5;
        turn();
        CHECK_STR(told(&A), gone == 1 ? "D2 D3" : gone == 2 ? "D1 D3" : "D1 D2");
        CHECK_STR(told(&B), "D9");
        /* And a whole program. */
        frame(&A, gone % 3 + 1, 5, WIN_WANT_DRAW);
        commit(&A, gone % 3 + 1);
        go(&A);
        frame(&B, 1, 10, WIN_WANT_DRAW);
        commit(&B, 1);
        go(&B);
        turn();
        end(&A);
        turn();
        CHECK(ws.nclients == 1);
        fake.now = 12 * EVERY - 5;
        turn();
        CHECK_STR(told(&B), "D10");
        end(&B);
        down();
    }
    /* What is kept of a surface goes with it, however many come and go; and a new
     * one doesn't find what was known of the last: it is drawn whole. */
    start();
    ws.pace->every = 0;
    in(&A, 100);
    picture(&A, 1, 40, 30);
    for (uint32_t i = 1; i <= 6000; i++) {
        window(&A, i);
        attach(&A, i, 1);
        CHECK(!win_put(&A.w, WIN_DAMAGE, &(struct win_rects){ .surface = i, .count = 1 },
                       &(struct win_piece){ &(struct win_rect){ 0, 0, 256, 256 }, sizeof(struct win_rect) }, 1, 0, 0));
        commit(&A, i);
        if (i == 6000) break;
        PUT(&A, WIN_SURFACE_DESTROY, id, .id = i);
        if (i % 150 == 0) {
            go(&A);
            turn();
            events(&A);
            CHECK(!fatal.code);
        }
    }
    go(&A);
    turn();
    SHOWS({ 1, 140, 85, 40, 30 });
    end(&A);
    down();
    /* Too many see-through windows of one program: the lowest isn't drawn, and is
     * told so. */
    start();
    ws.pace->every = 0;
    in(&A, 100);
    picture(&A, 1, W, H);
    for (uint32_t i = 1; i <= 12; i++) {
        window(&A, i);
        PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = i + 1, .pool = 1, .w = W, .h_px = H, .stride = W * 4 + 64, .format = WIN_ARGB8888);
        attach(&A, i, i + 1);
        if (i == 1 || i == 12) frame(&A, i, i, WIN_WANT_SHOWN);
        commit(&A, i);
    }
    go(&A);
    turn();
    CHECK_STR(told(&A), "X1 S12");
    CHECK(scene_left_out(ws.scene.bottom) && !scene_left_out(ws.scene.top));
    end(&A);
    down();
    /* Nothing of it is on the screen: never shown. Beside the screen, a part of the
     * picture where there is none, a mask, less than a pixel. Nor is it there for the
     * pointer. */
    start();
    ws.pace->every = 0;
    in(&A, 100);
    window(&A, 1);
    picture(&A, 1, 40, 30);
    PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 2, .pool = 1, .w = 40, .h_px = 30, .stride = 40 * 4, .format = WIN_A8);
    for (int kind = 0; kind < 6; kind++) {
        uint32_t part;
        PUT(&A, WIN_WINDOW_PLACE, window_place, .surface = 1, .what = WIN_PLACE_POS,
            .r = { kind == 1 ? W * 256 : 0, kind == 2 ? -30 * 256 : 0, 0, 0 });
        struct win_attach q = { .surface = 1, .buffer = kind == 3 ? 2 : 1, .scale = 256 };
        if (kind == 4) q.src = (struct win_rect){ 40 * 256, 0, 256, 256 };
        if (kind == 5) q.dst_w = q.dst_h = 1;
        CHECK(!win_put(&A.w, WIN_ATTACH, &q, 0, 0, 0, 0));
        frame(&A, 1, 1, WIN_WANT_SHOWN);
        commit(&A, 1);
        go(&A);
        turn();
        CHECK_STR(told(&A), kind ? "X1" : "S1");
        /* Where its corner is, though for two kinds that isn't on the screen. */
        CHECK((scene_at(&ws.scene, kind == 1 ? W : 0, kind == 2 ? -30 : 0, &part) != 0) == (kind < 3));
    }
    end(&A);
    down();
    /* A program whose own room is full can't have it. */
    start();
    in(&A, 100);
    window(&A, 1);
    go(&A);
    turn();
    void *p;
    for (size_t n = 1 << 20; n > 16; n /= 2)
        while ((p = heap_alloc(n, &ws.client[0]->room))) {}
    commit(&A, 1);
    go(&A);
    turn();
    events(&A);
    CHECK(fatal.code == WIN_E_MEMORY && fatal.op == WIN_COMMIT);
    end(&A);
    down();
}

static void took(uint64_t compose, uint64_t flush) { pace_made(&ws, 1, 1000, 1000 + compose, 1000 + compose + flush); }
static void test_window(void) {
    start();
    struct pace *p = ws.pace;
    p->n = 0;
    memset(p->took, 0, sizeof p->took);
    CHECK(pace_took(p, PACE_WORK, 95) == 0);
    for (int i = 0; i < PACE_RECENT - 1; i++) took(400000, 600000);
    CHECK(p->window == PACE_WINDOW_NS);         /* too few to say */
    took(400000, 600000);
    CHECK(p->window == 1000000 + PACE_SLACK_NS);
    CHECK(pace_took(p, PACE_COMPOSE, 50) >= 400 && pace_took(p, PACE_COMPOSE, 50) < 425 &&
          pace_took(p, PACE_FLUSH, 95) >= 600 && pace_took(p, PACE_FLUSH, 95) < 638 && pace_took(p, PACE_WORK, 95) >= 1000);
    /* Three slow ones of 64 are less than 5 of 100; a fourth isn't. */
    for (int i = 0; i < 3; i++) took(0, 5000000);
    CHECK(p->window == 1000000 + PACE_SLACK_NS);
    took(0, 4000000);
    CHECK(p->window == 4000000 + PACE_SLACK_NS);
    for (int i = 0; i < 64; i++) took(10000000, 20000000);
    CHECK(p->window == EVERY * 3 / 4);          /* never all of the time */
    for (int i = 0; i < 64; i++) took(10000, 20000);
    CHECK(p->window == 30000 + PACE_SLACK_NS);
    /* The next frame is begun that long before its time. */
    fake.now = 50 * EVERY + 10;
    turn();
    scene_damage(&ws.scene, (struct ws_box){ 0, 0, 1, 1 });
    turn();
    CHECK(fake.deadline == 51 * EVERY - PACE_SLACK_NS - 30000);
    /* Every time from nothing to longer than anything: at most a 16th too long. */
    int wrong = 0;
    for (uint64_t us = 0; us < 3000000; us += 1 + us / 37) {
        p->n = 0;
        memset(p->took, 0, sizeof p->took);
        took(us * 1000 + 999, 0);
        uint32_t v = pace_took(p, PACE_COMPOSE, 50);
        wrong |= us < (1u << 20) ? v < us || v > us + us / 16 : v != (1u << 20) - 1;
    }
    CHECK(!wrong);
    /* The middle of 1 to 100, and the 95th. */
    p->n = 0;
    memset(p->took, 0, sizeof p->took);
    for (uint64_t i = 1; i <= 100; i++) took((101 - i) * 100, i * 1000);
    CHECK(pace_took(p, PACE_FLUSH, 50) == 51 && pace_took(p, PACE_FLUSH, 95) == 95 && pace_took(p, PACE_FLUSH, 100) == 103 &&
          pace_took(p, PACE_COMPOSE, 50) == 5);
    down();
}

/* Programs that draw whenever they are told, on a clock that runs: one frame for each time,
 * every request answered once and in order. */
static void test_running(void) {
    static uint64_t next[2], shown[2];
    start();
    fake.sleeps = 1;
    struct prog *p[2] = { &A, &B };
    for (int k = 0; k < 2; k++) {
        one_window(p[k], 100 + k);
        frame(p[k], 1, next[k] = 1, 3);
        commit(p[k], 1);
        go(p[k]);
        shown[k] = 0;
    }
    uint64_t frames = ws.stats.frames, from = fake.now;
    int wrong = 0;
    for (int i = 0; i < 1000; i++) {
        turn();
        for (int k = 0; k < 2; k++) {
            char want[64];
            const char *t = told(p[k]);
            if (!*t) continue;
            snprintf(want, sizeof want, "S%llu D%llu", (unsigned long long)next[k], (unsigned long long)next[k]);
            wrong |= strcmp(t, want) != 0;
            shown[k]++;
            all_new(p[k], 1);
            frame(p[k], 1, ++next[k], 3);
            commit(p[k], 1);
            go(p[k]);
        }
    }
    uint64_t made = ws.stats.frames - frames, time = (fake.now - from) / EVERY;
    CHECK(!wrong && made > 400 && shown[0] == made && shown[1] == made && (made == time || made == time + 1));
    end(&A);
    end(&B);
    down();
}

int main(void) {
    test_times();
    test_answers();
    test_gone();
    test_window();
    test_running();
    CHECK_DONE("test_ws_pace");
}
