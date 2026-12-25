/* What a program's objects live through (user/winserver/session.c): made,
 * destroyed, gone; who still has a buffer or a pool; states until COMMIT and
 * after it; settings; and what the other parts are told, one change at a time.
 * The later steps build on exactly this. Our own code. */
#include "ws_prog.h"

static struct ws_client *C;                             /* A's side in the server */

/* ---- is everything where it should be ---- */
/* Counts it all again from what the surfaces and buffers say. */
static int table_ok(const struct ws_ids *t) {
    uint8_t seen[WIN_MAX_BUFFERS] = { 0 };
    if (t->n + t->nfree > t->made || t->made > t->max) return 0;
    for (uint32_t i = 0; i < t->n; i++) {
        if (i && t->ref[i].id <= t->ref[i - 1].id) return 0;
        if (t->ref[i].id > t->last || t->ref[i].slot >= t->made || seen[t->ref[i].slot]++) return 0;
    }
    for (uint32_t i = 0; i < t->nfree; i++)
        if (t->free[i] >= t->made || seen[t->free[i]]++) return 0;
    return 1;
}
static int sound(struct ws_client *c) {
    static uint32_t uses[WIN_MAX_BUFFERS], pools[WIN_MAX_POOLS];
    uint32_t children = 0, linked = 0;
    uint64_t bytes = 0;
    memset(uses, 0, sizeof uses);
    memset(pools, 0, sizeof pools);
    if (!table_ok(&c->pools) || !table_ok(&c->buffers) || !table_ok(&c->surfaces) || !table_ok(&c->offers)) return 0;
    if (c->doomed || c->gone || c->dying) return 0;     /* only while it is being passed on */
    if (c->surfaces.n + c->surfaces.nfree != c->surfaces.made || c->buffers.n + c->buffers.nfree != c->buffers.made) return 0;
    for (uint32_t i = 0; i < c->surfaces.n; i++) {
        struct ws_surface *s = &c->surface[c->surfaces.ref[i].slot];
        struct ws_buffer *b[] = { s->cur.buffer, s->next.buffer, s->cur.glass.mask, s->next.glass.mask, s->cursor.buffer };
        if (s->id != c->surfaces.ref[i].id || s->client != c) return 0;
        for (int k = 0; k < 5; k++) uses[b[k] ? b[k] - c->buffer : 0] += b[k] != 0;
        children += s->parent != 0;
        for (struct ws_surface *k = s->child, *was = 0; k; was = k, k = k->sibling) {
            linked++;
            if (k->parent != s || k->prev != was || (!k->sibling && s->last != k)) return 0;
        }
    }
    if (children != linked) return 0;
    for (uint32_t i = 0; i < c->buffers.n; i++) {
        struct ws_buffer *b = &c->buffer[c->buffers.ref[i].slot];
        if (b->id != c->buffers.ref[i].id || b->uses != uses[b - c->buffer]) return 0;
        if (!b->pool->at || !win_buffer_fits((uint64_t)(b->at - b->pool->at), b->stride, b->h, b->pool->bytes)) return 0;
        pools[b->pool - c->pool]++;
    }
    for (uint32_t i = 0; i < c->pools.n; i++) pools[c->pools.ref[i].slot]++;
    for (uint32_t i = 0; i < c->pools.made; i++) {
        if (!pools[i] != !c->pool[i].at || (pools[i] && c->pool[i].uses != pools[i])) return 0;
        if (pools[i]) bytes += c->pool[i].bytes;
    }
    return bytes == c->pool_bytes;
}

/* What is waiting from A is handled, each change passed on as main.c does: the
 * changes as one line, "NEW1 COMMIT1 GONE1 SET1:WINDOW_TITLE ASK1:WINDOW_STATE". */
static struct win_record asked;                         /* the last ASK's */
static struct ws_surface *second;
static int32_t took;
static int changed[4096], nchanged;                     /* the same as numbers: kind * 100000 + the surface */
static const char *changes(void) {
    static char line[65536];
    static const char *const name[] = { 0, "NEW", "COMMIT", "GONE", "SET", "ASK" };
    struct ws_change ch;
    size_t n = 0;
    line[0] = 0;
    nchanged = 0;
    for (;;) {
        ws.msg = (struct ws_msg){ .buf = ws.packet };
        if (fake_sys.recv(0, C->ch, &ws.msg) != WS_OK) return line;
        session_packet(&ws, C);
        while (session_step(&ws, C, &ch)) {
            CHECK(ch.c == C && ch.kind && ch.kind <= WS_ASK && ch.op);
            const struct win_msg *m = win_msg_find(&win_table, ch.op);
            if (nchanged < 4096) changed[nchanged++] = (int)ch.kind * 100000 + (ch.s ? (int)ch.s->id : 0);
            if (n < 60000) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s", n ? " " : "", name[ch.kind]);
            if (ch.s && n < 60000) n += (size_t)snprintf(line + n, sizeof line - n, "%u", ch.s->id);
            if (ch.kind >= WS_SET) n += (size_t)snprintf(line + n, sizeof line - n, ":%s", m->name + 4);
            if (ch.kind == WS_GONE_SURFACE) CHECK(!ch.s->child);        /* what was on it went before */
            else if (ch.s) CHECK(session_surface(C, ch.s->id) == ch.s);
            if (ch.kind == WS_ASK) {
                asked = *ch.rec;
                second = ch.other;
                if (ch.op == WIN_OFFER_READ) took = session_take_fd(&ws, ch.rec);
                else CHECK(session_take_fd(&ws, ch.rec) == -1);
            }
            if (ch.kind == WS_NEW && ch.s->role == WIN_ROLE_WINDOW) session_configure(&ws, ch.s);
            scene_change(&ws.scene, &ch);
        }
        for (uint32_t i = 0; i < ws.msg.nfds; i++)
            if (ws.msg.fds[i] >= 0) sys_close(ws.msg.fds[i]);
        CHECK(sound(C));
    }
}
#define GIVES(want) do { go(&A); CHECK_STR(changes(), want); out_send(&ws, C); } while (0)
#define TOLD(want) CHECK_STR(events(&A), want)

static void start(void) {
    up();
    in(&A, 100);
    C = ws.client[0];
}
static void stop(void) {
    end(&A);
    turn();
    CHECK(ws.nclients == 0);
    down();
}
/* The packet ends the connection with this; then a new one. */
#define DIES(want, about) do { go(&A); changes(); CHECK(C->over); turn(); events(&A); CHECK(fatal.code == (want) && fatal.op == (about)); \
    end(&A); CHECK(ws.nclients == 0); in(&A, 100); C = ws.client[0]; } while (0)

static void on(uint32_t id, uint32_t role, uint32_t parent) {
    PUT(&A, WIN_SURFACE_CREATE, surface_create, .id = id, .role = role, .parent = parent);
}
static void gone(uint16_t op, uint32_t id) { PUT(&A, op, id, .id = id); }
static void buffer(uint32_t id, uint32_t pool, uint32_t format) {
    PUT(&A, WIN_BUFFER_CREATE, buffer_create, .id = id, .pool = pool, .w = 8, .h_px = 8, .stride = 32, .format = format);
}
static void show(uint32_t s, uint32_t b) { attach(&A, s, b); commit(&A, s); }
static struct ws_surface *S(uint32_t id) { return session_surface(C, id); }
static struct ws_buffer *Bu(uint32_t id) {
    for (uint32_t i = 0; i < C->buffers.n; i++)
        if (C->buffers.ref[i].id == id) return &C->buffer[C->buffers.ref[i].slot];
    return 0;
}

/* ---- objects ---- */
static void test_surfaces(void) {
    start();
    /* 1 is a window; 2 and 3 on it, 4 on 3, 5 on 4; 6 is its own window, 7 one
     * more that 1 owns, with 8 on it. */
    window(&A, 1);
    on(2, WIN_ROLE_SUB, 1);
    on(3, WIN_ROLE_POPUP, 1);
    on(4, WIN_ROLE_POPUP, 3);
    on(5, WIN_ROLE_SUB, 4);
    window(&A, 6);
    on(7, WIN_ROLE_WINDOW, 1);
    on(8, WIN_ROLE_POPUP, 7);
    GIVES("NEW1 NEW2 NEW3 NEW4 NEW5 NEW6 NEW7 NEW8");
    TOLD("CONFIGURE CONFIGURE CONFIGURE");
    struct ws_surface *six = S(6), *seven = S(7), *eight = S(8);
    CHECK(six && seven->parent == S(1) && S(4)->parent == S(3) && S(1)->child == S(2) && S(1)->last == seven);
    /* Each surface on it goes before it; the window it owns stays, alone. */
    gone(WIN_SURFACE_DESTROY, 1);
    commit(&A, 6);
    GIVES("GONE2 GONE5 GONE4 GONE3 SET7:WINDOW_OWNER GONE1 COMMIT6");
    CHECK(!S(1) && !S(2) && !S(3) && !S(4) && !S(5) && S(6) == six && S(7) == seven && S(8) == eight && !seven->parent &&
          eight->parent == seven && six->client == C);
    CHECK(ws.scene.top == seven && seven->below == six && ws.scene.bottom == six);
    /* Gone: a request does nothing, and what is made on it is gone too. A window
     * just has no owner. The id is used up all the same. */
    show(1, 0);
    gone(WIN_SURFACE_DESTROY, 1);
    PUT(&A, WIN_WINDOW_STATE, window_state, .surface = 1, .set = WIN_ST_FILLED);
    on(9, WIN_ROLE_POPUP, 3);
    commit(&A, 9);
    on(10, WIN_ROLE_WINDOW, 1);
    GIVES("NEW10");
    CHECK(!S(9) && S(10) && !S(10)->parent && C->surfaces.last == 10);
    /* In the middle of its siblings. */
    on(11, WIN_ROLE_SUB, 10);
    on(12, WIN_ROLE_SUB, 10);
    on(13, WIN_ROLE_SUB, 10);
    gone(WIN_SURFACE_DESTROY, 12);
    gone(WIN_SURFACE_DESTROY, 13);
    gone(WIN_SURFACE_DESTROY, 11);
    GIVES("NEW11 NEW12 NEW13 GONE12 GONE13 GONE11");
    on(9, WIN_ROLE_WINDOW, 0);
    DIES(WIN_E_ID, WIN_SURFACE_CREATE);                 /* gone isn't free */
    gone(WIN_SURFACE_DESTROY, 1);
    DIES(WIN_E_ID, WIN_SURFACE_DESTROY);                /* a new connection: never made */
    /* What can be on what. */
    on(1, WIN_ROLE_ICON, 0);
    on(2, WIN_ROLE_POPUP, 1);
    GIVES("NEW1");                                      /* the one that isn't allowed was never there */
    CHECK(C->surfaces.n == 1);
    commit(&A, 1);
    DIES(WIN_E_ROLE, WIN_SURFACE_CREATE);
    window(&A, 1);
    on(2, WIN_ROLE_POPUP, 1);
    on(3, WIN_ROLE_WINDOW, 2);
    DIES(WIN_E_ROLE, WIN_SURFACE_CREATE);
    stop();
}

/* As many as you like one after the other: only those alive count. */
static void test_reuse(void) {
    static struct ws_surface *at[WIN_MAX_SURFACES + 1];
    start();
    window(&A, 1);
    picture(&A, 1, 8, 8);
    show(1, 1);
    go(&A);
    changes();
    struct ws_surface *one = S(1);
    struct ws_buffer *pic = Bu(1);
    uint32_t id = 1;
    for (int round = 0; round < 3; round++) {
        for (int i = 1; i < WIN_MAX_SURFACES; i++) window(&A, ++id);
        go(&A);
        changes();
        CHECK(C->surfaces.n == WIN_MAX_SURFACES && !C->over);
        events(&A);
        for (int i = 1; i < WIN_MAX_SURFACES; i++) at[i] = S(id - WIN_MAX_SURFACES + 1 + (uint32_t)i);
        /* Every other one goes; the rest stay where they are. */
        for (int i = 1; i < WIN_MAX_SURFACES; i += 2) gone(WIN_SURFACE_DESTROY, id - WIN_MAX_SURFACES + 1 + (uint32_t)i);
        go(&A);
        changes();
        int moved = 0;
        for (int i = 2; i < WIN_MAX_SURFACES; i += 2) moved += S(id - WIN_MAX_SURFACES + 1 + (uint32_t)i) != at[i];
        CHECK(!moved);
        for (int i = 2; i < WIN_MAX_SURFACES; i += 2) gone(WIN_SURFACE_DESTROY, id - WIN_MAX_SURFACES + 1 + (uint32_t)i);
        go(&A);
        changes();
        CHECK(C->surfaces.n == 1 && C->surfaces.made == WIN_MAX_SURFACES && S(1) == one);
    }
    id = 1;
    for (int round = 0; round < 3; round++) {
        for (int i = 1; i < WIN_MAX_BUFFERS; i++) {
            buffer(++id, 1, WIN_XRGB8888);
            if (A.w.records == 500) go(&A), changes();
        }
        go(&A);
        changes();
        CHECK(C->buffers.n == WIN_MAX_BUFFERS && !C->over);
        for (int i = 1; i < WIN_MAX_BUFFERS; i++) gone(WIN_BUFFER_DESTROY, id - (uint32_t)i + 1);
        go(&A);
        changes();
        CHECK(C->buffers.n == 1 && C->buffers.made == WIN_MAX_BUFFERS && one->cur.buffer == pic && pic->id == 1);
    }
    int before = fake_left();
    for (uint32_t i = 2; i < 3 * WIN_MAX_POOLS; i++) {
        pool(&A, i, fake_shm(4096), 4096);
        gone(WIN_POOL_DESTROY, i);
        if (i % 10 == 0) go(&A), changes();
    }
    GIVES("");
    CHECK(fake_left() == before && C->pools.n == 1 && C->pool_bytes == C->pool[0].bytes);
    stop();
}

static void test_pools(void) {
    start();
    window(&A, 1);
    picture(&A, 1, 100, 60);
    show(1, 1);
    GIVES("NEW1 COMMIT1");
    int before = fake_left();
    /* Its buffers stay usable, also ones that aren't shown yet. */
    uint64_t bytes = C->pool_bytes;
    gone(WIN_POOL_DESTROY, 1);
    gone(WIN_POOL_DESTROY, 1);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(fake_left() == before && C->pool_bytes == bytes && C->pools.n == 0);
    turn();
    SHOWS({ 1, 110, 70, 100, 60 });
    /* A buffer in a pool that is gone is gone. */
    buffer(2, 1, WIN_XRGB8888);
    show(1, 2);
    gone(WIN_BUFFER_DESTROY, 2);
    GIVES("COMMIT1");
    CHECK(!Bu(2) && S(1)->cur.buffer == Bu(1));
    /* The last buffer takes the memory with it. */
    gone(WIN_BUFFER_DESTROY, 1);
    GIVES("COMMIT1");
    CHECK(fake_left() == before - 1 && !C->pool_bytes && !S(1)->cur.buffer);
    turn();
    BLACK();
    TOLD("CONFIGURE");                                  /* no RELEASE for what it destroyed itself */
    /* A destroyed pool counts until then: against the number, and the bytes. */
    for (uint32_t i = 2; i < 2 + WIN_MAX_POOLS; i++) {
        pool(&A, i, fake_shm(4096), 4096);
        buffer(i + 10, i, WIN_XRGB8888);
        gone(WIN_POOL_DESTROY, i);
        if (i % 10 == 0) go(&A), changes();
    }
    GIVES("");
    /* n counts what still has an id; what costs something is ids_held. */
    CHECK(!C->over && C->pools.n == 0 && ids_held(&C->pools) == WIN_MAX_POOLS && C->pool_bytes == WIN_MAX_POOLS * 4096);
    gone(WIN_BUFFER_DESTROY, 20);
    GIVES("");
    CHECK(ids_held(&C->pools) == WIN_MAX_POOLS - 1);
    pool(&A, 1000, fake_shm(4096), 4096);               /* one place free again */
    GIVES("");
    CHECK(!C->over);
    pool(&A, 1001, fake_shm(4096), 4096);
    DIES(WIN_E_LIMIT, WIN_POOL_CREATE);
    pool(&A, 1, fake_shm(256u << 20), 256u << 20);
    buffer(1, 1, WIN_XRGB8888);
    gone(WIN_POOL_DESTROY, 1);
    pool(&A, 2, fake_shm(4096), 4096);
    DIES(WIN_E_LIMIT, WIN_POOL_CREATE);
    gone(WIN_POOL_DESTROY, 1);
    DIES(WIN_E_ID, WIN_POOL_DESTROY);
    gone(WIN_BUFFER_DESTROY, 1);
    DIES(WIN_E_ID, WIN_BUFFER_DESTROY);
    stop();
}

/* A buffer is the program's again once no surface has it: told once. */
static void test_release(void) {
    start();
    window(&A, 1);
    window(&A, 2);
    picture(&A, 1, 30, 20);
    picture(&A, 2, 30, 20);
    show(1, 1);
    show(1, 1);
    show(2, 1);
    GIVES("NEW1 NEW2 COMMIT1 COMMIT1 COMMIT2");
    TOLD("CONFIGURE CONFIGURE");
    show(1, 2);
    GIVES("COMMIT1");
    TOLD("");                                           /* 2 still shows it */
    attach(&A, 1, 1);
    show(2, 2);
    GIVES("COMMIT2");
    TOLD("");                                           /* and 1 is about to */
    attach(&A, 1, 1);
    GIVES("");
    TOLD("");                                           /* it still is */
    attach(&A, 1, 0);
    GIVES("");
    TOLD("BUFFER_RELEASE");                             /* it changed its mind */
    CHECK(released == 1);
    attach(&A, 1, 2);
    attach(&A, 1, 1);
    attach(&A, 1, 1);
    attach(&A, 1, 2);
    commit(&A, 1);
    GIVES("COMMIT1");
    TOLD("");                                           /* 1 was only looked at; 2 is shown by both */
    gone(WIN_SURFACE_DESTROY, 1);
    GIVES("GONE1");
    TOLD("");
    gone(WIN_SURFACE_DESTROY, 2);
    GIVES("GONE2");
    TOLD("BUFFER_RELEASE");                             /* the last that showed it */
    CHECK(released == 2);
    /* A destroyed one: off every surface at once, also where it was only
     * attached, and never heard of again. */
    window(&A, 3);
    window(&A, 4);
    window(&A, 5);
    show(3, 1);
    show(4, 2);
    show(5, 1);
    attach(&A, 4, 1);
    attach(&A, 5, 1);
    GIVES("NEW3 NEW4 NEW5 COMMIT3 COMMIT4 COMMIT5");
    PUT(&A, WIN_COMMIT, commit, .surface = 3, .configure = S(3)->configure);
    GIVES("COMMIT3");
    CHECK(!S(3)->cur.what && S(3)->cur.configure);
    turn();
    gone(WIN_BUFFER_DESTROY, 1);
    GIVES("COMMIT3 COMMIT5");
    CHECK(!S(3)->cur.buffer && !S(5)->cur.buffer && !S(5)->next.buffer && !S(4)->next.buffer && S(4)->cur.buffer == Bu(2));
    CHECK(S(3)->cur.what == WS_HAS_BUFFER && S(3)->cur.damage.all && !S(3)->cur.configure && S(3)->answered);
    turn();
    SHOWS({ 2, 145, 90, 30, 20 });
    commit(&A, 4);                                      /* what it had attached is nothing now */
    show(3, 1);                                         /* gone: this does nothing */
    GIVES("COMMIT4 COMMIT3");
    turn();
    BLACK();
    TOLD("CONFIGURE CONFIGURE CONFIGURE BUFFER_RELEASE");
    CHECK(released == 2);
    stop();
}

/* ---- the next state and the current one ---- */
static void list(uint16_t op, uint32_t s, uint32_t n, int all, int32_t from) {
    struct win_rect r[WIN_MAX_RECTS];
    for (uint32_t i = 0; i < n; i++) r[i] = (struct win_rect){ from + (int32_t)i, 0, 1, 1 };
    struct win_piece p = { r, n * sizeof r[0] };
    CHECK(!win_put(&A.w, op, &(struct win_rects){ .surface = s, .all = (uint32_t)all }, &p, 1, 0, 0));
}
static int has(const struct ws_rects *r, uint32_t n, int all, int32_t last) {
    return r->n == n && r->all == all && (!n) == (!r->r) && (!n || r->r[n - 1].x == last);
}
static void test_commit(void) {
    start();
    window(&A, 1);
    GIVES("NEW1");
    struct ws_surface *s = S(1);
    CHECK(has(&s->cur.input, 0, 1, 0) && has(&s->cur.opaque, 0, 0, 0) && s->set.opacity == 65535 && s->set.level == WIN_LEVEL_NORMAL &&
          s->set.frame == WIN_FRAME_FULL && !s->set.flags && !s->commits);
    /* Nothing holds before COMMIT; without a new buffer it is a commit too. */
    list(WIN_OPAQUE, 1, 2, 0, 10);
    list(WIN_OPAQUE, 1, 3, 0, 20);                      /* replaces */
    list(WIN_INPUT_AREA, 1, 0, 0, 0);
    list(WIN_DAMAGE, 1, 2, 0, 30);
    list(WIN_DAMAGE, 1, 3, 0, 40);                      /* is added */
    GIVES("");
    CHECK(has(&s->cur.input, 0, 1, 0) && has(&s->cur.opaque, 0, 0, 0) && has(&s->cur.damage, 0, 0, 0));
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(s->commits == 1 && s->cur.what == (WS_HAS_OPAQUE | WS_HAS_INPUT) && !s->next.what);
    CHECK(has(&s->cur.opaque, 3, 0, 22) && has(&s->cur.input, 0, 0, 0) && has(&s->cur.damage, 5, 0, 42) && s->cur.damage.r[1].x == 31);
    /* What wasn't asked for again stays, but the damage is over. */
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(!s->cur.what && has(&s->cur.opaque, 3, 0, 22) && has(&s->cur.input, 0, 0, 0) && has(&s->cur.damage, 0, 0, 0));
    /* As many as one request may hold; one more is all of it, and stays so. */
    list(WIN_DAMAGE, 1, 60, 0, 0);
    list(WIN_DAMAGE, 1, 4, 0, 60);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(has(&s->cur.damage, 64, 0, 63));
    list(WIN_DAMAGE, 1, 64, 0, 0);
    list(WIN_DAMAGE, 1, 1, 0, 0);
    list(WIN_DAMAGE, 1, 1, 0, 0);
    list(WIN_INPUT_AREA, 1, 0, 1, 0);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(has(&s->cur.damage, 0, 1, 0) && has(&s->cur.input, 0, 1, 0));
    /* Attaching changes the content alone, and nothing else changes that. */
    picture(&A, 1, 30, 20);
    CHECK(!win_put(&A.w, WIN_ATTACH, &(struct win_attach){ .surface = 1, .buffer = 1, .scale = 512, .src = { 1, 2, 256, 512 },
                   .dst_w = 5, .dst_h = 6 }, 0, 0, 0, 0));
    commit(&A, 1);
    list(WIN_OPAQUE, 1, 0, 1, 0);
    commit(&A, 1);
    GIVES("COMMIT1 COMMIT1");
    CHECK(s->cur.buffer == Bu(1) && s->cur.scale == 512 && s->cur.src.y == 2 && s->cur.dst_w == 5 && s->cur.dst_h == 6 &&
          has(&s->cur.opaque, 0, 1, 0) && has(&s->cur.input, 0, 1, 0) && s->cur.what == WS_HAS_OPAQUE);
    stop();
}

static void test_configure(void) {
    start();
    window(&A, 1);
    window(&A, 2);
    GIVES("NEW1 NEW2");
    TOLD("CONFIGURE CONFIGURE");
    struct ws_surface *s = S(1);
    CHECK(s->configure == 1 && S(2)->configure == 1 && !s->answered);       /* each surface counts its own */
    s->want.r = (struct win_rect){ 256, 512, 1024, 2048 };
    s->want.states = WIN_ST_ACTIVE | WIN_ST_FILLED;
    s->want.frame = (struct ws_edges){ 1, 2, 3, 4 };
    session_configure(&ws, s);
    out_send(&ws, C);
    TOLD("CONFIGURE");
    CHECK(conf.surface == 1 && conf.serial == 2 && conf.r.x == 256 && conf.r.h == 2048 && conf.states == (WIN_ST_ACTIVE | WIN_ST_FILLED) &&
          conf.left == 1 && conf.top == 2 && conf.right == 3 && conf.bottom == 4 && conf.output == WS_OUTPUT_ID && conf.scale == 256);
#define ANSWER(q, now, last) do { PUT(&A, WIN_COMMIT, commit, .surface = 1, .configure = q); GIVES("COMMIT1"); \
    CHECK(s->cur.configure == (now) && s->answered == (last)); } while (0)
    ANSWER(0, 0, 0);
    ANSWER(3, 0, 0);                                    /* never sent: says nothing */
    session_configure(&ws, S(2));
    session_configure(&ws, S(2));
    ANSWER(3, 0, 0);                                    /* to another surface, but not to this one */
    ANSWER(0xffffffff, 0, 0);
    ANSWER(1, 1, 1);
    ANSWER(0, 0, 1);
    ANSWER(2, 2, 2);
    ANSWER(1, 0, 2);                                    /* nor does one from before the last answer */
    ANSWER(2, 2, 2);
    on(9, WIN_ROLE_ICON, 0);                            /* never got one: whatever it says */
    PUT(&A, WIN_COMMIT, commit, .surface = 9, .configure = 0xffffffff);
    GIVES("NEW9 COMMIT9");
    CHECK(!S(9)->cur.configure && !S(9)->answered);
    /* The numbers start again after the last one; 0 is left out. */
    s->configure = s->answered = 0xfffffffe;
    session_configure(&ws, s);
    session_configure(&ws, s);
    CHECK(s->configure == 1);
    ANSWER(2, 0, 0xfffffffe);
    ANSWER(0xffffffff, 0xffffffff, 0xffffffff);
    ANSWER(1, 1, 1);
    /* Those of input are the program's, and start again the same way. */
    uint32_t n = session_serial(C);
    CHECK(session_serial(C) == n + 1);
    C->serial = 0xfffffffe;
    CHECK(session_serial(C) == 0xffffffff && session_serial(C) == 1);
    stop();
}

static void test_frames(void) {
    start();
    window(&A, 1);
#define FRAME(t) PUT(&A, WIN_FRAME, frame, .surface = 1, .want = WIN_WANT_DRAW, .token = t)
    FRAME(11);
    FRAME(12);
    commit(&A, 1);
    FRAME(13);
    GIVES("NEW1 COMMIT1");
    struct ws_surface *s = S(1);
    CHECK(s->nframes == 2 && s->nasked == 1 && s->frame[0].token == 11 && s->frame[1].commit == 1 && s->frame[2].token == 13 &&
          s->frame[2].want == WIN_WANT_DRAW);
    session_answered(s, 0);
    CHECK(s->nframes == 1 && s->nasked == 1 && s->frame[0].token == 12 && s->frame[1].token == 13);
    commit(&A, 1);
    commit(&A, 1);
    GIVES("COMMIT1 COMMIT1");
    CHECK(s->nframes == 2 && !s->nasked && s->frame[1].token == 13 && s->frame[1].commit == 2);
    FRAME(14);
    FRAME(15);
    GIVES("");
    CHECK(s->nframes == 2 && s->nasked == 2);
    session_answered(s, 1);
    CHECK(s->nframes == 1 && s->frame[0].token == 12 && s->frame[1].token == 14 && s->frame[2].token == 15);
    FRAME(16);
    GIVES("");
    FRAME(17);
    DIES(WIN_E_LIMIT, WIN_FRAME);
    stop();
}

/* z of each sub, from 2 on, as "2 -1 1". */
static const char *order(uint32_t to) {
    static char line[64];
    size_t n = 0;
    for (uint32_t i = 2; i <= to; i++) n += (size_t)snprintf(line + n, sizeof line - n, "%s%d", n ? " " : "", S(i)->z);
    return line;
}
static void place(uint32_t s, uint32_t above, int below, int32_t x) {
    PUT(&A, WIN_SUB_PLACE, sub_place, .surface = s, .above = above, .below = (uint32_t)below, .x = x, .y = -x);
}
static void test_subs(void) {
    start();
    window(&A, 1);
    for (uint32_t i = 2; i <= 5; i++) on(i, WIN_ROLE_SUB, 1);
    on(6, WIN_ROLE_POPUP, 1);
    place(2, 1, 0, 7);
    commit(&A, 2);
    go(&A);
    changes();
    CHECK_STR(order(5), "0 0 0 0");                     /* the PARENT's commit places them */
    CHECK(S(2)->x == 0);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK_STR(order(6), "1 2 3 4 0");                   /* each new one on top, unless told otherwise */
    CHECK(S(2)->x == 7 && S(2)->y == -7);
#define PLACES(want, ...) do { __VA_ARGS__; commit(&A, 1); GIVES("COMMIT1"); CHECK_STR(order(5), want); } while (0)
    PLACES("2 1 3 4", place(3, 2, 1, 0));               /* just under a sibling */
    PLACES("4 1 2 3", place(2, 5, 0, 0));               /* over the topmost */
    PLACES("3 1 -1 2", place(4, 1, 1, 0));              /* just under the parent */
    PLACES("2 1 -2 -1", place(5, 1, 1, 0));
    PLACES("1 -3 -2 -1", place(3, 4, 1, 0));            /* under one that is under it */
    PLACES("-1 -4 -3 -2", place(2, 5, 0, 0));           /* over one that is under it: still under */
    PLACES("-1 -3 1 -2", place(4, 1, 0, 0));            /* just over the parent */
    PLACES("-1 1 2 -2", place(3, 1, 0, 0));
    PLACES("1 2 3 -1", place(2, 3, 1, 0); place(2, 4, 1, 0); place(2, 3, 1, 0));   /* one after the other */
    gone(WIN_SURFACE_DESTROY, 3);
    commit(&A, 1);
    GIVES("GONE3 COMMIT1");
    CHECK(S(2)->z == 1 && S(4)->z == 2 && S(5)->z == -1);
    place(2, 3, 0, 9);                                  /* beside one that is gone: nothing */
    GIVES("");
    CHECK(S(2)->next_x != 9);
    place(2, 2, 0, 0);
    DIES(WIN_E_ROLE, WIN_SUB_PLACE);
    window(&A, 1);
    on(2, WIN_ROLE_SUB, 1);
    on(3, WIN_ROLE_POPUP, 1);
    place(2, 3, 0, 0);
    DIES(WIN_E_ROLE, WIN_SUB_PLACE);
    window(&A, 1);
    window(&A, 2);
    on(3, WIN_ROLE_SUB, 1);
    place(3, 2, 0, 0);
    DIES(WIN_E_ROLE, WIN_SUB_PLACE);
    window(&A, 1);
    window(&A, 2);
    on(3, WIN_ROLE_SUB, 1);
    on(4, WIN_ROLE_SUB, 2);
    place(3, 4, 0, 0);                                  /* a sub, but on another window */
    DIES(WIN_E_ROLE, WIN_SUB_PLACE);
    window(&A, 1);
    place(1, 1, 0, 0);
    DIES(WIN_E_ROLE, WIN_SUB_PLACE);
    stop();
}

/* ---- masks and cursors have buffers too ---- */
static void mask(uint32_t s, uint32_t b, uint32_t n) {
    struct win_glass g[WIN_MAX_GLASS];
    for (uint32_t i = 0; i < n; i++) g[i] = (struct win_glass){ { (int32_t)i, 0, 1, 1 }, 0, WIN_GLASS_BAR, 0, 0 };
    struct win_piece p = { g, n * sizeof g[0] };
    CHECK(!win_put(&A.w, WIN_GLASS, &(struct win_glass_set){ .surface = s, .mask = b }, &p, 1, 0, 0));
}
static void cursor(uint32_t s, uint32_t b) {
    PUT(&A, WIN_CURSOR_IMAGE, cursor_image, .surface = s, .buffer = b, .scale = b ? 256 : 0, .hot_x = b ? 3 : 0, .hot_y = b ? 4 : 0);
}
static void test_glass_cursor(void) {
    start();
    window(&A, 1);
    picture(&A, 1, 30, 20);
    buffer(2, 1, WIN_A8);
    buffer(3, 1, WIN_A8);
    mask(1, 2, 3);
    GIVES("NEW1");
    struct ws_surface *s = S(1);
    CHECK(!s->cur.glass.n && s->next.glass.n == 3);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(s->cur.what == WS_HAS_GLASS && s->cur.glass.n == 3 && s->cur.glass.r[2].r.x == 2 &&
          s->cur.glass.mask == Bu(2) && !s->next.glass.mask);
    mask(1, 3, 1);
    mask(1, 3, 0);
    commit(&A, 1);
    GIVES("COMMIT1");
    CHECK(!s->cur.glass.n && !s->cur.glass.r && s->cur.glass.mask == Bu(3));
    TOLD("CONFIGURE BUFFER_RELEASE");
    CHECK(released == 2);
    /* A cursor's holds at once. */
    PUT(&A, WIN_CURSOR, cursor, .surface = 1, .shape = WIN_CUR_TEXT);
    cursor(1, 1);
    GIVES("SET1:CURSOR SET1:CURSOR_IMAGE");
    CHECK(s->cursor.shape == WIN_CUR_TEXT && s->cursor.buffer == Bu(1) && s->cursor.scale == 256 &&
          s->cursor.hot_x == 3 && s->cursor.hot_y == 4);
    cursor(1, 1);
    GIVES("SET1:CURSOR_IMAGE");
    TOLD("");
    cursor(1, 0);
    GIVES("SET1:CURSOR_IMAGE");
    TOLD("BUFFER_RELEASE");
    CHECK(released == 1 && !s->cursor.buffer);
    /* One buffer in every place at once, destroyed: one change for the content,
     * one for the cursor. */
    mask(1, 3, 1);
    show(1, 3);
    mask(1, 3, 2);
    attach(&A, 1, 3);
    cursor(1, 3);
    GIVES("COMMIT1 SET1:CURSOR_IMAGE");
    CHECK(Bu(3)->uses == 5);
    gone(WIN_BUFFER_DESTROY, 3);
    GIVES("COMMIT1 SET1:CURSOR_IMAGE");
    CHECK(s->cur.what == (WS_HAS_BUFFER | WS_HAS_GLASS) && !s->cur.buffer && !s->cur.glass.mask && s->cur.glass.n == 1 &&
          !s->next.buffer && !s->next.glass.mask && !s->cursor.buffer);
    TOLD("");
    mask(1, 3, 1);                                      /* gone: all of the request does nothing */
    cursor(1, 3);
    GIVES("");
    CHECK(s->next.glass.n == 2);
    mask(1, 1, 1);
    DIES(WIN_E_FORMAT, WIN_GLASS);
    window(&A, 1);
    mask(1, 1, 1);
    DIES(WIN_E_ID, WIN_GLASS);
    window(&A, 1);
    cursor(1, 1);
    DIES(WIN_E_ID, WIN_CURSOR_IMAGE);
    /* All of it goes back with the surface. */
    window(&A, 1);
    picture(&A, 1, 30, 20);
    buffer(2, 1, WIN_A8);
    mask(1, 2, 4);
    show(1, 1);
    mask(1, 2, 4);
    attach(&A, 1, 1);
    cursor(1, 1);
    gone(WIN_SURFACE_DESTROY, 1);
    GIVES("NEW1 COMMIT1 SET1:CURSOR_IMAGE GONE1");
    TOLD("CONFIGURE BUFFER_RELEASE BUFFER_RELEASE");
    CHECK(!Bu(1)->uses && !Bu(2)->uses);
    stop();
}

/* ---- settings and requests for the other parts ---- */
static void title(uint32_t s, const char *t, size_t n) {
    struct win_piece p = { t, n };
    CHECK(!win_put(&A.w, WIN_WINDOW_TITLE, &(struct win_text){ .surface = s }, &p, 1, 0, 0));
}
static void owned(uint32_t s, uint32_t by, uint32_t flags) {
    PUT(&A, WIN_WINDOW_OWNER, window_owner, .surface = s, .owner = by, .flags = flags);
}
static void test_settings(void) {
    start();
    window(&A, 1);
    title(1, "Paper", 5);
    title(1, "Note", 4);
    GIVES("NEW1 SET1:WINDOW_TITLE SET1:WINDOW_TITLE");
    struct ws_surface *s = S(1);
    CHECK(s->title_len == 4 && !memcmp(s->title, "Note", 4));
    title(1, "", 0);
    struct win_area a[2] = { { { 1, 2, 3, 4 }, WIN_AREA_DRAG, 0 }, { { 5, 6, 7, 8 }, WIN_AREA_CLOSE, 0 } };
    CHECK(!win_put(&A.w, WIN_WINDOW_AREAS, &(struct win_areas){ .surface = 1 }, &(struct win_piece){ a, sizeof a }, 1, 0, 0));
    GIVES("SET1:WINDOW_TITLE SET1:WINDOW_AREAS");
    CHECK(!s->title && !s->title_len && s->nareas == 2 && s->areas[1].r.h == 8 && s->areas[1].kind == WIN_AREA_CLOSE);
    CHECK(!win_put(&A.w, WIN_WINDOW_AREAS, &(struct win_areas){ .surface = 1 }, 0, 0, 0, 0));
#define LIMITS(...) PUT(&A, WIN_WINDOW_SET, window_set, .surface = 1, __VA_ARGS__)
    LIMITS(.what = WIN_SET_MIN | WIN_SET_MAX | WIN_SET_OPACITY, .min_w = 10, .min_h = 20, .max_w = 30, .max_h = 40, .opacity = 9);
    GIVES("SET1:WINDOW_AREAS SET1:WINDOW_SET");
    const struct win_window_set *t = &s->set;
    CHECK(!s->areas && !s->nareas && t->min_w == 10 && t->min_h == 20 && t->max_w == 30 && t->max_h == 40 &&
          t->opacity == 9 && t->level == WIN_LEVEL_NORMAL);
    LIMITS(.what = WIN_SET_MIN, .min_w = 35, .min_h = 45);              /* one set later wins over the other */
    GIVES("SET1:WINDOW_SET");
    CHECK(t->min_w == 35 && t->max_w == 35 && t->min_h == 45 && t->max_h == 45 && t->opacity == 9);
    LIMITS(.what = WIN_SET_MAX, .max_w = 7, .max_h = 8);
    GIVES("SET1:WINDOW_SET");
    CHECK(t->min_w == 7 && t->max_w == 7 && t->min_h == 8 && t->max_h == 8);
    LIMITS(.what = WIN_SET_MAX);
    GIVES("SET1:WINDOW_SET");
    CHECK(t->min_w == 7 && !t->max_w && t->min_h == 8 && !t->max_h);
    LIMITS(.what = WIN_SET_MIN, .min_w = 99, .min_h = 98);              /* no largest size: none to follow */
    LIMITS(.what = WIN_SET_LEVEL | WIN_SET_FLAGS | WIN_SET_FRAME, .level = WIN_LEVEL_FLOATING, .flags = WIN_F_MODAL,
           .frame = WIN_FRAME_NONE);
    GIVES("SET1:WINDOW_SET SET1:WINDOW_SET");
    CHECK(t->min_w == 99 && t->min_h == 98 && !t->max_w && !t->max_h && t->level == WIN_LEVEL_FLOATING &&
          t->flags == WIN_F_MODAL && t->frame == WIN_FRAME_NONE);
    /* Owners. */
    window(&A, 2);
    window(&A, 3);
    owned(2, 1, WIN_OWNER_FOLLOW);
    owned(3, 2, 0);
    GIVES("NEW2 NEW3 SET2:WINDOW_OWNER SET3:WINDOW_OWNER");
    CHECK(S(2)->parent == S(1) && S(2)->owner_flags == WIN_OWNER_FOLLOW && S(3)->parent == S(2));
    window(&A, 10);
    window(&A, 11);
    owned(11, 10, WIN_OWNER_FOLLOW);
    gone(WIN_SURFACE_DESTROY, 10);
    GIVES("NEW10 NEW11 SET11:WINDOW_OWNER SET11:WINDOW_OWNER GONE10");
    CHECK(!S(11)->parent && !S(11)->owner_flags);
    owned(2, 0, WIN_OWNER_FOLLOW);
    owned(1, 3, 0);                                     /* 3 is 2's, and 2 nobody's: no circle */
    GIVES("SET2:WINDOW_OWNER SET1:WINDOW_OWNER");
    CHECK(!S(2)->parent && !S(2)->owner_flags && S(1)->parent == S(3));
    owned(1, 10, 0);                                    /* gone: nothing changes */
    GIVES("");
    CHECK(S(1)->parent == S(3));
    on(12, WIN_ROLE_POPUP, 1);
    PUT(&A, WIN_POPUP_PLACE, popup_place, .surface = 12, .anchor = { 1, 2, 3, 4 }, .w = 5, .h_fx = 6,
        .side = WIN_SIDE_ABOVE, .align = WIN_ALIGN_END);
    GIVES("NEW12 SET12:POPUP_PLACE");
    CHECK(S(12)->popup.surface == 12 && S(12)->popup.anchor.w == 3 && S(12)->popup.side == WIN_SIDE_ABOVE);
    owned(2, 1, 0);
    DIES(WIN_E_FORMAT, WIN_WINDOW_OWNER);               /* 1 is 3's, 3 is 2's */
    window(&A, 1);
    on(2, WIN_ROLE_POPUP, 1);
    owned(1, 2, 0);
    DIES(WIN_E_ROLE, WIN_WINDOW_OWNER);
    window(&A, 1);
    on(2, WIN_ROLE_POPUP, 1);
    title(2, "no", 2);
    DIES(WIN_E_ROLE, WIN_WINDOW_TITLE);
    window(&A, 1);
    PUT(&A, WIN_POPUP_PLACE, popup_place, .surface = 1, .side = 1, .align = 1);
    DIES(WIN_E_ROLE, WIN_POPUP_PLACE);
    stop();
}

static void offer(uint32_t id) {
    struct win_piece p = { "text/plain", 11 };
    CHECK(!win_put(&A.w, WIN_OFFER_CREATE, &(struct win_offer_create){ .id = id, .count = 1, .actions = 1 }, &p, 1, 0, 0));
}
static void test_offers(void) {
    start();
    window(&A, 1);
    offer(1);
    offer(2);
    PUT(&A, WIN_CLIPBOARD_SET, serial_req, .id = 2);
    PUT(&A, WIN_DRAG_BEGIN, drag_begin, .surface = 1, .offer = 1);
    gone(WIN_OFFER_DESTROY, 1);
    GIVES("NEW1 ASK:OFFER_CREATE ASK:OFFER_CREATE ASK:CLIPBOARD_SET ASK1:DRAG_BEGIN ASK:OFFER_DESTROY");
    PUT(&A, WIN_CLIPBOARD_SET, serial_req, .id = 1);    /* gone */
    PUT(&A, WIN_DRAG_BEGIN, drag_begin, .surface = 1, .offer = 1);
    gone(WIN_OFFER_DESTROY, 1);
    GIVES("");
    for (uint32_t i = 3; i < 40; i++) {                 /* only those alive count */
        offer(i);
        gone(WIN_OFFER_DESTROY, i);
    }
    go(&A);
    changes();
    CHECK(!C->over && C->offers.n == 1);
    for (uint32_t i = 40; i < 40 + WIN_MAX_OFFERS - 1; i++) offer(i);
    go(&A);
    changes();
    CHECK(!C->over && C->offers.n == WIN_MAX_OFFERS);
    offer(99);
    DIES(WIN_E_LIMIT, WIN_OFFER_CREATE);
    offer(5);
    offer(5);
    DIES(WIN_E_ID, WIN_OFFER_CREATE);
    PUT(&A, WIN_CLIPBOARD_SET, serial_req, .id = 1);
    DIES(WIN_E_ID, WIN_CLIPBOARD_SET);
    window(&A, 1);
    PUT(&A, WIN_DRAG_BEGIN, drag_begin, .surface = 1, .offer = 1);
    DIES(WIN_E_ID, WIN_DRAG_BEGIN);
    stop();
}

static void test_asks(void) {
    start();
    window(&A, 1);
    window(&A, 2);
    on(3, WIN_ROLE_ICON, 0);
    GIVES("NEW1 NEW2 NEW3");
    PUT(&A, WIN_WINDOW_STATE, window_state, .surface = 1, .set = WIN_ST_FULL, .clear = WIN_ST_FILLED);
    GIVES("ASK1:WINDOW_STATE");
    CHECK(asked.f.window_state.set == WIN_ST_FULL && asked.f.window_state.clear == WIN_ST_FILLED);
    PUT(&A, WIN_WINDOW_PLACE, window_place, .surface = 2, .what = WIN_PLACE_POS, .r = { 7, 8, 0, 0 });
    PUT(&A, WIN_WINDOW_DRAG, window_drag, .surface = 1, .serial = 5, .edges = WIN_EDGE_LEFT);
    PUT(&A, WIN_WINDOW_ACTIVATE, serial_req, .id = 1, .serial = 5);
    PUT(&A, WIN_WINDOW_ICON, window_icon, .surface = 1);
    gone(WIN_WINDOW_ATTENTION, 1);
    PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 2, .serial = 5, .on = 1);
    PUT(&A, WIN_POINTER_LOCK, pointer_lock, .surface = 2, .mode = WIN_LOCK_LOCK);
    PUT(&A, WIN_POINTER_WARP, pointer_warp, .surface = 2);
    PUT(&A, WIN_TEXT_STATE, text_state, .surface = 2);
    GIVES("ASK2:WINDOW_PLACE ASK1:WINDOW_DRAG ASK1:WINDOW_ACTIVATE ASK1:WINDOW_ICON ASK1:WINDOW_ATTENTION ASK2:POINTER_CAPTURE "
          "ASK2:POINTER_LOCK ASK2:POINTER_WARP ASK2:TEXT_STATE");
    PUT(&A, WIN_WINDOW_ORDER, window_order, .surface = 1, .other = 2);
    GIVES("ASK1:WINDOW_ORDER");
    CHECK(second == S(2));
    PUT(&A, WIN_WINDOW_ORDER, window_order, .surface = 1);
    GIVES("ASK1:WINDOW_ORDER");
    CHECK(!second);
    offer(1);
    PUT(&A, WIN_DRAG_BEGIN, drag_begin, .surface = 1, .serial = 1, .offer = 1, .icon = 3);
    GIVES("ASK:OFFER_CREATE ASK1:DRAG_BEGIN");
    CHECK(second == S(3));
    /* Those without a surface, and a descriptor somebody keeps. */
    PUT(&A, WIN_MENU, menu, .surface = 0);
    PUT(&A, WIN_MENU, menu, .surface = 2);
    PUT(&A, WIN_CLIPBOARD_SET, serial_req, .id = 0, .serial = 1);
    int32_t fd = fake_pipe();
    int before = fake_left();
    CHECK(!win_put(&A.w, WIN_OFFER_READ, &(struct win_offer_io){ .id = WIN_SERVER_ID, .transfer = 1 }, 0, 0, &fd, 1));
    GIVES("ASK:MENU ASK2:MENU ASK:CLIPBOARD_SET ASK:OFFER_READ");
    CHECK(took >= 0 && fake_left() == before);
    sys_close(took);
    /* About something gone: not passed on. */
    window(&A, 4);
    gone(WIN_SURFACE_DESTROY, 4);
    PUT(&A, WIN_WINDOW_ORDER, window_order, .surface = 1, .other = 4);
    PUT(&A, WIN_POINTER_CAPTURE, serial_req, .id = 4, .on = 1);
    PUT(&A, WIN_MENU, menu, .surface = 4);
    GIVES("NEW4 GONE4");
    PUT(&A, WIN_WINDOW_ORDER, window_order, .surface = 1, .other = 3);
    DIES(WIN_E_ROLE, WIN_WINDOW_ORDER);
    PUT(&A, WIN_WINDOW_STATE, window_state, .surface = 1);
    DIES(WIN_E_ID, WIN_WINDOW_STATE);
    PUT(&A, WIN_MENU, menu, .surface = 1);
    DIES(WIN_E_ID, WIN_MENU);
    stop();
}

/* Everything it says about itself, kept; and as much as fits. */
static void test_room(void) {
    static char long_title[WIN_MAX_TITLE];
    static char app[WIN_MAX_NAME];
    memset(long_title, 'x', sizeof long_title);
    memset(app, 'a', sizeof app);
    up();
    begin(&A, 100);
    CHECK(!win_put(&A.w, WIN_HELLO, &(struct win_hello){ .magic = WIN_MAGIC, .version_min = 1, .version_max = 1, .activation = 77 },
                   &(struct win_piece){ app, sizeof app }, 1, 0, 0));
    go(&A);
    turn();
    events(&A);
    C = ws.client[0];
    CHECK(C->activation == 77 && strlen(C->app) == WIN_MAX_NAME && C->app[0] == 'a');
    /* The same request again and again takes no more room. */
    window(&A, 1);
    for (int i = 0; i < 3000; i++) {
        title(1, long_title, 1 + (size_t)i % sizeof long_title);
        list(WIN_OPAQUE, 1, (uint32_t)i % 64, 0, 0);
        list(WIN_DAMAGE, 1, 40, 0, 0);
        commit(&A, 1);
        if (A.w.len > 40000) go(&A), changes();
    }
    go(&A);
    changes();
    CHECK(!C->over && C->room.used < 20000);
    /* Nor do windows that come and go with all they have. */
    size_t used = 0;
    uint32_t id = 1;
    for (int i = 0; i < 500; i++) {
        struct win_area area = { { 1, 2, 3, 4 }, WIN_AREA_DRAG, 0 };
        window(&A, ++id);
        title(id, long_title, 200);
        CHECK(!win_put(&A.w, WIN_WINDOW_AREAS, &(struct win_areas){ .surface = id }, &(struct win_piece){ &area, sizeof area }, 1, 0, 0));
        picture(&A, id, 8, 8);
        for (int k = 0; k < 3; k++) {
            list(WIN_OPAQUE, id, 20, 0, 0);
            list(WIN_INPUT_AREA, id, 40, 0, 0);
            list(WIN_DAMAGE, id, 60, 0, 0);
            mask(id, 0, 8);
            attach(&A, id, id);
            if (k < 2) commit(&A, id);
        }
        gone(WIN_BUFFER_DESTROY, id);
        gone(WIN_POOL_DESTROY, id);
        gone(WIN_SURFACE_DESTROY, id);
        go(&A);
        changes();
        out_send(&ws, C);
        events(&A);
        if (i == 5) used = C->room.used;
    }
    CHECK(!C->over && C->room.used == used);
    /* A long title for as many windows as there may be is more than it gets. */
    uint32_t first = id;
    while (!C->over && id < first + 600) {
        window(&A, ++id);
        title(id, long_title, sizeof long_title);
        go(&A);
        changes();
        events(&A);
    }
    CHECK(C->over && id > first + 150 && id < first + WIN_MAX_SURFACES - 1);
    turn();
    events(&A);
    CHECK(fatal.code == WIN_E_MEMORY && ws.nclients == 0);
    stop();
}

/* A program that can't be told any more: nothing of its packet is done after
 * that, and a descriptor meant for it doesn't stay open. */
static void test_unheard(void) {
    start();
    fake.no_send = 1000;
    while (!C->over && C->out.n < WS_OUT_EVENTS)
        out_put(&ws, C, WIN_DONE, &(struct win_token){ .token = 1 }, 0, 0, -1);
    CHECK(!C->over);
    int32_t fd = fake_pipe();
    int before = fake_left();
    out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fd);
    CHECK(C->over && fake_left() == before - 1);
    C->over = 0;
    PUT(&A, WIN_SYNC, token, .token = 1);
    on(1, WIN_ROLE_ICON, 0);
    go(&A);
    CHECK_STR(changes(), "");
    CHECK(C->over && !S(1));
    fake.no_send = 0;
    turn();
    stop();
}

/* ---- what other parts draw ---- */
static int drawn[3];                                    /* pixels before and after the content; calls for the cursor */
static void around(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b) {
    CHECK(u == drawn && f && !box_empty(b));
    drawn[over] += (b.x1 - b.x0) * (b.y1 - b.y0);
    for (int32_t y = b.y0; y < b.y1; y++)
        for (int32_t x = b.x0; x < b.x1; x++)
            if (!over || (x == f->at.x0 && y == f->at.y0)) to->px[(int64_t)y * to->stride + x] = over ? 0xffffff : 0x808080;
}
static void pointer(void *u, const struct ws_surface *f, int over, const struct ws_screen *to, struct ws_box b) {
    CHECK(u == drawn + 2 && !f && over);
    drawn[2]++;
    if (b.x0 <= 5 && b.x1 > 5 && b.y0 <= 5 && b.y1 > 5) to->px[(int64_t)5 * to->stride + 5] = 0xff0000;
}
static uint32_t at(int32_t x, int32_t y) { return fake.shown[(size_t)y * (size_t)fake.w + (size_t)x]; }
static void test_paint(void) {
    start();
    ws.scene.frame = (struct ws_paint){ around, drawn };
    ws.scene.cursor = (struct ws_paint){ pointer, drawn + 2 };
    window(&A, 1);
    GIVES("NEW1");
    struct ws_surface *s = S(1);
    turn();
    CHECK(!drawn[0]);                                   /* it shows nothing, so nothing is around it */
    s->margin = (struct ws_edges){ 2, 20, 3, 4 };
    picture(&A, 1, 100, 60);
    show(1, 1);
    GIVES("COMMIT1");
    turn();
    CHECK(s->at.x0 == 110 && s->at.y0 == 70 && s->whole.x0 == 108 && s->whole.y0 == 50 && s->whole.x1 == 213 && s->whole.y1 == 134);
    CHECK(drawn[0] == 105 * 84 && drawn[1] == 105 * 84 && drawn[2] == 1 && fake.last_box.x0 == 108 && fake.last_box.y1 == 134);
    CHECK(at(108, 50) == 0x808080 && at(107, 50) == 0 && at(212, 133) == 0x808080 && at(110, 70) == 0xffffff &&
          at(111, 70) == pixel(1, 1, 0));
    /* Moved, with another margin: the old place is drawn too, and all of it stays
     * on the screen. */
    s->px = -50;
    s->py = 150;
    s->margin = (struct ws_edges){ 1, 1, 1, 1 };
    scene_update(&ws.scene, s);
    turn();
    CHECK(at(108, 50) == 0 && at(0, 150) == pixel(1, 50, 0) && at(50, 150) == 0x808080 && at(0, 149) == 0x808080);
    s->hidden = 1;
    scene_update(&ws.scene, s);
    turn();
    BLACK();
    CHECK(box_empty(s->at) && box_empty(s->whole));
    s->hidden = 0;
    scene_update(&ws.scene, s);
    scene_damage(&ws.scene, (struct ws_box){ -10, -10, 6, 6 });
    turn();
    CHECK(at(0, 150) == pixel(1, 50, 0) && at(5, 5) == 0xff0000);
    /* A box beside the window doesn't ask for its frame. */
    int n = drawn[0];
    scene_damage(&ws.scene, (struct ws_box){ 200, 0, 210, 10 });
    turn();
    CHECK(drawn[0] == n);
    stop();
}

/* What is at a point: the topmost window that says so. The part that draws the
 * frames says it for the whole of a window, also on top of the content. */
static uint32_t what_at(void *u, const struct ws_surface *f, int32_t x, int32_t y) {
    CHECK(u == drawn && x >= f->whole.x0 && x < f->whole.x1 && y >= f->whole.y0 && y < f->whole.y1);
    if (x < f->at.x0 - 2) return WS_ON_NOTHING;         /* a shadow */
    if (x < f->at.x0) return WS_ON_EDGE | WIN_EDGE_LEFT;
    if (y < f->at.y0) return WS_ON_BAR;
    return x == f->at.x0 && y == f->at.y0 ? WS_ON_CLOSE : WS_ON_CONTENT;
}
static void test_at(void) {
    uint32_t part = 99;
    start();
    CHECK(!scene_at(&ws.scene, 5, 5, &part) && part == WS_ON_NOTHING);
    window(&A, 1);
    window(&A, 2);
    window(&A, 3);
    picture(&A, 1, 100, 60);
    picture(&A, 2, 20, 10);
    show(1, 1);                                         /* at 110, 70 */
    show(2, 2);                                         /* over it: at 150, 95 */
    GIVES("NEW1 NEW2 NEW3 COMMIT1 COMMIT2");            /* 3 shows nothing */
#define AT(x, y, id, p) CHECK(scene_at(&ws.scene, x, y, &part) == (id ? S(id) : 0) && part == (p))
    AT(150, 95, 2, WS_ON_CONTENT);
    AT(169, 104, 2, WS_ON_CONTENT);
    AT(170, 104, 1, WS_ON_CONTENT);
    AT(149, 95, 1, WS_ON_CONTENT);
    AT(110, 70, 1, WS_ON_CONTENT);
    AT(109, 70, 0, WS_ON_NOTHING);
    AT(110, 130, 0, WS_ON_NOTHING);
    /* Room around it that nobody has drawn yet belongs to nobody. */
    S(2)->margin = (struct ws_edges){ 6, 8, 1, 1 };
    scene_update(&ws.scene, S(2));
    AT(149, 95, 1, WS_ON_CONTENT);
    ws.scene.frame = (struct ws_paint){ .hit = what_at, .u = drawn };
    AT(150, 95, 2, WS_ON_CLOSE);
    AT(151, 95, 2, WS_ON_CONTENT);
    AT(151, 94, 2, WS_ON_BAR);
    AT(148, 95, 2, WS_ON_EDGE | WIN_EDGE_LEFT);
    AT(147, 96, 1, WS_ON_CONTENT);                      /* through the shadow */
    turn();                                             /* it draws nothing: that is allowed */
    S(2)->hidden = 1;
    scene_update(&ws.scene, S(2));
    AT(151, 94, 1, WS_ON_CONTENT);
    stop();
}

/* Without input (until G9.4) nothing is pressed, recent or in focus, and who
 * asks for the pointer gets nothing. */
static void test_no_seat(void) {
    start();
    window(&A, 1);
    GIVES("NEW1");
    CHECK(!seat_held(&ws, C, session_serial(C)) && !seat_recent(&ws, C, 1) && !seat_recent(&ws, C, 0) && !seat_focused(&ws));
    seat_focus(&ws, S(1));
    seat_grab(&ws, &(struct ws_grab){ .to = S(1), .u = drawn });
    seat_release(&ws, drawn);
    CHECK(!ws_pressed(&ws, &(struct ws_press){ .s = S(1), .part = WS_ON_BAR, .button = WIN_BTN_LEFT, .clicks = 1 }));
    TOLD("CONFIGURE");
    stop();
}

/* ---- anything at all, against a model ---- */
/* What each request should do, worked out from the protocol alone: which changes
 * the other parts get, which buffers are given back, what every surface has
 * then, and what a wrong request is told. It knows nothing of slots, counts and
 * links: who still has a buffer is looked up anew each time. */
#define IDS 3000
static struct {
    int alive, role, parent;
    int next, cur, next_mask, cur_mask, cursor;         /* buffers, 0: none */
    int attached, masked;                               /* since the last COMMIT */
    int under, z, nsubs, sub[40];                       /* the subs on it, from the lowest */
    uint32_t sent, answered, configure;
} m_s[IDS];
static struct { int alive, owed, format; } m_b[IDS];
static int m_pool[IDS];                                 /* 1: there */
static int ns, nb, np;                                  /* the last id of each kind */
static int m_change[4096], m_nchange, m_back[4096], m_nback;
static uint32_t m_code, m_op;                           /* a request that ends it */

static uint32_t seed = 77;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
/* One of the last few, or now and then any there ever was. Some are gone. */
static int some(int last) { return last - (int)any(last < 8 || !any(3) ? (uint32_t)last : 8); }

static void expect(int kind, int id) { m_change[m_nchange++] = kind * 100000 + id; }
static void given_back(void) {
    for (int b = 1; b <= nb; b++) {
        if (!m_b[b].alive || !m_b[b].owed) continue;
        int has = 0;
        for (int s = 1; s <= ns && !has; s++)
            has = m_s[s].alive && (m_s[s].next == b || m_s[s].cur == b || m_s[s].next_mask == b || m_s[s].cur_mask == b ||
                                   m_s[s].cursor == b);
        if (has) continue;
        m_b[b].owed = 0;
        m_back[m_nback++] = b;
    }
}
static void sub_out(int p, int s) {
    int i = 0, n = m_s[p].nsubs;
    while (i < n && m_s[p].sub[i] != s) i++;
    if (i == n) return;
    memmove(&m_s[p].sub[i], &m_s[p].sub[i + 1], (size_t)(n - i - 1) * sizeof(int));
    m_s[p].nsubs--;
}
static void sub_in(int p, int at, int s) {
    memmove(&m_s[p].sub[at + 1], &m_s[p].sub[at], (size_t)(m_s[p].nsubs - at) * sizeof(int));
    m_s[p].sub[at] = s;
    m_s[p].nsubs++;
}
static void m_destroy(int s) {
    for (int i = 1; i <= ns; i++) {
        if (!m_s[i].alive || m_s[i].parent != s) continue;
        if (m_s[i].role != WIN_ROLE_WINDOW) m_destroy(i);
        else m_s[i].parent = 0, expect(WS_SET, i);
    }
    sub_out(m_s[s].parent, s);
    m_s[s].alive = 0;
    expect(WS_GONE_SURFACE, s);
}
static void m_destroy_buffer(int b) {
    m_b[b].alive = 0;
    for (int i = 1; i <= ns; i++) {
        if (!m_s[i].alive) continue;
        int shown = m_s[i].cur == b || m_s[i].cur_mask == b;
        if (m_s[i].next == b) m_s[i].next = 0;
        if (m_s[i].next_mask == b) m_s[i].next_mask = 0;
        if (m_s[i].cur == b) m_s[i].cur = 0;
        if (m_s[i].cur_mask == b) m_s[i].cur_mask = 0;
        if (shown) m_s[i].configure = 0, expect(WS_COMMIT, i);
        if (m_s[i].cursor == b) m_s[i].cursor = 0, expect(WS_SET, i);
    }
}
static void m_commit(int s, uint32_t q) {
    if (m_s[s].attached) {
        m_s[s].cur = m_s[s].next;
        m_s[s].next = 0;
        m_b[m_s[s].cur].owed = 1;                       /* number 0 is never alive */
    }
    if (m_s[s].masked) {
        m_s[s].cur_mask = m_s[s].next_mask;
        m_s[s].next_mask = 0;
        m_b[m_s[s].cur_mask].owed = 1;
    }
    m_s[s].attached = m_s[s].masked = 0;
    m_s[s].configure = q >= m_s[s].answered && q <= m_s[s].sent ? q : 0;
    if (m_s[s].configure) m_s[s].answered = q;
    int z = 0;
    for (int i = 0; i < m_s[s].nsubs; i++) z -= m_s[m_s[s].sub[i]].under;
    for (int i = 0; i < m_s[s].nsubs; i++) {
        int k = m_s[s].sub[i];
        m_s[k].z = m_s[k].under ? z++ : ++z;
    }
    expect(WS_COMMIT, s);
}

/* A request that breaks a rule, after which nothing more is done. */
static void wrong(int s, int b) {
    int live = m_s[s].alive, role = m_s[s].role;
#define BREAKS(code, op, ...) do { __VA_ARGS__; m_code = (code); m_op = (op); return; } while (0)
    switch (any(10)) {
    case 0: BREAKS(WIN_E_ID, WIN_SURFACE_CREATE, window(&A, (uint32_t)s));
    case 1: BREAKS(WIN_E_ID, WIN_BUFFER_CREATE, buffer((uint32_t)b, 1, WIN_XRGB8888));
    case 2: BREAKS(WIN_E_ID, WIN_POOL_DESTROY, gone(WIN_POOL_DESTROY, (uint32_t)np + 1));
    case 3: BREAKS(WIN_E_ID, WIN_BUFFER_DESTROY, gone(WIN_BUFFER_DESTROY, (uint32_t)nb + 1));
    case 4: if (!A.w.len) BREAKS(WIN_E_ORDER, WIN_HELLO, hello(&A)); break;    /* it only fits at the start */
    case 5: if (live) BREAKS(WIN_E_ID, WIN_ATTACH, attach(&A, (uint32_t)s, (uint32_t)nb + 1)); break;
    case 6: if (live && role != WIN_ROLE_WINDOW) BREAKS(WIN_E_ROLE, WIN_WINDOW_OWNER, owned((uint32_t)s, 0, 0)); break;
    case 7: if (live && role != WIN_ROLE_SUB) BREAKS(WIN_E_ROLE, WIN_SUB_PLACE, place((uint32_t)s, 1, 0, 0)); break;
    case 8:
        if (live && m_b[b].alive && m_b[b].format != WIN_A8) BREAKS(WIN_E_FORMAT, WIN_GLASS, mask((uint32_t)s, (uint32_t)b, 1));
        break;
    case 9:
        if (live && role == WIN_ROLE_WINDOW && m_s[s].parent)
            BREAKS(WIN_E_FORMAT, WIN_WINDOW_OWNER, owned((uint32_t)m_s[s].parent, (uint32_t)s, 0));
    }
    BREAKS(WIN_E_ID, WIN_COMMIT, commit(&A, (uint32_t)ns + 1));
}

static void new_buffer(int p) {
    int alive = 0;
    for (int i = 1; i <= nb; i++) alive += m_b[i].alive;
    if (alive > 40 || nb == IDS - 1) return;
    m_b[++nb].format = any(3) ? WIN_XRGB8888 : WIN_A8;
    m_b[nb].alive = m_pool[p];
    m_b[nb].owed = 0;
    buffer((uint32_t)nb, (uint32_t)p, (uint32_t)m_b[nb].format);
}
static void new_surface(int s) {
    int alive = 0, role = WIN_ROLE_WINDOW + (int)any(3), p = s;
    for (int i = 1; i <= ns; i++) alive += m_s[i].alive;
    if (alive > 30 || ns == IDS - 1) return;
    if (!ns) role = WIN_ROLE_WINDOW;
    if (role == WIN_ROLE_WINDOW && (any(2) || !ns || (m_s[p].alive && m_s[p].role != role))) p = 0;
    memset(&m_s[++ns], 0, sizeof m_s[0]);
    on((uint32_t)ns, (uint32_t)role, (uint32_t)p);
    if (p && !m_s[p].alive) {                           /* a window without its owner is still one */
        if (role != WIN_ROLE_WINDOW) return;
        p = 0;
    }
    m_s[ns].alive = 1;
    m_s[ns].role = role;
    m_s[ns].parent = p;
    m_s[ns].sent = role == WIN_ROLE_WINDOW;
    if (role == WIN_ROLE_SUB) sub_in(p, m_s[p].nsubs, ns);
    expect(WS_NEW, ns);
}
static void new_owner(int s, int o) {
    if (!m_s[s].alive || m_s[s].role != WIN_ROLE_WINDOW || o == s) return;
    if (m_s[o].alive && m_s[o].role != WIN_ROLE_WINDOW) return;
    for (int k = m_s[o].alive ? o : 0; k; k = m_s[k].parent)
        if (k == s) return;                             /* wrong() does that */
    owned((uint32_t)s, (uint32_t)o, 0);
    if (o && !m_s[o].alive) return;
    m_s[s].parent = o;
    expect(WS_SET, s);
}
static void new_place(int s) {
    int p = m_s[s].parent, below = (int)any(2);
    if (!m_s[s].alive || m_s[s].role != WIN_ROLE_SUB) return;
    int t = any(2) ? p : m_s[p].sub[any((uint32_t)m_s[p].nsubs)], at = 0;
    if (t == s) return;
    place((uint32_t)s, (uint32_t)t, below, 1);
    sub_out(p, s);
    if (t == p) {
        while (at < m_s[p].nsubs && m_s[m_s[p].sub[at]].under) at++;
        m_s[s].under = below;
    } else {
        while (m_s[p].sub[at] != t) at++;
        m_s[s].under = m_s[t].under;
        at += !below;
    }
    sub_in(p, at, s);
}

/* One request, and what it should do. */
static void random_request(void) {
    if (!np || (any(24) == 0 && np < IDS - 1)) {
        int alive = 0;
        for (int i = 1; i <= np; i++) alive += m_pool[i];
        if (alive > 20) return;
        m_pool[++np] = 1;
        pool(&A, (uint32_t)np, fake_shm(8192), 8192);
        return;
    }
    if (!ns) { new_surface(0); return; }
    if (!nb) { new_buffer(1); return; }
    int s = some(ns), b = some(nb);
    for (int i = 0; i < 3; i++) {                       /* mostly one that is there */
        if (!m_s[s].alive) s = some(ns);
        if (!m_b[b].alive) b = some(nb);
    }
    int live = m_s[s].alive;
    if (any(700) == 0) { wrong(s, b); return; }
    switch (any(24)) {
    case 0: case 1: new_buffer(some(np)); break;
    case 2: { int p = some(np); if (any(3)) break; gone(WIN_POOL_DESTROY, (uint32_t)p); m_pool[p] = 0; break; }
    case 3:
        if (any(2)) break;
        gone(WIN_BUFFER_DESTROY, (uint32_t)b);
        if (m_b[b].alive) m_destroy_buffer(b);
        break;
    case 4: case 5: new_surface(s); break;
    case 6:
        if (any(2)) break;
        gone(WIN_SURFACE_DESTROY, (uint32_t)s);
        if (live) m_destroy(s);
        break;
    case 7: case 8: case 9:
        if (!any(6)) b = 0;
        attach(&A, (uint32_t)s, (uint32_t)b);
        if (live && (!b || m_b[b].alive)) m_s[s].next = b, m_s[s].attached = 1;
        break;
    case 10: case 11:
        if (m_b[b].alive && m_b[b].format != WIN_A8) b = 0;
        mask((uint32_t)s, (uint32_t)b, any(4));
        if (live && (!b || m_b[b].alive)) m_s[s].next_mask = b, m_s[s].masked = 1;
        break;
    case 12: case 13:
        if (!any(3)) b = 0;
        cursor((uint32_t)s, (uint32_t)b);
        if (!live || (b && !m_b[b].alive)) break;
        m_s[s].cursor = b;
        m_b[b].owed = 1;
        expect(WS_SET, s);
        break;
    case 14: new_owner(s, any(3) ? some(ns) : 0); break;
    case 15: case 16: new_place(s); break;
    case 17: list(any(2) ? WIN_DAMAGE : WIN_OPAQUE, (uint32_t)s, any(65), 0, 0); break;
    default: {
        uint32_t q = any(m_s[s].sent + 3);
        PUT(&A, WIN_COMMIT, commit, .surface = (uint32_t)s, .configure = q);
        if (live) m_commit(s, q);
    }
    }
}

static int by_number(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
/* The same numbers, in any order. */
static int same(int *a, int na, int *b, int n) {
    if (na != n) return 0;
    qsort(a, (size_t)n, sizeof *a, by_number);
    qsort(b, (size_t)n, sizeof *b, by_number);
    return !memcmp(a, b, (size_t)n * sizeof *a);
}
static int is_buffer(const struct ws_buffer *b, int id) { return b ? b == Bu((uint32_t)id) : !id; }
static int as_the_model(void) {
    for (int i = 1; i <= ns; i++) {
        const struct ws_surface *s = S((uint32_t)i);
        if (!s != !m_s[i].alive) return 0;
        if (!s) continue;
        if (!is_buffer(s->next.buffer, m_s[i].next) || !is_buffer(s->cur.buffer, m_s[i].cur) ||
            !is_buffer(s->next.glass.mask, m_s[i].next_mask) || !is_buffer(s->cur.glass.mask, m_s[i].cur_mask) ||
            !is_buffer(s->cursor.buffer, m_s[i].cursor) || (s->parent ? (int)s->parent->id : 0) != m_s[i].parent)
            return 0;
        if (s->z != m_s[i].z || s->cur.configure != m_s[i].configure || s->configure != m_s[i].sent) return 0;
    }
    return 1;
}
static void test_random(void) {
    int died = 0, given = 0;
    start();
    for (int i = 0; i < 60000; i++) {
        m_nchange = m_nback = 0;
        m_code = 0;
        for (uint32_t r = 1 + any(5); r && !m_code; r--) {
            random_request();
            if (!m_code) given_back();
        }
        if (A.w.len) go(&A);
        changes();
        CHECK(same(changed, nchanged, m_change, m_nchange));
        CHECK(!C->over == !m_code);
        out_send(&ws, C);
        if (m_code) turn();
        const char *line = events(&A);
        CHECK(same(releases, nreleases, m_back, m_nback));
        given += m_nback;
        if (m_code) {
            CHECK_STR(last_two(line), "FATAL CLOSED");
            CHECK(fatal.code == m_code && fatal.op == m_op);
            end(&A);
            CHECK(ws.nclients == 0);
            in(&A, 100);
            C = ws.client[0];
            ns = nb = np = 0;
            died++;
            continue;
        }
        CHECK(as_the_model());
        int s = ns ? some(ns) : 0;                      /* and now and then a new size */
        if (s && m_s[s].alive && m_s[s].role == WIN_ROLE_WINDOW && any(4) == 0) session_configure(&ws, S((uint32_t)s)), m_s[s].sent++;
    }
    CHECK(died > 100 && died < 6000 && given > 3000);
    printf("random: %d connections, %d buffers given back\n", died, given);
    stop();
}

/* "random": that one alone (mutate.py: what it has to catch by itself). */
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "random")) {
        test_random();
        CHECK_DONE("test_ws_session random");
    }
    test_surfaces();
    test_reuse();
    test_pools();
    test_release();
    test_commit();
    test_configure();
    test_frames();
    test_subs();
    test_glass_cursor();
    test_settings();
    test_offers();
    test_asks();
    test_room();
    test_unheard();
    test_paint();
    test_at();
    test_no_seat();
    test_random();
    CHECK_DONE("test_ws_session");
}
