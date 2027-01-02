/* What the window server's host tests share: the server over fake.c's machine
 * (up, turn, down), programs that write their packets with the real codec, the
 * events they get as one line, and what the screen shows. Included by one test
 * each. Our own code. */
#ifndef C2O_G9_WS_PROG_H
#define C2O_G9_WS_PROG_H
#include <stdlib.h>
#include "check.h"
#include "fake.h"
#include "pace.h"

#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   /* struct want: the rest is 0 */
#pragma GCC diagnostic ignored "-Wunused-function"              /* not every test needs all of this */

#define W 320
#define H 200
static struct ws ws;
static int32_t way, life;              /* the programs' end of the way in; the lifeline */
static int turn(void) { return ws_turn(&ws); }

static int only_keys;                  /* up_with: no pointer among the devices */
static void up_with(int inputs, int32_t w, int32_t h) {
    int32_t e[2];
    fake_reset(w, h);
    fake.ninputs = inputs;
    fake.no_pointer = only_keys;
    sys_channel_create(e);
    life = fake_pipe();
    CHECK(ws_open(&ws, &fake_sys, e[0], life) == WS_OK);
    ws.pace->every = 0;                /* every turn may show: test_ws_pace.c has the frames' times */
    way = e[1];
    fake.turn = turn;
    CHECK(turn());                     /* the empty desktop */
}
static void up(void) { up_with(0, W, H); }
/* Everything the server had goes back, whatever a test left behind. */
static void down(void) {
    ws_close(&ws);
    CHECK(ws.nclients == 0 && !ws.scene.top && !ws.scene.bottom);
    CHECK(fake_padding_ok(&ws.screen));
    sys_close(ws.connect);
    if (way >= 0) sys_close(way);
    sys_close(life);
    CHECK(fake_left() == 0);
    fake_reset(0, 0);
}

/* The server knows which windows are left out: choosing anew says the same. */
static int chosen(void) {
    static int out[4096];
    struct ws_damage d = ws.scene.damage;
    int n = 0, same = !ws.scene.changed;
    for (struct ws_surface *f = ws.scene.top; f && n < 4096; f = f->below) out[n++] = scene_left_out(f);
    scene_choose(&ws.scene);
    n = 0;
    for (struct ws_surface *f = ws.scene.top; f && n < 4096; f = f->below) same &= out[n++] == scene_left_out(f);
    ws.scene.damage = d;
    return same;
}

/* ---- a program ---- */
struct prog {
    int32_t ch, pid;
    struct win_writer w;
    uint8_t out[WIN_PACKET_BYTES];
    uint8_t in[WIN_PACKET_BYTES];
};
static struct prog A, B;

static void begin(struct prog *p, int32_t pid) {
    int32_t e[2];
    p->pid = pid;
    win_writer_init(&p->w, p->out, sizeof p->out, WIN_DIR_REQUEST);
    sys_channel_create(e);
    p->ch = e[0];
    fake.pid = pid;
    CHECK(!sys_channel_write(way, &(struct c2o_msg){ .fds = (uint64_t)(uintptr_t)&e[1], .nfds = 1 }, C2O_CHAN_MOVE));
}
static long send_as(struct prog *p, int32_t pid) {
    fake.pid = pid;
    long r = sys_channel_write(p->ch, &(struct c2o_msg){ (uint64_t)(uintptr_t)p->out, p->w.len,
                               (uint64_t)(uintptr_t)p->w.fds, p->w.nfds, 0, 0 }, C2O_CHAN_MOVE);
    for (uint32_t i = 0; r && i < p->w.nfds; i++) sys_close(p->w.fds[i]);
    win_writer_reset(&p->w);
    return r;
}
static void go(struct prog *p) { CHECK(!send_as(p, p->pid)); }
#define PUT(p, op, member, ...) \
    CHECK(win_put(&(p)->w, op, &(union win_fixed){ .member = { __VA_ARGS__ } }, 0, 0, 0, 0) == WIN_C_OK)

static void hello(struct prog *p) { PUT(p, WIN_HELLO, hello, .magic = WIN_MAGIC, .version_min = 1, .version_max = 1); }
static void pool(struct prog *p, uint32_t id, int32_t fd, uint64_t bytes) {
    CHECK(win_put(&p->w, WIN_POOL_CREATE, &(struct win_pool_create){ .id = id, .bytes = bytes }, 0, 0, &fd, 1) == WIN_C_OK);
}
static void window(struct prog *p, uint32_t id) { PUT(p, WIN_SURFACE_CREATE, surface_create, .id = id, .role = WIN_ROLE_WINDOW); }
static void attach(struct prog *p, uint32_t s, uint32_t b) {
    PUT(p, WIN_ATTACH, attach, .surface = s, .buffer = b, .scale = b ? WIN_FX : 0);
}
static void commit(struct prog *p, uint32_t s) { PUT(p, WIN_COMMIT, commit, .surface = s); }

/* A picture in a pool and buffer of this id; every pixel tells where it is. */
static uint32_t pixel(uint32_t id, uint32_t x, uint32_t y) { return (id * 0x31000 + y * 0x100 + x) & 0xffffff; }
static void picture(struct prog *p, uint32_t id, uint32_t w, uint32_t h) {
    uint32_t stride = w * 4 + 64;
    uint64_t bytes = (uint64_t)stride * h;
    long fd = sys_shm_create(bytes, 0), at = sys_mmap(0, bytes, 3, C2O_MAP_SHARED, fd, 0);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < stride / 4; x++)
            ((uint32_t *)(void *)((uint8_t *)at + (size_t)y * stride))[x] = 0xab000000 | (x < w ? pixel(id, x, y) : 0x777777);
    sys_munmap((uint64_t)at, bytes);
    pool(p, id, (int32_t)fd, bytes);
    PUT(p, WIN_BUFFER_CREATE, buffer_create, .id = id, .pool = id, .w = w, .h_px = h, .stride = stride, .format = WIN_XRGB8888);
}

/* The events waiting for p, as one line: "WELCOME SETTINGS OUTPUT". What the
 * last FATAL, DONE, RELEASE and CONFIGURE said is kept. */
static struct win_fatal fatal;
static struct win_configure conf;
static struct win_output output;
static struct win_welcome welcome;
static struct win_settings settings;
static uint64_t done;
static uint32_t released, dones;
static int releases[4096], nreleases;  /* all of them */
static const char *events(struct prog *p) {
    static char line[8192];
    size_t n = 0;
    int32_t fds[WIN_PACKET_FDS];
    line[0] = 0;
    fatal = (struct win_fatal){ .code = 0 };
    dones = 0;
    nreleases = 0;
    for (;;) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)p->in, sizeof p->in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        long r = sys_channel_read(p->ch, &m, 0);
        if (r) {
            if (r == C2O_EPIPE) n += (size_t)snprintf(line + n, sizeof line - n, "%sCLOSED", n ? " " : "");
            return line;
        }
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, p->in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        while (win_next(&rd, &rec) == WIN_C_OK) {
            const char *name = rec.msg->name + 4;      /* without WIN_ */
            if (rec.op == WIN_FATAL) fatal = rec.f.fatal;
            if (rec.op == WIN_CONFIGURE) conf = rec.f.configure;
            if (rec.op == WIN_OUTPUT) output = rec.f.output;
            if (rec.op == WIN_WELCOME) welcome = rec.f.welcome;
            if (rec.op == WIN_SETTINGS) settings = rec.f.settings;
            if (rec.op == WIN_BUFFER_RELEASE) {
                released = rec.f.id.id;
                if (nreleases < 4096) releases[nreleases++] = (int)released;
            }
            if (rec.op == WIN_DONE) {
                done = rec.f.token.token;
                if (dones++) continue;         /* one word for many */
            }
            if (n < 4000) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s", n ? " " : "", name);
        }
        for (uint64_t i = 0; i < m.nfds; i++) {
            void *at = (void *)sys_mmap(0, sizeof(struct win_state), C2O_PROT_READ, C2O_MAP_SHARED, fds[i], 0);
            CHECK((long)at > 0 && ((struct win_state *)at)->seq == 0);
            CHECK(sys_mmap(0, 64, C2O_PROT_WRITE, C2O_MAP_SHARED, fds[i], 0) == C2O_EBADF);   /* only to read */
            sys_munmap((uint64_t)(uintptr_t)at, sizeof(struct win_state));
            sys_close(fds[i]);
        }
    }
}
static void in(struct prog *p, int32_t pid) {           /* connected, its first events read */
    begin(p, pid);
    hello(p);
    go(p);
    CHECK(turn());
    CHECK_STR(events(p), "WELCOME SETTINGS OUTPUT");
}
static void end(struct prog *p) { sys_close(p->ch); }

/* What went wrong with p; it is told so last of all. */
static const char *last_two(const char *line) {
    size_t n = strlen(line);
    return n < 12 ? line : line + n - 12;
}
#define FAILS(p, want, about) do { go(p); CHECK(turn()); CHECK_STR(last_two(events(p)), "FATAL CLOSED"); \
    CHECK(fatal.code == (want) && fatal.op == (about)); end(p); CHECK(ws.nclients == 0); } while (0)

/* ---- the screen ---- */
struct want { uint32_t id; int32_t x, y, w, h; uint32_t sx, sy, bw, bh; };   /* bw, bh: so many of its pixels fill w, h */
static uint32_t of_picture(int32_t at, uint32_t from, int32_t to) {
    return from ? (uint32_t)((2 * (int64_t)at + 1) * from / (2 * (int64_t)to)) : (uint32_t)at;
}
/* The screen shows exactly these pictures, the later ones on top, else black. */
static int shows(const struct want *v, int n) {
    for (int32_t y = 0; y < fake.h; y++)
        for (int32_t x = 0; x < fake.w; x++) {
            uint32_t c = 0;
            for (int i = 0; i < n; i++)
                if (x >= v[i].x && x < v[i].x + v[i].w && y >= v[i].y && y < v[i].y + v[i].h)
                    c = pixel(v[i].id, of_picture(x - v[i].x, v[i].bw, v[i].w) + v[i].sx,
                              of_picture(y - v[i].y, v[i].bh, v[i].h) + v[i].sy);
            if (fake.shown[(size_t)y * (size_t)fake.w + (size_t)x] != c) {
                fprintf(stderr, "at %d,%d: %06x, want %06x\n", x, y, fake.shown[(size_t)y * (size_t)fake.w + (size_t)x], c);
                return 0;
            }
        }
    return 1;
}
#define SHOWS(...) CHECK(shows((const struct want[]){ __VA_ARGS__ }, sizeof((const struct want[]){ __VA_ARGS__ }) / sizeof(struct want)))
#define BLACK() CHECK(shows(0, 0))
#endif
