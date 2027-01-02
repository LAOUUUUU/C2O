/* user/lib/win/win_client.c on the host, against the real server over fake.c's
 * machine, and against a hand-made one for what the real one doesn't do. Our
 * own code. */
#include <stdlib.h>
#include "check.h"
#include "fake.h"
#include "pace.h"
#include "win_client.h"

static struct ws ws;
static struct win_client c;
static int32_t way[2], life;
static int turn(void) { return ws_turn(&ws); }

static void up(void) {
    fake_reset(320, 200);
    sys_channel_create(way);
    life = fake_pipe();
    CHECK(ws_open(&ws, &fake_sys, way[0], life) == WS_OK);
    ws.pace->every = 0;                /* every turn may show, so DONE comes after it */
    fake.turn = turn;
}
static void down(void) {
    ws_close(&ws);
    sys_close(way[0]);
    sys_close(way[1]);
    sys_close(life);
    CHECK(fake_left() == 0);
    fake_reset(0, 0);
}
static struct win_record ev;
static int next(uint64_t deadline) { return win_event(&c, &ev, deadline); }
#define NEXT(what) CHECK(next(~0ull) == 1 && ev.op == (what))

static void test_env(void) {
    char *no[] = { "PATH=/bin", "C2O_WINDOW=4", "C2O_WI", 0 };
    CHECK(win_env_fd(0) == -1 && win_env_fd((char *[]){ 0 }) == -1 && win_env_fd(no) == -1);
    CHECK(win_env_fd((char *[]){ "A=1", "C2O_WIN=3", 0 }) == 3 && win_env_fd((char *[]){ "C2O_WIN=255", 0 }) == 255);
    CHECK(win_env_fd((char *[]){ "C2O_WIN=256", 0 }) == -1 && win_env_fd((char *[]){ "C2O_WIN=99999999999999999999", 0 }) == -1);
    CHECK(win_env_fd((char *[]){ "C2O_WIN=", 0 }) == -1 && win_env_fd((char *[]){ "C2O_WIN=3x", 0 }) == -1 &&
          win_env_fd((char *[]){ "C2O_WIN=-3", 0 }) == -1);
}

static void test_window(void) {
    struct win_picture p, q;
    up();
    CHECK(win_connect(&c, way[1], "test.app") == 0);
    CHECK(c.welcome.version == 0 && !c.state);
    CHECK(next(0) == 0);                                /* only a look: the server had no turn */
    NEXT(WIN_WELCOME);
    CHECK(c.welcome.version == 1 && c.welcome.max_pools == WIN_MAX_POOLS && c.state && c.state->flags == 0);
    CHECK(c.server == 7 && c.server_uid == 20 && c.server_privs == C2O_PRIV_URGENT);
    NEXT(WIN_SETTINGS);
    NEXT(WIN_OUTPUT);
    uint64_t t = fake.now;
    CHECK(next(t + 5000) == 0 && fake.now == t + 5000); /* nothing until then */
    uint32_t w = win_window(&c);
    CHECK(w && c.out.len);                              /* collected, sent when there is a wait */
    NEXT(WIN_CONFIGURE);
    CHECK(ev.f.configure.surface == w && !c.out.len);
    CHECK(win_picture_new(&c, &p, 0, 4, WIN_XRGB8888) == C2O_EINVAL && win_picture_new(&c, &p, 4, 0, WIN_XRGB8888) == C2O_EINVAL &&
          win_picture_new(&c, &p, WIN_MAX_DIM + 1, 4, WIN_XRGB8888) == C2O_EINVAL &&
          win_picture_new(&c, &p, 4, WIN_MAX_DIM + 1, WIN_XRGB8888) == C2O_EINVAL);
    int before = fake_left();
    fake.no_shm = 1;
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == C2O_ENOMEM && fake_left() == before);
    fake.no_mmap = 1;
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == C2O_ENOMEM && fake_left() == before);
    CHECK(win_picture_new(&c, &p, 4, 4, 77) == WIN_E_FORMAT && !p.px && !c.out.records && fake_left() == before);
    uint32_t last = c.last_id;
    c.last_id = WIN_SERVER_ID - 1;                      /* no id left to give it */
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == WIN_E_ID && !p.px && !c.out.records && fake_left() == before);
    c.last_id = last;
    CHECK(win_picture_new(&c, &p, 32, 10, WIN_XRGB8888) == 0 && p.px && p.stride == 128 && p.bytes == 1280 && !p.px[319]);
    CHECK(win_picture_new(&c, &q, 32, 10, WIN_ARGB8888) == 0 && q.id > p.id);
    for (int i = 0; i < 320; i++) p.px[i] = 0x112233, q.px[i] = 0xff445566;
    struct win_token sync = { .token = 9 };
    CHECK(!win_show(&c, w, &p, ev.f.configure.serial) && !win_add(&c, WIN_SYNC, &sync, 0, 0, 0, 0));
    NEXT(WIN_DONE);
    CHECK(ev.f.token.token == 9 && fake.shown[100 * 320 + 160] == 0x112233 && fake.shown[0] == 0);
    CHECK(!win_show(&c, w, &q, 0) && win_send(&c) == 0);
    NEXT(WIN_BUFFER_RELEASE);
    CHECK(ev.f.id.id == p.id && fake.shown[100 * 320 + 160] == 0x445566);
    win_picture_free(&p);
    CHECK(!p.px);
    win_picture_free(&p);
    win_picture_free(&q);
    /* A mistake of ours is found here, not there. */
    CHECK(win_add(&c, WIN_COMMIT, &(struct win_commit){ .surface = 0 }, 0, 0, 0, 0) == WIN_E_ID);
    CHECK(win_add(&c, WIN_DONE, &sync, 0, 0, 0, 0) == WIN_E_FORMAT);
    /* The server ends it: why is kept, and what came before is still told. */
    CHECK(!win_add(&c, WIN_SYNC, &sync, 0, 0, 0, 0) && !win_add(&c, WIN_COMMIT, &(struct win_commit){ .surface = 99 }, 0, 0, 0, 0));
    NEXT(WIN_DONE);
    NEXT(WIN_FATAL);
    CHECK(c.fatal.code == WIN_E_ID && c.fatal.op == WIN_COMMIT && c.fatal.id == 99);
    CHECK(next(~0ull) == WIN_LOST && next(~0ull) == WIN_LOST);
    CHECK(!win_window(&c) || win_send(&c) == WIN_LOST);
    win_close(&c);
    win_close(&c);                                      /* twice does no harm */
    down();
}

static void test_no_server(void) {
    int32_t e[2];
    fake_reset(1, 1);
    /* Nobody there, not a channel, nothing to make one from. */
    sys_channel_create(e);
    sys_close(e[0]);
    CHECK(win_connect(&c, e[1], "a") == C2O_EPIPE && c.ch == -1);
    sys_close(e[1]);
    CHECK(win_connect(&c, 77, "a") == C2O_EBADF);
    fake.no_mmap = 1;
    CHECK(win_connect(&c, 77, "a") == C2O_ENOMEM);
    fake.no_channel = 1;
    CHECK(win_connect(&c, 77, "a") == C2O_EAGAIN);
    fake.no_write = 1;
    CHECK(win_connect(&c, 77, "a") == C2O_ENOMEM);
    static char longer[WIN_MAX_NAME + 2];
    memset(longer, 'a', WIN_MAX_NAME + 1);
    CHECK(win_connect(&c, 77, longer) == C2O_EINVAL);
    CHECK(fake_left() == 0);
    fake_reset(0, 0);
}

/* A queue of programs waiting to get in is waited for. */
static void test_queue(void) {
    up();
    fake.turn = 0;
    for (int i = 0; i < C2O_CHAN_QUEUE_MSGS; i++)
        CHECK(!sys_channel_write(way[1], &(struct c2o_msg){ 0 }, C2O_CHAN_MOVE));
    fake.turn = turn;
    CHECK(win_connect(&c, way[1], "late") == 0);
    NEXT(WIN_WELCOME);
    win_close(&c);
    turn();
    CHECK(ws.nclients == 0);
    down();
}

/* ---- a server of our own ---- */
static int32_t there;                                   /* its end of the program's channel */
static struct win_writer w;
static uint8_t wbuf[WIN_PACKET_BYTES];
static void meet(void) {
    int32_t e[2];
    fake_reset(1, 1);
    sys_channel_create(e);
    CHECK(win_connect(&c, e[1], "a") == 0);
    struct c2o_msg m = { .fds = (uint64_t)(uintptr_t)&there, .nfds = 1 };
    CHECK(!sys_channel_read(e[0], &m, 0) && m.nfds == 1 && m.len == 0);
    sys_close(e[0]);
    sys_close(e[1]);
    win_writer_init(&w, wbuf, sizeof wbuf, WIN_DIR_EVENT);
}
static void tell(void) {
    CHECK(!sys_channel_write(there, &(struct c2o_msg){ (uint64_t)(uintptr_t)wbuf, w.len, (uint64_t)(uintptr_t)w.fds, w.nfds, 0, 0 },
                             C2O_CHAN_MOVE));
    win_writer_reset(&w);
}
static long hear(void) {                               /* the next packet's length, or an error */
    static uint8_t buf[WIN_PACKET_BYTES];
    int32_t fds[WIN_PACKET_FDS];
    struct c2o_msg m = { (uint64_t)(uintptr_t)buf, sizeof buf, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
    long r = sys_channel_read(there, &m, 0);
    for (uint64_t i = 0; !r && i < m.nfds; i++) sys_close(fds[i]);
    return r ? r : (long)m.len;
}
static void welcome(int32_t fd) {
    CHECK(!win_put(&w, WIN_WELCOME, &(struct win_welcome){ .version = 1, .state_bytes = 256, .max_surfaces = 1, .max_buffers = 1,
                   .max_pools = 1, .max_offers = 1, .max_pool_bytes = 1 }, 0, 0, &fd, 1));
}
static void token(uint64_t t) { CHECK(!win_put(&w, WIN_DONE, &(struct win_token){ .token = t }, 0, 0, 0, 0)); }

static int taken;                                       /* packets the slow server has read */
static int slow_server(void) { taken += hear() >= 0; return 1; }

static void test_full(void) {
    struct win_token t = { .token = 1 };
    meet();
    CHECK(hear() == 40);                                /* HELLO, before anything else */
    for (int i = 0; i < C2O_CHAN_QUEUE_MSGS; i++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0) && win_send(&c) == 0);
    /* No room: it stays here; adding goes on until this packet is full too. */
    CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0) && win_send(&c) == 1 && c.out.records == 1);
    int n = 1, r;
    while (!(r = win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0))) n++;
    CHECK(r == WIN_C_FULL && n == WIN_PACKET_RECORDS);
    struct win_picture p;
    int before = fake_left();
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == WIN_C_FULL && !p.px && fake_left() == before);
    /* With room for some of what belongs together, none of it goes in: no pool
     * without its buffer, no content without its COMMIT. */
    struct win_picture shown = { .id = 6 };
    win_writer_reset(&c.out);
    for (n = 0; n < WIN_PACKET_RECORDS - 1; n++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == WIN_C_FULL && c.out.records == WIN_PACKET_RECORDS - 1 && !c.out.nfds &&
          !p.px && fake_left() == before);
    CHECK(win_show(&c, 1, &shown, 0) == WIN_C_FULL && c.out.records == WIN_PACKET_RECORDS - 1);
    CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    /* Waiting for an event waits for room too, and sends it. */
    fake.turn = slow_server;
    taken = 0;
    CHECK(next(fake.now + 100) == 0 && !c.out.len && taken >= 1);
    CHECK(win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0) == 0);
    /* No memory for a packet: again after a pause, not by asking for room. */
    fake.turn = 0;
    while (hear() >= 0) {}
    fake.no_write = 2;
    uint64_t t0 = fake.now;
    CHECK(next(t0 + 50000000) == 0 && fake.now == t0 + 50000000 && fake.no_write == 0 && !c.out.len);
    CHECK(hear() == 16);
    /* Each try has its pause before it: two of them take longer than this. */
    CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    fake.no_write = 2;
    CHECK(next(fake.now + 15000000) == 0 && fake.no_write == 0 && c.out.len);
    CHECK(next(0) == 0 && !c.out.len && hear() == 16);
    /* With less time than the pause: the deadline is what counts. */
    CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    fake.no_write = 9;
    t0 = fake.now;
    CHECK(next(t0 + 1000) == 0 && fake.now == t0 + 1000 && next(0) == 0);
    fake.no_write = 0;
    /* A full packet goes out by itself when the next request needs the room; so
     * does one without room for all that belongs together. */
    CHECK(win_send(&c) == 0);
    for (int i = 0; i < WIN_PACKET_RECORDS - 2; i++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    CHECK(!win_show(&c, 1, &shown, 0) && c.out.records == 3);
    for (int i = 0; i < WIN_PACKET_RECORDS - 5; i++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    CHECK(!win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) && c.out.records == WIN_PACKET_RECORDS);   /* it just fits */
    win_picture_free(&p);
    CHECK(win_send(&c) == 0);
    for (int i = 0; i < WIN_PACKET_FDS; i++) {
        int32_t some = fake_shm(4096);
        CHECK(!win_add(&c, WIN_POOL_CREATE, &(struct win_pool_create){ .id = 50 + (uint32_t)i, .bytes = 1 }, 0, 0, &some, 1));
    }
    CHECK(!win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) && c.out.records == 2 && c.out.nfds == 1);
    win_picture_free(&p);
    CHECK(win_send(&c) == 0);
    /* By bytes: the longest texts leave room for one record, not for three. */
    static char text[WIN_MAX_TITLE];
    memset(text, 'a', sizeof text);
    struct win_piece long_one = { text, sizeof text };
    while (c.out.cap - c.out.len > sizeof text + 100)
        CHECK(!win_add(&c, WIN_WINDOW_TITLE, &(struct win_text){ .surface = 1 }, &long_one, 1, 0, 0));
    long_one.n = (c.out.cap - c.out.len - sizeof(struct win_text) - sizeof(struct win_attach) - 7) & ~(size_t)7;
    CHECK(!win_add(&c, WIN_WINDOW_TITLE, &(struct win_text){ .surface = 1 }, &long_one, 1, 0, 0));
    CHECK(c.out.cap - c.out.len >= sizeof(struct win_attach) && !win_show(&c, 1, &shown, 0) && c.out.records == 3);
    CHECK(win_send(&c) == 0);
    for (int i = 0; i <= WIN_PACKET_RECORDS; i++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    CHECK(c.out.records == 1);
    sys_close(there);
    for (int i = 1; i < WIN_PACKET_RECORDS; i++) CHECK(!win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0));
    CHECK(win_add(&c, WIN_SYNC, &t, 0, 0, 0, 0) == WIN_LOST);
    CHECK(win_picture_new(&c, &p, 4, 4, WIN_XRGB8888) == WIN_LOST && win_show(&c, 1, &shown, 0) == WIN_LOST);
    win_close(&c);
    CHECK(fake_left() == 0);
}

/* The PONGs in all that waits at the server's end; the last one's number in pong. */
static uint64_t pong;
static int pongs(void) {
    static uint8_t buf[WIN_PACKET_BYTES];
    int32_t fds[WIN_PACKET_FDS];
    for (int n = 0;;) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)buf, sizeof buf, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        if (sys_channel_read(there, &m, 0)) return n;
        struct win_reader r;
        struct win_record q;
        win_reader_init(&r, WIN_DIR_REQUEST, buf, m.len, fds, m.nfds);
        while (win_next(&r, &q) == WIN_C_OK)
            if (q.op == WIN_PONG) n++, pong = q.f.token.token;
    }
}

static void test_strange_server(void) {
    /* What showing a picture says. */
    meet();
    hear();
    CHECK(!win_show(&c, 5, &(struct win_picture){ .id = 6 }, 7));
    struct win_reader r;
    struct win_record q;
    win_reader_init(&r, WIN_DIR_REQUEST, c.out.buf, c.out.len, 0, 0);
    CHECK(!win_next(&r, &q) && q.op == WIN_ATTACH && q.f.attach.surface == 5 && q.f.attach.buffer == 6 && q.f.attach.scale == 256);
    CHECK(!win_next(&r, &q) && q.op == WIN_DAMAGE && q.f.rects.surface == 5 && q.f.rects.all == 1);
    CHECK(!win_next(&r, &q) && q.op == WIN_COMMIT && q.f.commit.surface == 5 && q.f.commit.configure == 7);
    CHECK(win_next(&r, &q) == WIN_C_END);
    win_close(&c);
    sys_close(there);
    /* Several events in a packet, then a second packet. */
    meet();
    token(1);
    token(2);
    tell();
    token(3);
    tell();
    for (uint64_t i = 1; i <= 3; i++) CHECK(next(0) == 1 && ev.op == WIN_DONE && ev.f.token.token == i);
    CHECK(next(0) == 0);
    /* The server says something, then goes: it is heard, then it is over. What we
     * had to say isn't sent, and its descriptors close. */
    token(4);
    tell();
    int32_t fd = fake_shm(4096);
    CHECK(!win_add(&c, WIN_POOL_CREATE, &(struct win_pool_create){ .id = 1, .bytes = 1 }, 0, 0, &fd, 1));
    sys_close(there);
    CHECK(next(~0ull) == 1 && ev.f.token.token == 4 && next(~0ull) == WIN_LOST);
    win_close(&c);
    CHECK(fake_left() == 0);
    /* What we send doesn't get through any more: what was said to us is still
     * heard, then it is over, not a wait for something that can't come. */
    meet();
    token(5);
    tell();
    CHECK(!win_add(&c, WIN_SYNC, &(struct win_token){ .token = 1 }, 0, 0, 0, 0));
    fake.write_lost = 2;
    CHECK(next(~0ull) == 1 && ev.f.token.token == 5 && next(~0ull) == WIN_LOST);
    win_close(&c);
    sys_close(there);
    /* A WELCOME without a page we can read, and one too many. */
    meet();
    welcome(fake_pipe());
    tell();
    CHECK(next(0) == WIN_LOST && !c.state);
    win_close(&c);
    sys_close(there);
    CHECK(fake_left() == 0);
    meet();
    welcome((int32_t)sys_shm_create(4096, 0));
    tell();
    welcome((int32_t)sys_shm_create(4096, 0));
    int32_t pipe = fake_pipe();
    CHECK(!win_put(&w, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, &pipe, 1));
    tell();
    CHECK(next(0) == 1 && c.state && next(0) == WIN_LOST);
    win_close(&c);                                      /* the pipe nobody was given goes too */
    sys_close(there);
    CHECK(fake_left() == 0);
    /* A PING is answered, once, with its own number, as soon as the program asks for more; also
     * if there was no room at first. The program hears of it too. */
    meet();
    hear();
    for (uint64_t i = 0; i < 2; i++) {
        struct win_token ping = { .token = 77 + i };
        CHECK(!win_put(&w, WIN_PING, &ping, 0, 0, 0, 0));
        tell();
        CHECK(next(0) == 1 && ev.op == WIN_PING && ev.f.token.token == 77 + i);
        for (int k = 0; i && k < WIN_PACKET_RECORDS; k++) CHECK(!win_add(&c, WIN_SYNC, &(struct win_token){ .token = 1 }, 0, 0, 0, 0));
        if (i) fake.no_write = 1;
        CHECK(next(fake.now + 1) == 0);
        if (i) CHECK(next(0) == 0);             /* now there is room: both packets */
        CHECK(pongs() == 1 && pong == 77 + i);
    }
    win_close(&c);
    sys_close(there);
    /* Not our protocol at all. */
    meet();
    int32_t p = fake_pipe();
    CHECK(!sys_channel_write(there, &(struct c2o_msg){ (uint64_t)(uintptr_t)"hello", 5, (uint64_t)(uintptr_t)&p, 1, 0, 0 }, C2O_CHAN_MOVE));
    CHECK(next(0) == WIN_LOST);
    win_close(&c);
    sys_close(there);
    CHECK(fake_left() == 0);
    fake_reset(0, 0);
}

int main(void) {
    test_env();
    test_window();
    test_no_server();
    test_queue();
    test_full();
    test_strange_server();
    CHECK_DONE("test_win_client");
}
