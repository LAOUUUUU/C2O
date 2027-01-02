/* The window server and programs that misbehave: too many connections, too much
 * of everything, floods, tricks with channels and descriptors, and whole
 * sessions of anything at all next to one that behaves. Our own code. */
#include "ws_prog.h"
#include "seat.h"

#define S 1000000000ull
#define MS 1000000ull

static void pass(uint64_t ns) {
    fake.now += ns;
    CHECK(turn());
}
static long knock(const int32_t *fds, uint64_t n) {
    return sys_channel_write(way, &(struct c2o_msg){ 0, 0, (uint64_t)(uintptr_t)fds, n, 0, 0 }, C2O_CHAN_MOVE);
}

static void syncs(struct prog *p, int packets_, int each) {
    for (int k = 0; k < packets_; k++) {
        for (int i = 0; i < each; i++) PUT(p, WIN_SYNC, token, .token = (uint64_t)k);
        go(p);
    }
}

/* ---- connections ---- */
static void test_places(void) {
    up();
    /* One without a HELLO only takes a place: it goes at once. */
    begin(&A, 100);
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_ORDER && fatal.op == WIN_HELLO && ws.nclients == 0);
    end(&A);
    static struct prog p[60];
    for (int i = 0; i < 60; i++) begin(&p[i], 100 + i);
    in(&A, 99);                                         /* one that has one comes in, the others don't matter */
    CHECK(ws.nclients == 1);
    for (int i = 0; i < 60; i++) end(&p[i]);
    end(&A);
    turn();

    /* Four of one process. The fifth is told so. */
    for (int i = 0; i < 4; i++) in(&p[i], 100);
    begin(&p[4], 100);
    hello(&p[4]);
    go(&p[4]);
    turn();
    CHECK_STR(events(&p[4]), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_LIMIT && ws.nclients == 4);
    end(&p[4]);
    in(&A, 101);                                        /* it is no matter to others */
    end(&A);
    /* One that it closed makes room at once, before the server has seen its end by
     * itself, also with packets still waiting: they are for something that is over. */
    window(&p[1], 1);
    go(&p[1]);
    end(&p[1]);
    in(&p[1], 100);
    CHECK(ws.nclients == 4);
    /* So does one that broke a rule and is only waiting for its end. */
    ws.client[0]->over = 1;
    begin(&p[5], 100);
    hello(&p[5]);
    go(&p[5]);
    turn();
    CHECK_STR(events(&p[5]), "WELCOME SETTINGS OUTPUT");
    CHECK(ws.nclients == 4);
    for (int i = 0; i < 4; i++) end(&p[i]);
    end(&p[5]);
    for (int i = 0; i < 4; i++) in(&p[i], 100);
    CHECK(ws.nclients == 4);
    /* All 40 places taken, four of them by a process that is gone while somebody
     * holds its channels: a new one gets in at once. */
    for (int i = 4; i < 40; i++) in(&p[i], 200 + i);
    CHECK(ws.nclients == 40);
    fake.dead = 100;
    in(&A, 300);
    CHECK(ws.nclients == 37);
    for (int i = 0; i < 4; i++) CHECK_STR(events(&p[i]), "CLOSED");
    fake.dead = 0;
    /* The same when one of the 40 has just closed its end. */
    for (int i = 40; i < 43; i++) in(&p[i], 500 + i);
    CHECK(ws.nclients == 40);
    end(&p[41]);
    in(&p[41], 541);
    CHECK(ws.nclients == 40);
    for (int i = 40; i < 43; i++) end(&p[i]);
    turn();
    /* All alive: no. */
    for (int i = 0; i < 4; i++) end(&p[i]);
    for (int i = 0; i < 3; i++) in(&p[i], 400 + i);
    begin(&B, 301);
    hello(&B);
    go(&B);
    turn();
    CHECK_STR(events(&B), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_LIMIT && ws.nclients == 40);
    end(&B);
    /* Many that are refused: the processes are asked for once a turn, not for each. */
    turn();
    static struct prog q[60];
    unsigned waits = fake.waits, alives = fake.alives;
    for (int i = 0; i < 60; i++) begin(&q[i], 600 + i);
    turn();
    CHECK(fake.alives - alives == 40 && fake.waits - waits == 61 && ws.nclients == 40);
    for (int i = 0; i < 60; i++) {
        CHECK_STR(events(&q[i]), "FATAL CLOSED");
        end(&q[i]);
    }
    for (int i = 0; i < 40; i++)
        if (i != 3) end(&p[i]);
    end(&A);
    down();
}

/* A first look there was no memory for. The wait must not see the channel before
 * it has been read: something that can't be waited on would end the server. */
static void test_first_look(void) {
    up();
    static struct prog p[4];
    for (int i = 0; i < 3; i++) in(&p[i], 200 + i);
    begin(&A, 100);
    hello(&A);
    go(&A);
    fake.skip_recv = fake.no_recv = 1;
    turn();
    CHECK(ws.nclients == 4 && ws.client[3]->read_after);
    CHECK_STR(events(&A), "");
    /* Its pause is over, but the others take all the time there is. */
    for (int k = 0; k < 3; k++) syncs(&p[k], 9, 1);
    fake.now += WS_RETRY_NS;
    fake.clock_step = 3 * MS;
    turn();
    turn();
    CHECK(ws.nclients == 4 && fake.waited == 5 && fake.deadline <= fake.now);
    fake.clock_step = 0;
    for (int i = 0; i < 12; i++) turn();
    CHECK_STR(events(&A), "WELCOME SETTINGS OUTPUT");
    for (int i = 0; i < 3; i++) end(&p[i]);
    end(&A);
    down();
}

/* ---- turns ---- */
static void test_turns(void) {
    up();
    static struct prog p[6];
    for (int i = 0; i < 6; i++) in(&p[i], 100 + i);
    /* Eight packets a turn. */
    syncs(&p[0], 20, 1);
    turn();
    events(&p[0]);
    CHECK(dones == 8);
    turn();
    turn();
    events(&p[0]);
    CHECK(dones == 12);
    /* Or 256 KiB, the packet that reaches it included. */
    static struct win_rect r[WIN_MAX_RECTS];
    for (int i = 0; i < WIN_MAX_RECTS; i++) r[i] = (struct win_rect){ i, i, 1, 1 };
    window(&p[0], 1);
    go(&p[0]);
    for (int k = 0; k < 8; k++) {
        PUT(&p[0], WIN_SYNC, token, .token = (uint64_t)k);
        for (int i = 0; i < 60; i++)
            CHECK(!win_put(&p[0].w, WIN_OPAQUE, &(struct win_rects){ .surface = 1 }, &(struct win_piece){ r, sizeof r }, 1, 0, 0));
        CHECK(p[0].w.len > 60000);
        go(&p[0]);
    }
    turn();
    events(&p[0]);
    CHECK(dones == 5);                                  /* the window, and 5 of 63 KB */
    turn();
    events(&p[0]);
    CHECK(dones == 3);
    /* Time: 2 ms for all. Every look at the clock takes 0.3 here. Whoever had no
     * turn is first in the next one, so everybody comes as often. */
    for (int i = 0; i < 6; i++) syncs(&p[i], 60, 1);
    fake.clock_step = 300000;
    int had[6] = { 0 };
    for (int t = 0; t < 30; t++) {
        uint64_t t0 = fake.now;
        turn();
        CHECK(fake.now - t0 < 4 * MS);
        for (int i = 0; i < 6; i++) {
            events(&p[i]);
            had[i] += (int)dones;
        }
    }
    int least = had[0], most = had[0];
    for (int i = 0; i < 6; i++) {
        if (had[i] < least) least = had[i];
        if (had[i] > most) most = had[i];
    }
    CHECK(least >= 24 && most - least <= 8 && most < 60);
    /* A slow machine still gets on: a packet a turn. */
    fake.clock_step = 50 * MS;
    for (int t = 0; t < 400; t++) turn();
    for (int i = 0; i < 6; i++) {
        events(&p[i]);
        had[i] += (int)dones;
        CHECK(had[i] == 60);
    }
    /* Idle ones don't use that packet up: each is asked in vain, and the one that
     * has something still gets on. */
    syncs(&p[5], 3, 1);
    for (int t = 0; t < 3; t++) {
        turn();
        events(&p[5]);
        CHECK(dones == 1);
    }
    /* New connections come in there too. */
    static struct prog late;
    begin(&late, 300);
    hello(&late);
    go(&late);
    turn();
    CHECK(ws.nclients == 7);
    end(&late);
    fake.clock_step = 0;
    turn();
    turn();
    CHECK(ws.nclients == 6);
    /* New connections have half of it, so they can't keep the others from theirs. */
    static struct prog q[30];
    fake.clock_step = 0;
    for (int i = 0; i < 30; i++) {
        begin(&q[i], 200 + i);
        hello(&q[i]);
        go(&q[i]);
    }
    syncs(&p[0], 1, 1);
    fake.clock_step = 300000;
    turn();
    CHECK(ws.nclients > 6 && ws.nclients < 12);
    int in_first = 0;
    events(&p[0]);
    in_first = (int)dones;
    CHECK(in_first == 1);
    fake.clock_step = 0;
    turn();
    CHECK(ws.nclients == 36);
    for (int i = 0; i < 30; i++) end(&q[i]);
    for (int i = 0; i < 6; i++) end(&p[i]);
    down();
}

/* ---- all programs together ---- */
static struct prog many[40];
/* n more of a kind for this one; every id is new. */
static uint32_t next_id[40];
static void make(int i, uint16_t op, uint32_t n, int32_t shm) {
    struct prog *p = &many[i];
    for (; n; n--) {
        uint32_t id = ++next_id[i];
        if (op == WIN_POOL_CREATE) pool(p, id, fake_dup(shm), 4096);
        if (op == WIN_BUFFER_CREATE)
            PUT(p, op, buffer_create, .id = id, .pool = 1, .w = 1, .h_px = 1, .stride = 4, .format = 1);
        if (op == WIN_SURFACE_CREATE) PUT(p, op, surface_create, .id = id, .role = WIN_ROLE_ICON);
        if (op == WIN_OFFER_CREATE)
            CHECK(!win_put(&p->w, op, &(struct win_offer_create){ .id = id }, &(struct win_piece){ "a", 2 }, 1, 0, 0));
        if (p->w.nfds == WIN_PACKET_FDS || p->w.records == 1000) {
            go(p);
            turn();
        }
    }
    if (p->w.len) go(p);
    turn();
}
static const char *whats(int i) {
    const char *e = events(&many[i]);
    return strstr(e, "CLOSED") ? "ended" : "there";
}
static void test_whole(void) {
    static const struct { uint16_t op; uint32_t each, sure, shared; } v[] = {
        { WIN_SURFACE_CREATE, 512, 16, 4096 - 40 * 16 },
        { WIN_BUFFER_CREATE, 1024, 32, 8192 - 40 * 32 },
        { WIN_POOL_CREATE, 128, 16, 2048 - 40 * 16 },
        { WIN_OFFER_CREATE, 16, 1, 64 - 40 },
    };
    for (int k = 0; k < 4; k++) {
        up();
        int32_t shm = fake_shm(4096);
        for (int i = 0; i < 40; i++) {
            next_id[i] = 1;
            in(&many[i], 100 + i);
            if (v[k].op == WIN_BUFFER_CREATE) {
                pool(&many[i], 1, fake_dup(shm), 4096);
                go(&many[i]);
            }
        }
        turn();
        /* The first ones take all they may have, as long as there is enough. */
        uint32_t left = v[k].shared;
        int i = 0;
        for (; left > v[k].each - v[k].sure; i++, left -= v[k].each - v[k].sure) {
            make(i, v[k].op, v[k].each, shm);
            CHECK_STR(whats(i), "there");
        }
        make(i, v[k].op, left + v[k].sure, shm);
        CHECK_STR(whats(i), "there");
        /* The next one has only what is everybody's for sure. */
        make(i + 1, v[k].op, v[k].sure, shm);
        CHECK_STR(whats(i + 1), "there");
        make(i + 1, v[k].op, 1, shm);
        CHECK_STR(whats(i + 1), "ended");
        CHECK(fatal.code == WIN_E_MEMORY && fatal.op == v[k].op);
        for (int j = i + 2; j < 40; j++) {
            make(j, v[k].op, v[k].sure, shm);
            CHECK_STR(whats(j), "there");
        }
        /* One goes: there is something again. */
        end(&many[0]);
        turn();
        make(i + 2, v[k].op, 1, shm);
        CHECK_STR(whats(i + 2), "there");
        for (int j = 1; j < 40; j++) end(&many[j]);
        sys_close(shm);
        down();
    }
}
/* The memory for objects, lists and titles: 16 MiB for all, the first 64 KiB of
 * each whatever the others have. */
#define SURE   (64u << 10)
#define SHARED ((16u << 20) - 40 * SURE)
static size_t bytes_of(const struct ws_client *k) { return k->room.used + k->surfaces.made * sizeof k->surface[0]; }
static size_t beyond(void) {
    size_t n = 0;
    for (int i = 0; i < ws.nclients; i++) n += bytes_of(ws.client[i]) > SURE ? bytes_of(ws.client[i]) - SURE : 0;
    return n;
}
static void title(int i, uint32_t id, size_t len) {
    static char text[WIN_MAX_TITLE];
    memset(text, 'x', sizeof text);
    CHECK(!win_put(&many[i].w, WIN_WINDOW_TITLE, &(struct win_text){ .surface = id }, &(struct win_piece){ text, len }, 1, 0, 0));
}
static const char *done_with(int i) {
    go(&many[i]);
    turn();
    return whats(i);
}
static void test_whole_memory(void) {
    static struct win_area area[WIN_MAX_AREAS];
    size_t surface = sizeof(struct ws_surface);
    for (int i = 0; i < WIN_MAX_AREAS; i++) area[i] = (struct win_area){ .r = { 0, 0, 1, 1 }, .kind = 1 };
    for (int kind = 0; kind < 4; kind++) {
        up();
        /* Two that have a bit more than what is sure; then others take the rest,
         * a title and its areas (2 KiB each with their blocks) at a time. */
        int i = 0;
        for (; i < 2; i++) {
            in(&many[i], 100 + i);
            for (uint32_t id = 1; id <= 40; id++) window(&many[i], id);
            CHECK_STR(done_with(i), "there");
            for (uint32_t id = 1; id <= 33; id++) title(i, id, 1024);
            CHECK_STR(done_with(i), "there");
        }
        CHECK(bytes_of(ws.client[0]) > SURE);
        uint32_t id = 0;
        i--;
        while (SHARED - beyond() > 4096 + 2 * surface) {
            if (id % 92 == 0) {
                i++;
                in(&many[i], 100 + i);
                id = 0;
            }
            window(&many[i], ++id);
            title(i, id, 1024);
            CHECK(!win_put(&many[i].w, WIN_WINDOW_AREAS, &(struct win_areas){ .surface = id }, &(struct win_piece){ area, sizeof area }, 1, 0, 0));
            CHECK_STR(done_with(i), "there");
        }
        CHECK(i > 30 && i < 40 && id > 14);
        /* The last few bytes, down to less than one surface. */
        id = 40;                                        /* in the first: windows without a title */
        for (size_t block = 2048; block >= 32; block /= 2)
            while (SHARED - beyond() > block && SHARED - beyond() > surface) {
                title(0, id--, block > 1040 ? 1024 : block - 16);
                CHECK_STR(done_with(0), "there");
            }
        CHECK(id > 33 && SHARED - beyond() <= surface);
        window(&many[0], 41);                           /* what makes it full is still granted */
        CHECK_STR(done_with(0), "there");
        CHECK(beyond() >= SHARED && beyond() < SHARED + surface);
        /* Now nobody gets more who has much, whatever it is; what one has it may
         * use again. */
        title(1, 2, 0);
        title(1, 1, 1024);
        PUT(&many[1], WIN_SURFACE_DESTROY, id, .id = 40);
        window(&many[1], 41);
        CHECK_STR(done_with(1), "there");
        if (kind == 0) window(&many[1], 42);
        if (kind == 1) title(1, 41, 1024), title(1, 39, 1024);
        if (kind == 2) commit(&many[1], 41);            /* what is kept of a window that was shown */
        if (kind < 3) {
            CHECK_STR(done_with(1), "ended");
            CHECK(fatal.code == WIN_E_MEMORY && fatal.op == ((const uint16_t[]){ WIN_SURFACE_CREATE, WIN_WINDOW_TITLE, WIN_COMMIT })[kind]);
        } else {                                        /* and one that has little isn't touched by it */
            in(&many[39], 400);
            for (id = 1; id <= 15; id++) window(&many[39], id), title(39, id, 1024);
            CHECK_STR(done_with(39), "there");
            end(&many[39]);
        }
        for (int k = 0; k <= i; k++) end(&many[k]);
        down();
    }
}

/* ---- tricks with channels and descriptors ---- */
static void send_raw(int32_t ch, int32_t pid, const void *b, uint32_t len) {
    fake.pid = pid;
    sys_channel_write(ch, &(struct c2o_msg){ (uint64_t)(uintptr_t)b, len, 0, 0, 0, 0 }, C2O_CHAN_MOVE);
}
static void test_tricks(void) {
    up();
    in(&B, 101);
    int before = fake_left();
    int32_t e[2];
    uint8_t h[256];                                     /* the bytes of a HELLO */
    win_writer_init(&A.w, A.out, sizeof A.out, WIN_DIR_REQUEST);
    hello(&A);
    uint32_t len = A.w.len;
    memcpy(h, A.out, len);
    win_writer_reset(&A.w);

    /* Both ends of one channel: each is a program to the server, which then
     * hears itself speak. That isn't the program that connected. */
    sys_channel_create(e);
    send_raw(e[0], 100, h, len);
    send_raw(e[1], 100, h, len);
    CHECK(!knock(&e[0], 1) && !knock(&e[1], 1));
    for (int i = 0; i < 5; i++) turn();
    CHECK(ws.nclients == 1 && fake_left() == before);

    /* The same end twice: the second look finds nothing, or what was meant for
     * the first. Nobody else notices. */
    sys_channel_create(e);
    int32_t twice = fake_dup(e[1]);
    send_raw(e[0], 100, h, len);
    CHECK(!knock(&e[1], 1) && !knock(&twice, 1));
    turn();
    CHECK(ws.nclients == 1 || ws.nclients == 2);
    sys_close(e[0]);
    for (int i = 0; i < 3; i++) turn();
    CHECK(ws.nclients == 1);

    /* A channel whose HELLO came from somebody else. */
    sys_channel_create(e);
    send_raw(e[0], 555, h, len);
    fake.pid = 100;
    CHECK(!knock(&e[1], 1));
    turn();
    CHECK(ws.nclients == 1);
    sys_close(e[0]);

    /* A channel as a pool. */
    in(&A, 100);
    PUT(&B, WIN_SYNC, token, .token = 8);
    go(&B);
    turn();
    CHECK_STR(events(&B), "DONE");
    sys_channel_create(e);
    pool(&A, 1, e[1], 4096);
    go(&A);
    turn();
    CHECK_STR(events(&A), "FATAL CLOSED");
    CHECK(fatal.code == WIN_E_FORMAT && fatal.op == WIN_POOL_CREATE);
    end(&A);
    sys_close(e[0]);
    CHECK(ws.nclients == 1);
    PUT(&B, WIN_SYNC, token, .token = 9);
    go(&B);
    turn();
    CHECK_STR(events(&B), "DONE");
    end(&B);
    down();
}

/* ---- whole sessions of anything at all ----
 * Seven programs do whatever a program can: requests of every kind with fields
 * that are often almost right, garbage, floods, descriptors of any sort, not
 * reading, leaving at any point, dying with the channel held. The kernel runs
 * out of memory now and then, and time jumps. The one that behaves shows a new
 * picture again and again: each is there within a few turns, and when the
 * others are gone the screen is what it should be. */
static uint32_t seed = 90210;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return n ? seed % n : 0;
}
static uint32_t word(void) {
    static const uint32_t v[] = { 0, 1, 1, 2, 3, 64, 256, 256, 512, 4096, WIN_FX_MAX, 0x7fffffff, WIN_SERVER_ID, ~0u, WIN_MAGIC };
    return v[any(sizeof v / sizeof v[0])];
}
static int32_t some_fd(void) {
    int32_t e[2];
    switch (any(6)) {
    case 0: return fake_pipe();
    case 1:
        sys_channel_create(e);
        sys_close(e[0]);
        return e[1];
    default: return (int32_t)sys_shm_create(4096u << any(4), 0);
    }
}
/* top: the last id of each kind; what every kind had is safe to name. */
struct bad { struct prog p; int on, reads; uint32_t top[4]; };
static uint32_t named(const struct bad *b) {
    uint32_t n = b->top[0];
    for (int i = 1; i < 4; i++)
        if (b->top[i] < n) n = b->top[i];
    return any(400) ? n - any(n < 12 ? n : 12) : n + any(9);
}
/* One request of any kind, if one can be made. */
static uint32_t kinds[256];
static void some_request(struct bad *b) {
    static const struct win_msg *req[128];
    static uint32_t n;
    if (!n)
        for (uint32_t i = 0; i < win_table.n; i++)
            if (win_table.msg[i].dir == WIN_DIR_REQUEST && win_table.msg[i].op != WIN_HELLO) req[n++] = &win_table.msg[i];
    const struct win_msg *m = req[any(n)];
    if (any(3) == 0) {                                  /* what most programs are made of */
        static const uint16_t usual[] = { WIN_POOL_CREATE, WIN_BUFFER_CREATE, WIN_SURFACE_CREATE, WIN_ATTACH, WIN_COMMIT };
        m = win_msg_find(&win_table, usual[any(5)]);
    }
    uint8_t tail[512] __attribute__((aligned(8)));
    for (int tries = 0; tries < 30; tries++) {
        union win_fixed f;
        uint32_t w[sizeof f / 4];
        size_t size = 0;
        for (size_t i = 0; i < sizeof w / 4; i++) w[i] = any(3) == 0 ? word() : 0;
        int makes = m->op == WIN_POOL_CREATE ? 0 : m->op == WIN_BUFFER_CREATE ? 1 : m->op == WIN_SURFACE_CREATE ? 2 : m->op == WIN_OFFER_CREATE ? 3 : -1;
        if (any(400)) w[2] = makes >= 0 ? b->top[makes] + 1 + any(3) / 2 : named(b);
        if (any(4)) w[3] = any(3) ? named(b) : 0;
        if (m->op == WIN_SURFACE_CREATE && any(20)) w[3] = any(6) ? WIN_ROLE_WINDOW : 1 + any(4);
        if (m->op == WIN_SURFACE_CREATE && any(20)) w[4] = w[3] == WIN_ROLE_ICON || any(2) ? 0 : named(b);
        if ((m->op == WIN_GLASS || m->op == WIN_DRAG_BEGIN) && any(20)) w[4] = any(3) ? named(b) : 0;
        if ((m->op == WIN_SUB_PLACE || m->op == WIN_POPUP_PLACE) && any(9)) return;    /* few of them would be right */
        memcpy(&f, w, sizeof f);
        if (m->op == WIN_POOL_CREATE && any(400)) f.pool_create.bytes = 4096;
        if (m->op == WIN_BUFFER_CREATE && any(400))
            f.buffer_create = (struct win_buffer_create){ .id = w[2], .pool = named(b), .offset = any(3) * 64, .w = 1 + any(16),
                                                          .h_px = 1 + any(16), .stride = 64, .format = 1 + any(3) };
        if (m->op == WIN_POPUP_PLACE && any(20))
            f.popup_place = (struct win_popup_place){ .surface = named(b), .anchor = { word() % 100, 0, any(50), any(50) },
                                                      .w = 1 + (int32_t)any(900), .h_fx = 1 + (int32_t)any(900),
                                                      .side = WIN_SIDE_BELOW, .align = WIN_ALIGN_START };
        if (m->elem) {
            size = any(4) * m->elem->size;
            for (size_t i = 0; i < size / 4; i++) ((uint32_t *)(void *)tail)[i] = any(3) ? any(1000) : word();
        } else if (m->tail != WIN_TAIL_NONE) {
            size = any(100);
            memset(tail, 'a', size);
            if (m->tail == WIN_TAIL_TYPES && size) tail[size - 1] = 0;
        }
        int32_t fd = !m->fds ? -1 : any(100) ? (int32_t)sys_shm_create(4096, 0) : some_fd();
        if (win_put(&b->p.w, m->op, &f, &(struct win_piece){ tail, size }, 1, &fd, m->fds) == WIN_C_OK) {
            if (makes >= 0 && w[2] < 1u << 30) b->top[makes] = w[2];
            kinds[m->op & 0xff]++;
            return;
        }
        if (fd >= 0) sys_close(fd);
    }
}
/* 1: the server has ended it. */
static int one_packet(struct bad *b, unsigned *refused) {
    struct prog *p = &b->p;
    int how = (int)any(20);
    if (how < 18)
        for (uint32_t i = 1 + any(6); i; i--) some_request(b);
    else if (how < 19)
        for (uint32_t i = any(1000); i; i--) PUT(p, WIN_SYNC, token, .token = 1);
    else if (any(100) == 0) {                           /* garbage, sometimes with a good beginning */
        if (any(2)) some_request(b);
        uint32_t at = p->w.len;
        p->w.len = at + any(2000);
        for (uint32_t i = at; i < p->w.len; i++) p->out[i] = (uint8_t)any(256);
    }
    if (any(1000) == 0 && p->w.nfds < WIN_PACKET_FDS) p->w.fds[p->w.nfds++] = some_fd();
    if (any(1000) == 0 && p->w.len) p->out[any(p->w.len)] ^= (uint8_t)(1u << any(8));
    if (!p->w.len && any(100)) return 0;
    long r = send_as(p, any(3000) ? p->pid : 666);
    *refused += r != 0;
    return r == C2O_EPIPE;
}
static void leave(struct bad *b) {
    end(&b->p);
    b->on = 0;
}
static void drain(struct bad *b) {
    static int32_t fds[WIN_PACKET_FDS];
    struct c2o_msg m = { (uint64_t)(uintptr_t)b->p.in, sizeof b->p.in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
    while (!sys_channel_read(b->p.ch, &m, 0)) {
        for (uint64_t i = 0; i < m.nfds; i++) sys_close(fds[i]);
        m.len = sizeof b->p.in;
        m.nfds = WIN_PACKET_FDS;
    }
}
/* The devices have things to say all along, sensible or not. */
static void devices_do(void) {
    int d = (int)any(3);
    struct ws_input e = { .time = any(9) ? fake.now : any(1u << 31), .type = (uint16_t)(any(20) ? any(4) : any(65536)), .dropped = !any(50) };
    static const uint16_t codes[] = { 0, 1, 6, 8, 11, 12, 0x110, 0x111, 0x113, 30, 42, 58, 29 };
    e.code = any(10) ? codes[any(13)] : (uint16_t)any(65536);
    e.value = any(10) ? e.type == 3 ? (int32_t)any(65536) : e.type == 1 ? (int32_t)any(2) : (int32_t)any(60) - 30 : (int32_t)word();
    if (e.type) e.dropped = 0;
    fake_event(d, e);
    if (any(3)) fake_event(d, (struct ws_input){ .time = fake.now });
}
static void test_sessions(void) {
    static struct bad b[7];
    unsigned sent = 0, sessions = 0, refused = 0, shown = 0, slowest = 0, busy = 0;
    up_with(3, W, H);
    in(&A, 100);
    window(&A, 1);
    PUT(&A, WIN_CURSOR, cursor, .surface = 1, .shape = WIN_CUR_NONE);
    picture(&A, 1, 100, 60);
    picture(&A, 2, 100, 60);
    go(&A);
    turn();
    for (uint32_t i = 0; sent < 300000; i++) {
        struct bad *q = &b[any(7)];
        if (!q->on) {
            *q = (struct bad){ .on = 1, .reads = any(4) != 0 };
            begin(&q->p, 200 + (int32_t)any(9));        /* a process may be there more than once */
            if (any(30)) {
                hello(&q->p);
                pool(&q->p, 1, (int32_t)sys_shm_create(4096, 0), 4096);
                PUT(&q->p, WIN_BUFFER_CREATE, buffer_create, .id = 1, .pool = 1, .w = 1, .h_px = 1, .stride = 4, .format = 1);
                window(&q->p, 1);
                CHECK(!win_put(&q->p.w, WIN_OFFER_CREATE, &(struct win_offer_create){ .id = 1 }, &(struct win_piece){ "a", 2 }, 1, 0, 0));
                for (int k = 0; k < 4; k++) q->top[k] = 1;
                go(&q->p);
            }
            sessions++;
        }
        sent++;
        if (one_packet(q, &refused)) {
            leave(q);
            continue;
        }
        if (q->reads && any(4) == 0) drain(q);
        if (any(500) == 0) leave(q);
        if (any(5) == 0) {
            if (any(200) == 0) fake.no_recv = 1 + (int)any(3);
            if (any(200) == 0) fake.no_send = 1 + (int)any(5);
            if (any(200) == 0) fake.no_map = 1;
            if (any(200) == 0) fake.no_state = 1;
            if (any(200) == 0) fake.no_pages = 1;
            if (any(200) == 0) fake.flush_result = WS_AGAIN;
            if (any(1000) == 0) fake.dead = 200 + (int32_t)any(9);
            fake.clock_step = any(3) ? 0 : (int)any(200000);
            fake.now += any(50) ? any(2000000) : any(3) * S;
            for (uint32_t k = any(6); k; k--) devices_do();
            CHECK(turn());
            fake.dead = 0;
        }
        if (i % 40 == 0) {
            attach(&A, 1, 1 + shown % 2);
            commit(&A, 1);
            PUT(&A, WIN_SYNC, token, .token = i);
            go(&A);
            unsigned turns = 0;
            do {
                pass(MS);
                events(&A);
            } while (!dones && ++turns < 100);
            CHECK(dones == 1 && done == i);
            if (turns > slowest) slowest = turns;
            shown++;
            busy += ws.nclients > 4;
        }
        if (i % 5000 == 0) {
            for (int k = 0; k < 7; k++)
                if (b[k].on) leave(&b[k]);
            fake.clock_step = fake.no_recv = fake.no_send = fake.flush_result = 0;
            for (int k = 0; k < 3; k++) fake_event(k, (struct ws_input){ .time = fake.now, .dropped = 1 });
            fake_event(2, (struct ws_input){ .time = fake.now, .type = 3, .value = 32768 });       /* on A's: no picture there */
            fake_event(2, (struct ws_input){ .time = fake.now, .type = 3, .code = 1, .value = 32768 });
            fake_event(2, (struct ws_input){ .time = fake.now });
            for (int k = 1; k >= 0; k--) fake_event(2, (struct ws_input){ .time = fake.now, .type = 1, .code = 0x110, .value = k });      /* and pressed */
            for (int k = 0; k < 8; k++) pass(20 * MS);
            CHECK(ws.nclients == 1);
            CHECK(ws.seat->on && ws.seat->on->client->pid == 100 && ws.seat->focus == ws.seat->on);
            for (uint32_t k = 0; k < KEY_CODES / 8; k++) CHECK(!ws.seat->dev[0].held[k] && !ws.seat->told[k]);
            SHOWS({ shown % 2 ? 1 : 2, 110, 70, 100, 60 });
            fake.no_map = fake.no_state = fake.no_pages = 0;
        }
        if (check_failures) break;
    }
    int never = 0;
    for (uint32_t i = 0; i < win_table.n; i++)
        never += win_table.msg[i].dir == WIN_DIR_REQUEST && win_table.msg[i].op != WIN_HELLO && !kinds[win_table.msg[i].op & 0xff];
    printf("sessions: %u packets in %u sessions, %u refused, %u pictures shown, the slowest after %u turns, %d kinds never made\n",
           sent, sessions, refused, shown, slowest, never);
    CHECK(!never && sessions > 3000 && busy > shown / 2 && refused < sent / 4);
    CHECK(slowest < 60);                                /* no memory to send or read, five times over: 50 ms */
    for (int k = 0; k < 7; k++)
        if (b[k].on) leave(&b[k]);
    end(&A);
    down();
}

int main(void) {
    test_places();
    test_first_look();
    test_turns();
    test_whole();
    test_whole_memory();
    test_tricks();
    test_sessions();
    CHECK_DONE("test_ws_bad");
}
