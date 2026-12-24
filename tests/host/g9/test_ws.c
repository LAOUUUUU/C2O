/* The window server on the host: the real loop, session, scene and drawing over
 * fake.c's machine. Programs here write their packets with the real codec and
 * read the answers with it. Our own code. */
#include "ws_prog.h"

/* ---- the tests ---- */
static void test_hello(void) {
    up();
    CHECK(fake.flushes == 1 && fake.deadline == 0);     /* the desktop is drawn without anyone asking */
    BLACK();
    in(&A, 100);
    CHECK(welcome.version == 1 && welcome.state_bytes == sizeof(struct win_state) && welcome.max_surfaces == 512 &&
          welcome.max_buffers == 1024 && welcome.max_pools == 128 && welcome.max_offers == 16 &&
          welcome.max_pool_bytes == 256u << 20);
    CHECK(output.id == WS_OUTPUT_ID && output.flags == WIN_OUT_PRIMARY && output.place.w == W * 256 &&
          output.place.h == H * 256 && output.work.w == W * 256 && output.scale == 256 && output.px_w == W && output.px_h == H);
    CHECK(settings.text_scale == 256 && settings.repeat_ms && settings.flags == WIN_PREF_DARK);
    CHECK(turn() && fake.deadline == WS_NEVER);         /* nothing to do: asleep */
    CHECK(fake.flushes == 1);
    PUT(&A, WIN_SYNC, token, .token = 77);
    go(&A);
    turn();
    CHECK_STR(events(&A), "DONE");
    CHECK(done == 77);
    /* A server speaks 1: a program that also knows more is welcome. */
    begin(&B, 101);
    PUT(&B, WIN_HELLO, hello, .magic = WIN_MAGIC, .version_min = 1, .version_max = 9);
    go(&B);
    turn();
    CHECK_STR(events(&B), "WELCOME SETTINGS OUTPUT");
    CHECK(ws.nclients == 2);
    end(&A);
    end(&B);
    turn();
    CHECK(ws.nclients == 0);
    down();
}

static void test_order(void) {
    up();
    begin(&A, 100);
    attach(&A, 1, 1);
    commit(&A, 1);
    FAILS(&A, WIN_E_ORDER, WIN_ATTACH);                 /* nothing before HELLO */
    begin(&A, 100);
    PUT(&A, WIN_SYNC, token, .token = 1);
    FAILS(&A, WIN_E_ORDER, WIN_SYNC);
    in(&A, 100);
    hello(&A);
    FAILS(&A, WIN_E_ORDER, WIN_HELLO);                  /* and it comes once */
    begin(&A, 100);
    PUT(&A, WIN_HELLO, hello, .magic = WIN_MAGIC, .version_min = 2, .version_max = 3);
    FAILS(&A, WIN_E_VERSION, WIN_HELLO);
    /* Another process on the channel, also for the first packet. */
    begin(&A, 100);
    hello(&A);
    CHECK(!send_as(&A, 101));
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_ORDER);
    end(&A);
    /* Asked for later, but known: checked, then nothing. Its descriptors close. */
    in(&A, 100);
    int32_t fd = fake_pipe();
    int before = fake_left();
    PUT(&A, WIN_PONG, token, .token = 1);
    PUT(&A, WIN_OFFER_SENT, offer_done, .id = 9, .ok = 1, .transfer = 1);
    CHECK(!win_put(&A.w, WIN_OFFER_READ, &(struct win_offer_io){ .id = WIN_SERVER_ID, .transfer = 1 }, 0, 0, &fd, 1));
    go(&A);
    turn();
    CHECK_STR(events(&A), "");
    CHECK(fake_left() == before - 1 && ws.client[0]->pong == 1);
    end(&A);
    down();
}

static void test_picture(void) {
    up();
    in(&A, 100);
    window(&A, 1);
    go(&A);
    turn();
    CHECK_STR(events(&A), "CONFIGURE");
    CHECK(conf.surface == 1 && conf.serial == 1 && !conf.r.w && !conf.r.h && conf.scale == 256 && conf.output == WS_OUTPUT_ID);
    CHECK(fake.flushes == 1);                           /* an empty window shows nothing */
    BLACK();
    picture(&A, 1, 100, 60);
    attach(&A, 1, 1);
    PUT(&A, WIN_DAMAGE, rects, .surface = 1, .all = 1);
    go(&A);
    turn();
    BLACK();                                            /* only COMMIT makes it current */
    CHECK(fake.flushes == 1);
    commit(&A, 1);
    PUT(&A, WIN_SYNC, token, .token = 5);
    go(&A);
    turn();
    SHOWS({ 1, 110, 70, 100, 60 });                     /* in the middle, and nothing else touched */
    CHECK(fake.flushes == 2 && fake.last_box.x0 == 110 && fake.last_box.y0 == 70 && fake.last_box.x1 == 210 &&
          fake.last_box.y1 == 130);
    CHECK_STR(events(&A), "DONE");                      /* shown by then; the picture is still in use */
    CHECK(fake.deadline == WS_NEVER);

    /* A smaller one: its place stays, what it uncovers is black again. */
    picture(&A, 2, 40, 80);
    attach(&A, 1, 2);
    commit(&A, 1);
    go(&A);
    turn();
    SHOWS({ 2, 110, 70, 40, 80 });
    CHECK_STR(events(&A), "BUFFER_RELEASE");
    CHECK(released == 1);
    /* The same picture again: it is still shown, so it isn't released. Nor is one
     * that was never committed. */
    attach(&A, 1, 1);
    attach(&A, 1, 2);
    commit(&A, 1);
    commit(&A, 1);
    go(&A);
    turn();
    SHOWS({ 2, 110, 70, 40, 80 });
    CHECK_STR(events(&A), "");
    /* Nothing attached: not shown. It comes back where it was. */
    attach(&A, 1, 0);
    commit(&A, 1);
    go(&A);
    turn();
    BLACK();
    CHECK_STR(events(&A), "BUFFER_RELEASE");
    CHECK(released == 2);
    attach(&A, 1, 1);
    commit(&A, 1);
    go(&A);
    turn();
    SHOWS({ 1, 110, 70, 100, 60 });
    CHECK_STR(events(&A), "");
    end(&A);
    turn();
    BLACK();                                            /* its window goes with it */
    down();
}

static void test_several(void) {
    up();
    in(&A, 100);
    in(&B, 101);
    window(&A, 1);
    picture(&A, 1, 100, 60);
    attach(&A, 1, 1);
    commit(&A, 1);
    go(&A);
    turn();
    window(&B, 1);
    picture(&B, 2, 40, 100);
    attach(&B, 1, 2);
    commit(&B, 1);
    go(&B);
    turn();
    SHOWS({ 1, 110, 70, 100, 60 }, { 2, 140, 50, 40, 100 });
    /* The lower one changes: still below. */
    window(&A, 7);
    picture(&A, 3, 120, 60);
    attach(&A, 1, 3);
    commit(&A, 1);
    go(&A);
    turn();
    SHOWS({ 3, 110, 70, 120, 60 }, { 2, 140, 50, 40, 100 });
    /* A third, from the first program, on top of both; then the middle goes. */
    picture(&A, 4, 20, 20);
    attach(&A, 7, 4);
    commit(&A, 7);
    go(&A);
    turn();
    SHOWS({ 3, 110, 70, 120, 60 }, { 2, 140, 50, 40, 100 }, { 4, 150, 90, 20, 20 });
    end(&B);
    turn();
    SHOWS({ 3, 110, 70, 120, 60 }, { 4, 150, 90, 20, 20 });
    CHECK(ws.scene.top == ws.scene.bottom->above && !ws.scene.top->above && !ws.scene.bottom->below);
    /* Other kinds of surface aren't shown yet, and harm nothing. */
    PUT(&A, WIN_SURFACE_CREATE, surface_create, .id = 8, .role = WIN_ROLE_POPUP, .parent = 7);
    attach(&A, 8, 1);
    commit(&A, 8);
    go(&A);
    turn();
    SHOWS({ 3, 110, 70, 120, 60 }, { 4, 150, 90, 20, 20 });
    CHECK_STR(events(&A), "CONFIGURE CONFIGURE BUFFER_RELEASE");   /* one for each window */
    CHECK(ws.nclients == 1);
    end(&A);
    down();
}

/* Sizes and parts: `q` with the buffer 1 of 100x60 as a window's content. */
static void shown_as(struct win_attach q) {
    window(&A, ++q.surface);
    CHECK(!win_put(&A.w, WIN_ATTACH, &q, 0, 0, 0, 0));
    commit(&A, q.surface);
    go(&A);
    turn();
}
static void hide(uint32_t s) {
    attach(&A, s, 0);
    commit(&A, s);
    go(&A);
    turn();
}
static void test_sizes(void) {
    up();
    in(&A, 100);
    picture(&A, 1, 100, 60);
    /* A part of it: from 10, 20 on. */
    shown_as((struct win_attach){ .surface = 0, .buffer = 1, .scale = 256, .src = { 2560, 5120, 50 * 256, 30 * 256 } });
    SHOWS({ 1, 135, 85, 50, 30, 10, 20 });
    hide(1);
    /* Twice the pixels a unit: half as large. Drawn one to one until G9.7. */
    shown_as((struct win_attach){ .surface = 1, .buffer = 1, .scale = 512 });
    SHOWS({ 1, 135, 85, 50, 30 });
    hide(2);
    shown_as((struct win_attach){ .surface = 2, .buffer = 1, .scale = 256, .dst_w = 30 * 256, .dst_h = 200 * 256 });
    SHOWS({ 1, 145, 0, 30, 60 });
    hide(3);
    /* A part that reaches past the picture, one all outside, the farthest. */
    shown_as((struct win_attach){ .surface = 3, .buffer = 1, .scale = 256, .src = { 90 * 256, 0, 100 * 256, 60 * 256 } });
    SHOWS({ 1, 110, 70, 10, 60, 90, 0 });
    hide(4);
    shown_as((struct win_attach){ .surface = 4, .buffer = 1, .scale = 256, .src = { 100 * 256, 0, 256, 256 } });
    BLACK();
    hide(5);
    shown_as((struct win_attach){ .surface = 5, .buffer = 1, .scale = 128,
                                  .src = { WIN_FX_MAX, WIN_FX_MAX, WIN_FX_MAX, WIN_FX_MAX } });
    BLACK();
    hide(6);
    shown_as((struct win_attach){ .surface = 6, .buffer = 1, .scale = 2048, .src = { 0, 0, 1, 1 } });   /* less than a pixel */
    BLACK();
    attach(&A, 7, 1);                                   /* its place comes with the first real content */
    commit(&A, 7);
    go(&A);
    turn();
    SHOWS({ 1, 110, 70, 100, 60 });
    hide(7);
    shown_as((struct win_attach){ .surface = 7, .buffer = 1, .scale = 256, .dst_w = WIN_FX_MAX, .dst_h = WIN_FX_MAX });
    SHOWS({ 1, 0, 0, 100, 60 });
    hide(8);
    /* Larger than the screen: from its corner. */
    picture(&A, 2, 500, 30);
    shown_as((struct win_attach){ .surface = 8, .buffer = 2, .scale = 256 });
    SHOWS({ 2, 0, 85, 320, 30 });
    hide(9);
    picture(&A, 3, 10, 700);
    shown_as((struct win_attach){ .surface = 9, .buffer = 3, .scale = 256 });
    SHOWS({ 3, 155, 0, 10, 200 });
    hide(10);
    /* A mask has no colour; the rows above are 0xab......: only colour is shown. */
    PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 4, .pool = 1, .w = 100, .h_px = 60, .stride = 100, .format = WIN_A8);
    shown_as((struct win_attach){ .surface = 10, .buffer = 4, .scale = 256 });
    BLACK();
    hide(11);
    /* A buffer that starts inside its pool: four rows down (464 bytes each). */
    PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 5, .pool = 1, .offset = 464 * 4, .w = 100, .h_px = 50, .stride = 464,
        .format = WIN_ARGB8888);
    shown_as((struct win_attach){ .surface = 11, .buffer = 5, .scale = 256 });
    SHOWS({ 1, 110, 75, 100, 50, 0, 4 });
    CHECK(ws.nclients == 1);
    end(&A);
    down();
}

static void test_ids(void) {
    up();
#define TRY(want, about, ...) do { in(&A, 100); __VA_ARGS__; FAILS(&A, want, about); } while (0)
    TRY(WIN_E_ID, WIN_SURFACE_CREATE, window(&A, 5); window(&A, 5));
    TRY(WIN_E_ID, WIN_SURFACE_CREATE, window(&A, 5); window(&A, 4));
    TRY(WIN_E_ID, WIN_POOL_CREATE, picture(&A, 5, 9, 9); picture(&A, 5, 9, 9));
    TRY(WIN_E_ID, WIN_BUFFER_CREATE, picture(&A, 5, 9, 9);
        PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 5, .pool = 5, .w = 1, .h_px = 1, .stride = 4, .format = 1));
    TRY(WIN_E_ID, WIN_BUFFER_CREATE, picture(&A, 5, 9, 9);
        PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 6, .pool = 7, .w = 1, .h_px = 1, .stride = 4, .format = 1));
    TRY(WIN_E_ID, WIN_SURFACE_CREATE, window(&A, 2);
        PUT(&A, WIN_SURFACE_CREATE, surface_create, .id = 5, .role = WIN_ROLE_SUB, .parent = 4));
    TRY(WIN_E_ID, WIN_ATTACH, attach(&A, 1, 0));
    TRY(WIN_E_ID, WIN_ATTACH, window(&A, 1); attach(&A, 1, 1));
    TRY(WIN_E_ID, WIN_COMMIT, window(&A, 1); commit(&A, 2));
    TRY(WIN_E_ID, WIN_DAMAGE, window(&A, 2); PUT(&A, WIN_DAMAGE, rects, .surface = 3, .all = 1));
    /* What it did before the wrong one still ends with it. */
    BLACK();
    /* Found wherever it is in the table. */
    in(&A, 100);
    for (uint32_t i = 1; i <= 9; i++) window(&A, i * 3);
    for (uint32_t i = 1; i <= 9; i++) commit(&A, i * 3);
    go(&A);
    turn();
    CHECK_STR(events(&A), "CONFIGURE CONFIGURE CONFIGURE CONFIGURE CONFIGURE CONFIGURE CONFIGURE CONFIGURE CONFIGURE");
    CHECK(conf.serial == 1 && conf.surface == 27);
    end(&A);
    down();
}

static void many(uint32_t n, int kind) {
    int32_t fd = kind == 0 ? fake_shm(4096) : -1;
    in(&A, 100);
    if (kind == 1) picture(&A, 1, 1, 1);
    for (uint32_t i = kind == 1 ? 2 : 1; i <= n; i++) {
        if (kind == 0) pool(&A, i, fake_dup(fd), 4096);
        if (kind == 1) PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = i, .pool = 1, .w = 1, .h_px = 1, .stride = 4, .format = 1);
        if (kind == 2) window(&A, i);
        if (A.w.nfds == WIN_PACKET_FDS || A.w.records == 500) {
            go(&A);
            turn();
            events(&A);
        }
    }
    if (A.w.len) go(&A);
    turn();
    if (fd >= 0) sys_close(fd);
}
static void test_limits(void) {
    static const struct { uint32_t max; uint16_t op; } v[] = {
        { WIN_MAX_POOLS, WIN_POOL_CREATE }, { WIN_MAX_BUFFERS, WIN_BUFFER_CREATE }, { WIN_MAX_SURFACES, WIN_SURFACE_CREATE } };
    up();
    for (int k = 0; k < 3; k++) {
        many(v[k].max, k);
        events(&A);
        CHECK(!fatal.code && ws.nclients == 1);
        end(&A);
        turn();
        many(v[k].max + 1, k);
        events(&A);
        CHECK(fatal.code == WIN_E_LIMIT && fatal.op == v[k].op && fatal.id == v[k].max + 1);
        end(&A);
        turn();
        CHECK(ws.nclients == 0);
    }
    /* Shared memory in all, to the byte. */
    in(&A, 100);
    pool(&A, 1, fake_shm(128u << 20), 128u << 20);
    pool(&A, 2, fake_shm(128u << 20), (128u << 20) - 4096);
    pool(&A, 3, fake_shm(4096), 4096);
    go(&A);
    turn();
    CHECK_STR(events(&A), "");
    pool(&A, 4, fake_shm(4096), 1);
    FAILS(&A, WIN_E_LIMIT, WIN_POOL_CREATE);
    TRY(WIN_E_LIMIT, WIN_POOL_CREATE, pool(&A, 1, fake_shm(4096), UINT64_MAX));
    TRY(WIN_E_LIMIT, WIN_POOL_CREATE, pool(&A, 1, fake_shm(4096), 4096); pool(&A, 2, fake_shm(4096), UINT64_MAX - 100));
    down();
}

static void test_pools(void) {
    up();
    TRY(WIN_E_FORMAT, WIN_POOL_CREATE, pool(&A, 1, fake_shm(4096), 4097));
    TRY(WIN_E_FORMAT, WIN_POOL_CREATE, pool(&A, 1, fake_pipe(), 4096));
    fake.no_map = 1;
    TRY(WIN_E_MEMORY, WIN_POOL_CREATE, pool(&A, 1, fake_shm(4096), 4096));
#define BUFFER(o, s, h) PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = 1, .pool = 1, .offset = o, .w = 16, .h_px = h, \
                            .stride = s, .format = WIN_XRGB8888)
    TRY(WIN_E_FORMAT, WIN_BUFFER_CREATE, pool(&A, 1, fake_shm(4096), 4096); BUFFER(0, 64, 65));
    TRY(WIN_E_FORMAT, WIN_BUFFER_CREATE, pool(&A, 1, fake_shm(4096), 4096); BUFFER(64, 64, 64));
    TRY(WIN_E_FORMAT, WIN_BUFFER_CREATE, pool(&A, 1, fake_shm(4096), 4095); BUFFER(0, 64, 64));
    TRY(WIN_E_FORMAT, WIN_BUFFER_CREATE, pool(&A, 1, fake_shm(4096), 4096); BUFFER(0xffffffffffffffc0ull, 64, 1));
    TRY(WIN_E_FORMAT, WIN_BUFFER_CREATE, pool(&A, 1, fake_shm(4096), 4096); BUFFER(0, 0xfffffffc, 0x4000));
    in(&A, 100);
    pool(&A, 1, fake_shm(4096), 4096);
    BUFFER(64, 64, 63);
    go(&A);
    turn();
    CHECK_STR(events(&A), "");
    end(&A);
    down();
}

static void test_broken(void) {
    up();
    /* What was sent after the mistake isn't looked at. */
    in(&A, 100);
    commit(&A, 1);
    go(&A);
    PUT(&A, WIN_SYNC, token, .token = 1);
    A.w.len = 3;                                        /* not even that it is broken too */
    go(&A);
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_ID && fatal.op == WIN_COMMIT);
    end(&A);
    /* A good start and a bad end: none of it happens. */
    in(&A, 100);
    int before = fake_left();
    picture(&A, 1, 50, 50);
    window(&A, 1);
    attach(&A, 1, 1);
    commit(&A, 1);
    PUT(&A, WIN_COMMIT, commit, .surface = 1);
    A.out[A.w.len - 8] = 0xff;                          /* the last one's id: the server's kind */
    A.out[A.w.len - 5] = 0xff;
    FAILS(&A, WIN_E_ID, WIN_COMMIT);
    CHECK(fake.flushes == 1 && fake_left() < before);
    BLACK();
    in(&A, 100);
    A.out[0] = 1;
    A.w.len = 3;
    FAILS(&A, WIN_E_FORMAT, 0);
    in(&A, 100);
    A.w.len = 0;
    FAILS(&A, WIN_E_FORMAT, 0);
    in(&A, 100);                                        /* a descriptor nobody asked for */
    PUT(&A, WIN_SYNC, token, .token = 1);
    A.w.fds[A.w.nfds++] = fake_pipe();
    FAILS(&A, WIN_E_FORMAT, WIN_SYNC);
    down();
}

static long knock(const void *b, uint64_t len, const int32_t *fds, uint64_t n) {
    return sys_channel_write(way, &(struct c2o_msg){ (uint64_t)(uintptr_t)b, len, (uint64_t)(uintptr_t)fds, n, 0, 0 }, C2O_CHAN_MOVE);
}
static void test_connecting(void) {
    up();
    int before = fake_left();
    int32_t e[2], f[2];
    CHECK(!knock("hi", 2, 0, 0) && !knock(0, 0, 0, 0));
    sys_channel_create(e);
    CHECK(!knock("hi", 2, &e[1], 1));                   /* bytes too: not how it is done */
    CHECK(turn() && ws.nclients == 0 && fake_left() == before + 1 && !fake_queued(e[0]));
    sys_close(e[0]);
    sys_channel_create(e);
    sys_channel_create(f);
    CHECK(!knock(0, 0, (int32_t[]){ e[1], f[1] }, 2));
    CHECK(turn() && ws.nclients == 0 && fake_left() == before + 2);
    sys_close(e[0]);
    sys_close(f[0]);
    /* Things that aren't channels never reach the wait, which would fail. */
    int32_t pipe = fake_pipe(), shm = fake_shm(4096);
    CHECK(!knock(0, 0, &pipe, 1) && !knock(0, 0, &shm, 1));
    CHECK(turn() && turn() && ws.nclients == 0 && fake_left() == before);
    /* No memory: it is told so. */
    fake.no_pages = 1;
    begin(&A, 100);
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_MEMORY && ws.nclients == 0);
    end(&A);
    fake.no_state = 1;
    begin(&A, 100);
    hello(&A);
    FAILS(&A, WIN_E_MEMORY, WIN_HELLO);
    /* 40 programs, and one more. */
    static struct prog p[WS_MAX_CLIENTS];
    for (int i = 0; i < WS_MAX_CLIENTS; i++) in(&p[i], 200 + i);
    begin(&A, 100);
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_LIMIT && ws.nclients == WS_MAX_CLIENTS);
    end(&A);
    /* All of them still work, and one's end lets another in. */
    end(&p[3]);
    turn();
    in(&A, 100);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (i == 3) continue;
        PUT(&p[i], WIN_SYNC, token, .token = (uint64_t)i);
        go(&p[i]);
    }
    turn();
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (i == 3) continue;
        CHECK_STR(events(&p[i]), "DONE");
        CHECK(done == (uint64_t)i);
        end(&p[i]);
    }
    end(&A);
    down();
}

/* n packets of 1,000 SYNCs. */
static void flood(struct prog *p, int n) {
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < 1000; i++) PUT(p, WIN_SYNC, token, .token = 9);
        go(p);
        if (k % 8 == 7) turn();
    }
}
static void test_slow_reader(void) {
    up();
    in(&A, 100);
    in(&B, 101);
    /* A never reads: its channel fills, then one packet waits here, then it
     * goes. B doesn't notice. */
    for (int i = 0; i < C2O_CHAN_QUEUE_MSGS; i++) {
        PUT(&A, WIN_SYNC, token, .token = (uint64_t)i);
        go(&A);
        turn();
    }
    CHECK(fake_queued(A.ch) == C2O_CHAN_QUEUE_MSGS && ws.nclients == 2);
    PUT(&A, WIN_SYNC, token, .token = 1000);
    go(&A);
    turn();
    turn();
    CHECK(ws.nclients == 2 && fake.waited_write == 1 && fake.deadline == WS_NEVER);   /* room is waited for, not asked */
    events(&A);
    CHECK(dones == C2O_CHAN_QUEUE_MSGS && done == C2O_CHAN_QUEUE_MSGS - 1);
    turn();
    events(&A);
    CHECK(dones == 1 && done == 1000);
    turn();
    CHECK(fake.waited_write == 0);
    for (int i = 0; i < 300 && ws.nclients == 2; i++) {
        PUT(&A, WIN_SYNC, token, .token = 1);
        flood(&A, 1);
        turn();
        turn();
    }
    CHECK(ws.nclients == 1);
    /* Who reads gets everything, however much one turn has for it. */
    flood(&B, 8);
    events(&B);
    CHECK(dones == 8000);
    PUT(&B, WIN_SYNC, token, .token = 6);
    go(&B);
    turn();
    CHECK_STR(events(&B), "DONE");
    end(&A);
    end(&B);
    down();
}

static void test_no_memory(void) {
    up();
    in(&A, 100);
    fake.no_send = 1;
    PUT(&A, WIN_SYNC, token, .token = 3);
    go(&A);
    turn();
    CHECK_STR(events(&A), "");
    unsigned waits = fake.waits;
    turn();
    /* The wait can't tell when there is memory: a time is set instead. */
    CHECK(fake.waits == waits + 1 && fake.deadline == fake.now + WS_RETRY_NS && fake.waited_write == 0);
    CHECK_STR(events(&A), "");
    fake.now += WS_RETRY_NS - 1;
    turn();
    CHECK_STR(events(&A), "");
    fake.now++;
    turn();
    CHECK_STR(events(&A), "DONE");
    turn();
    CHECK(fake.deadline == WS_NEVER);
    /* None for what it sent either: it stays in the channel, which isn't waited
     * for meanwhile (it would say "ready" without end), and nobody is ended. */
    PUT(&A, WIN_SYNC, token, .token = 4);
    go(&A);
    fake.no_recv = 1;
    turn();
    turn();
    CHECK(ws.nclients == 1 && fake.waited == 2 && fake.deadline == fake.now + WS_RETRY_NS);
    CHECK_STR(events(&A), "");
    fake.now += WS_RETRY_NS;
    turn();
    CHECK_STR(events(&A), "DONE");
    turn();
    CHECK(done == 4 && fake.waited == 3 && fake.deadline == WS_NEVER);
    /* The same for the way in. */
    begin(&B, 101);
    hello(&B);
    go(&B);
    fake.no_recv = 1;
    turn();
    turn();
    CHECK(ws.nclients == 1 && !ws.stop && fake.waited == 2 && fake.deadline == fake.now + WS_RETRY_NS);
    fake.now += WS_RETRY_NS;
    turn();
    CHECK(ws.nclients == 2);
    turn();
    CHECK(fake.waited == 4 && fake.deadline == WS_NEVER);
    end(&B);
    turn();
    /* One found to be over when its turn has passed is ended at once, not when
     * something else happens to come in. */
    PUT(&A, WIN_SYNC, token, .token = 5);
    go(&A);
    fake.send_gone = 1;
    turn();
    CHECK(ws.nclients == 1 && ws.client[0]->over);
    turn();
    CHECK(fake.deadline == 0 && ws.nclients == 0);
    end(&A);
    down();
}

static void test_screen(void) {
    up();
    in(&A, 100);
    window(&A, 1);
    picture(&A, 1, 100, 60);
    attach(&A, 1, 1);
    commit(&A, 1);
    go(&A);
    /* Busy: once more, but not before 10 ms. */
    fake.flush_result = WS_AGAIN;
    turn();
    BLACK();
    turn();
    CHECK(fake.deadline == fake.now + WS_RETRY_NS && fake.flushes == 1);
    fake.now += WS_RETRY_NS - 1;
    turn();
    CHECK(fake.flushes == 1);
    fake.now++;
    turn();
    SHOWS({ 1, 110, 70, 100, 60 });
    turn();
    CHECK(fake.flushes == 2 && fake.deadline == WS_NEVER);
    /* Another size: all of it again, on the new one. The window stays put. */
    fake.w = 240;
    fake.h = 100;
    fake.generation = 2;
    commit(&A, 1);
    go(&A);
    turn();
    turn();
    CHECK(ws.screen.w == 240 && fake.last_box.x0 == 0 && fake.last_box.x1 == 240 && fake.last_box.y1 == 100);
    SHOWS({ 1, 110, 70, 100, 60 });
    /* The time it took is kept. */
    CHECK(ws.stats.frames == 3 && ws.stats.compose_ns == 0);
    fake.clock_step = 10;
    commit(&A, 1);
    go(&A);
    turn();
    CHECK(ws.stats.frames == 4 && ws.stats.compose_ns == 10 && ws.stats.flush_ns == 10 && ws.stats.compose_max == 10 &&
          ws.stats.flush_max == 10);
    /* No way to show anything any more. */
    commit(&A, 1);
    go(&A);
    fake.flush_result = WS_BAD;
    CHECK(!turn() && ws.stop == WS_BAD);
    end(&A);
    down();
    up();
    fake.screen_result = WS_BAD;
    fake.generation = 9;
    ws.scene.damage = (struct ws_damage){ 1, { { 0, 0, 1, 1 } } };
    CHECK(!turn() && ws.stop == WS_BAD);
    down();
}

static void test_end(void) {
    up();
    in(&A, 100);
    window(&A, 1);
    go(&A);
    turn();
    /* WELCOME, with its descriptor, that never got away. */
    int before = fake_left();
    fake.no_send = 9;
    begin(&B, 101);
    hello(&B);
    go(&B);
    turn();
    end(&B);
    turn();
    CHECK(ws.nclients == 1 && fake_left() == before);
    fake.no_send = 0;
    /* It left much to do, but nobody is there to be told. */
    in(&B, 101);
    for (int i = 0; i < 20; i++) {
        PUT(&B, WIN_SYNC, token, .token = 1);
        go(&B);
    }
    end(&B);
    turn();
    turn();
    CHECK(ws.nclients == 1);
    fake_ready(life);                                   /* the supervisor is gone */
    CHECK(!turn() && ws.stop == 1);
    end(&A);
    down();
    up();
    sys_close(way);                                     /* nobody can connect any more */
    way = -1;
    CHECK(!turn() && ws.stop == 1);
    down();
    up();
    int32_t was = ws.life;
    ws.life = fake_shm(4096);                           /* the wait itself fails: no use in going on */
    CHECK(!turn() && ws.stop == WS_BAD);
    sys_close(ws.life);
    ws.life = was;
    down();
    /* A program that left a last packet: it is handled, then the end is seen. */
    up();
    in(&A, 100);
    PUT(&A, WIN_SYNC, token, .token = 3);
    go(&A);
    end(&A);
    turn();
    CHECK(ws.nclients == 0);
    down();
}

static void test_damage(void) {
    struct ws_damage d = { .n = 0 };
    damage_add(&d, (struct ws_box){ 5, 5, 5, 9 });
    damage_add(&d, (struct ws_box){ 5, 9, 8, 9 });
    CHECK(d.n == 0);
    damage_add(&d, (struct ws_box){ 10, 20, 30, 40 });
    damage_add(&d, (struct ws_box){ 25, 5, 28, 22 });
    CHECK(d.n == 1 && d.box[0].x0 == 10 && d.box[0].y0 == 5 && d.box[0].x1 == 30 && d.box[0].y1 == 40);
    damage_add(&d, (struct ws_box){ 1, 30, 50, 60 });
    CHECK(d.n == 1 && d.box[0].x0 == 1 && d.box[0].y0 == 5 && d.box[0].x1 == 50 && d.box[0].y1 == 60);
}

/* ---- anything at all ---- */
static uint32_t seed = 4242;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return n ? seed % n : 0;
}
/* A number of the kind that makes sums go wrong, or a small one. */
static int32_t odd(void) {
    static const int32_t v[] = { 0, 1, 255, 256, 257, 512, WIN_FX_MAX, WIN_FX_MAX - 1, 25600, 40 * 256, 1 << 20 };
    return v[any(sizeof v / sizeof v[0])];
}
/* The whole desktop drawn at once is what is on the screen piece by piece. */
static int same_as_whole(void) {
    static uint32_t px[W * H];
    struct ws_screen s = { px, W, H, W, 0, "" };
    compose_box(&ws.scene, &s, (struct ws_box){ 0, 0, W, H });
    return !memcmp(px, fake.shown, sizeof px);
}
static void test_random(void) {
    static struct prog p[5];
    uint32_t top[5][3] = { { 0 } };                     /* the last id of each kind */
    int on[5] = { 0 }, ended = 0, wrong = 0, lit = 0;
    unsigned packets = 0;
    up();
    for (int i = 0; i < 100000 && !wrong; i++) {
        int k = (int)any(5);
        struct prog *q = &p[k];
        if (!on[k]) {
            begin(q, 100 + k);
            hello(q);
            on[k] = 1;
            memset(top[k], 0, sizeof top[k]);
        }
        for (uint32_t r = any(6); r; r--) {
            uint32_t *t = top[k], what = any(6);
            uint32_t s = t[2] > 12 ? t[2] - any(12) : 1 + any(t[2]);    /* one of the last few, some of them gone */
            if (any(2000) == 0) s = t[2] + 1;                   /* rarely one that was never made */
            if (!t[2] && what > 1) what = 1;
            struct win_attach a = { .surface = s, .buffer = t[1] - any(t[1] < 8 ? t[1] + 1 : 8), .scale = 128u << any(5) };
            if (any(2)) a.src = (struct win_rect){ odd(), odd(), odd(), odd() };
            if (any(3) == 0) a.dst_w = odd(), a.dst_h = odd();
            if (!a.buffer) a = (struct win_attach){ .surface = s };
            /* What the codec itself would refuse isn't sent this way. */
            switch (what) {
            case 0:
                if (q->w.nfds < 14 && any(3) == 0) picture(q, t[0] = t[1] = t[1] + 1, 1 + any(90), 1 + any(90));
                break;
            case 1: {
                struct win_surface_create w = { .id = t[2] + 1, .role = any(4) ? 1 : 2, .parent = t[2] && any(2) };
                if (any(4) == 0 || !t[2]) t[2] += win_put(&q->w, WIN_SURFACE_CREATE, &w, 0, 0, 0, 0) == WIN_C_OK;
                break;
            }
            case 2: win_put(&q->w, WIN_ATTACH, &a, 0, 0, 0, 0); break;
            case 3: win_put(&q->w, WIN_COMMIT, &(struct win_commit){ .surface = s }, 0, 0, 0, 0); break;
            case 4: win_put(&q->w, WIN_SYNC, &(struct win_token){ .token = 1 }, 0, 0, 0, 0); break;
            case 5: {
                static const uint16_t op[] = { WIN_POOL_DESTROY, WIN_BUFFER_DESTROY, WIN_SURFACE_DESTROY };
                uint32_t kind = any(3), id = kind == 2 ? s : t[1] - any(t[1] < 8 ? t[1] : 8);
                if (id && any(3) == 0) win_put(&q->w, op[kind], &(struct win_id){ .id = id }, 0, 0, 0, 0);
                break;
            }
            }
        }
        if (any(150) == 0 && q->w.len) q->out[any(q->w.len)] ^= (uint8_t)(1u << any(8));   /* a broken one now and then */
        if (any(400) == 0 && q->w.len) q->w.len = any(q->w.len);
        if (!q->w.len && any(400)) continue;
        packets++;
        send_as(q, 100 + k);                            /* it may be closed by now, or full */
        if (any(3) == 0) turn();
        if (any(20) == 0) {
            const char *e = events(q);
            if (strstr(e, "CLOSED") || any(100) == 0) {
                ended++;
                end(q);
                on[k] = 0;
            }
        }
        if (any(50) == 0) {
            turn();
            turn();
            if (!same_as_whole()) wrong = 1;
            for (int z = 0; z < W * H; z++)
                if (fake.shown[z]) {
                    lit++;
                    break;
                }
        }
    }
    CHECK(!wrong);
    CHECK(ended > 300 && packets > 50000 && ws.stats.frames > 5000);
    CHECK(lit > 1000);
    printf("random: %u packets, %d programs ended, %llu frames, %d comparisons with something on the screen\n", packets, ended,
           (unsigned long long)ws.stats.frames, lit);
    for (int k = 0; k < 5; k++)
        if (on[k]) end(&p[k]);
    down();
}

int main(void) {
    test_hello();
    test_order();
    test_picture();
    test_several();
    test_sizes();
    test_ids();
    test_limits();
    test_pools();
    test_broken();
    test_connecting();
    test_slow_reader();
    test_no_memory();
    test_screen();
    test_end();
    test_damage();
    test_random();
    CHECK_DONE("test_ws");
}
