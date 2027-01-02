/* /bin/winbad (G9.2): programs that misbehave towards the window server, and one
 * that doesn't. Only in the test image (mk/winserver.mk). Started by desk:
 *
 *   desk -i "winbad good" "winbad bad"
 *
 *   winbad good       a window with two pictures in turn until there is a line on
 *                     its input. Each has to be on the screen within 10 s, as
 *                     FRAME_SHOWN says. Then winhello's, and the frame must be the
 *                     golden one
 *   winbad bad [N..]  every attack below, or those named, one after the other.
 *                     Each checks what became of it and says so
 *   winbad snatch     wants the pointer and the keyboard for itself: a window over the
 *                     whole screen that hides the pointer and captures it at each
 *                     press, asks as fast as it can and never answers. Nothing but
 *                     the way out by keyboard ends it
 *   winbad victim|holder|hoarder FD...   what the attacks start themselves
 *
 * Our own code. */
#include "c2o.h"
#include "win_client.h"
#include "winhello_core.h"

#define NAME "winbad"
#define T(ok, what, v) do { if (!(ok)) fail(NAME, what, (long)(v)); } while (0)
#define WAY 3                                  /* desk's way in */
#define MS 1000000ull

static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }
static uint64_t in_ms(uint64_t n) { return now() + n * MS; }
static uint32_t seed = 1234567;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
static void say(const char *what, long n, const char *unit) {
    print("c2o: user: winbad: ");
    print(what);
    print(" ok, ");
    print_num(n);
    print(unit);
    print("\n");
    print_flush();
}

/* ---- a connection ---- */
/* Events until one of this kind: 1, or 0: the connection ended before. */
static long keys;                              /* that this program was told of */
static int wait_for(struct win_client *c, uint16_t op, struct win_record *ev) {
    long r;
    uint64_t until = in_ms(20000);
    while ((r = win_event(c, ev, until)) == 1) {
        keys += ev->op == WIN_KEY && ev->f.key.state == WIN_KEY_DOWN;
        if (ev->op == op) return 1;
    }
    T(r, "no answer in 20 s", op);
    return 0;
}
static int joined(struct win_client *c) {
    struct win_record ev;
    long r = win_connect(c, WAY, "c2o.winbad");
    T(!r, "connect", r);
    if (wait_for(c, WIN_OUTPUT, &ev)) return 1;
    win_close(c);
    return 0;
}
static void join(struct win_client *c) { T(joined(c), "not let in", c->fatal.code); }
/* It must end; why (0: it wasn't told). */
static uint32_t lost(struct win_client *c, const char *what) {
    struct win_record ev;
    win_send(c);
    T(!wait_for(c, 0, &ev), what, 0);
    uint32_t code = c->fatal.code;
    win_close(c);
    return code;
}
#define ADD(c, op, member, ...) win_add(c, op, &(union win_fixed){ .member = { __VA_ARGS__ } }, 0, 0, 0, 0)

/* ---- the good one ---- */
static struct win_client c;
static struct win_picture pic[2];

/* Shows this picture: how long until it was on the screen. */
static uint64_t shown(uint32_t window, int which, uint64_t token) {
    struct win_record ev;
    struct win_frame f = { .surface = window, .want = WIN_WANT_SHOWN, .token = token };
    uint64_t t0 = now();
    long r = win_add(&c, WIN_FRAME, &f, 0, 0, 0, 0);
    if (!r) r = win_show(&c, window, &pic[which], 0);
    T(!r, "commit", r);
    T(wait_for(&c, WIN_FRAME_SHOWN, &ev), "FRAME_SHOWN", c.fatal.code);
    T(ev.f.frame_event.token == token && ev.f.frame_event.flags == WIN_SHOWN_HANDED, "it wasn't shown", ev.f.frame_event.flags);
    uint64_t took = now() - t0;
    T(took < 10000 * MS, "too slow (ms)", took / MS);
    return took;
}

static int good(void) {
    struct win_record ev;
    join(&c);
    uint32_t window = win_window(&c);
    T(wait_for(&c, WIN_CONFIGURE, &ev), "CONFIGURE", c.fatal.code);
    /* The pointer may be on it, and isn't in the golden frame. */
    T(!ADD(&c, WIN_CURSOR, cursor, .surface = window, .shape = WIN_CUR_NONE), "no pointer", 0);
    for (int i = 0; i < 2; i++) T(!win_picture_new(&c, &pic[i], WINHELLO_W, WINHELLO_H, WIN_XRGB8888), "a picture", i);
    winhello_draw(pic[0].px, pic[0].w, pic[0].h);
    for (uint32_t i = 0; i < WINHELLO_W * WINHELLO_H; i++) pic[1].px[i] = pic[0].px[i] ^ 0xffffff;
    uint64_t start = now(), slowest = 0, all = 0;
    uint64_t n = 0;
    struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, 0, 0, 0, 0 };
    do {
        n++;
        uint64_t took = shown(window, n % 2, n);
        all += took;
        if (took > slowest) slowest = took;
    } while (sys_wait_many(&w, 1, 0, 0) <= 0);
    print("c2o: user: winbad: good: ");
    print_num((long)n);
    print(" pictures in ");
    print_num((long)((now() - start) / MS));
    print(" ms, each on the screen after ");
    print_num((long)(all / n / 1000));
    print(" us, the slowest after ");
    print_num((long)(slowest / 1000));
    print(" us\n");
    if (keys) print("c2o: user: winbad: good: keys heard: "), print_num(keys), print("\n");
    char line[16];
    T(sys_read(0, line, sizeof line) > 0, "the line", 0);
    /* The attackers' connections were closed before that line came, but their windows
     * may still be on the screen: the server sees the end of a connection at the
     * latest a turn after it, so the second of these frames is without them. */
    shown(window, 1, n + 1);
    shown(window, 0, n + 2);
    print("c2o: display: frame done g9-first\n");
    print_flush();
    T(sys_read(0, line, sizeof line) > 0, "no answer on stdin", 0);
    for (int i = 0; i < 2; i++) win_picture_free(&pic[i]);
    win_close(&c);
    print("c2o: user: winbad: good: done\n");
    return 0;
}

/* ---- packets that break the rules ---- */
static struct win_client b[4];

static void garbage(void) {
    long told = 0;
    for (int i = 0; i < 200; i++) {
        join(&b[0]);
        uint8_t *p = b[0].out.buf;
        uint32_t n = 1 + any(3000);
        for (uint32_t k = 0; k < n; k++) p[k] = (uint8_t)any(256);
        if (any(2) && n > 16) {                             /* a head that could be one */
            struct win_head h = { (uint16_t)(1 + any(0x88)), (uint16_t)(any(16) * 8), any(64) * 8 };
            memcpy(p, &h, sizeof h);
        }
        b[0].out.len = n;
        b[0].out.records = 1;
        told += lost(&b[0], "garbage was taken") != 0;
    }
    T(told > 100, "told why", told);
    say("garbage", told, " times told why");
}

/* Sizes that would wrap, or reach past what there is. */
static void huge(void) {
    static const struct { uint64_t bytes, offset; uint32_t w, h, stride, code; } v[] = {
        { ~0ull, 0, 1, 1, 4, WIN_E_LIMIT },                 { 1ull << 40, 0, 1, 1, 4, WIN_E_LIMIT },
        { (256ull << 20) + 1, 0, 1, 1, 4, WIN_E_LIMIT },    { 4097, 0, 1, 1, 4, WIN_E_FORMAT },
        { 256ull << 20, 0, 1, 1, 4, WIN_E_FORMAT },         { 4096, 4096, 1, 1, 4, WIN_E_FORMAT },
        { 4096, ~63ull, 16, 1, 64, WIN_E_FORMAT },          { 4096, 0, 16, 65, 64, WIN_E_FORMAT },
        { 4096, 0, 16384, 16384, 0xfffffffc, WIN_E_FORMAT }, { 4096, 64, 1024, 1, 4096, WIN_E_FORMAT },
    };
    long n = sizeof v / sizeof v[0];
    for (long i = 0; i < n; i++) {
        join(&b[0]);
        int32_t fd = (int32_t)sys_shm_create(4096, 0);
        struct win_pool_create q = { .id = 1, .bytes = v[i].bytes };
        T(fd > 0 && !win_add(&b[0], WIN_POOL_CREATE, &q, 0, 0, &fd, 1), "POOL_CREATE", i);
        T(!ADD(&b[0], WIN_BUFFER_CREATE, buffer_create, .id = 1, .pool = 1, .offset = v[i].offset, .w = v[i].w, .h_px = v[i].h,
               .stride = v[i].stride, .format = WIN_XRGB8888), "BUFFER_CREATE", i);
        uint32_t code = lost(&b[0], "a wrong size was taken");
        T(code == v[i].code, "the reason", i * 100 + code);
    }
    say("huge", n, " wrong sizes");
}

/* ---- too much ---- */
/* Four connections send as fast as they can; two of them never read. */
static void flood(void) {
    long sent = 0, again = 0;
    for (int i = 0; i < 4; i++) join(&b[i]);
    for (uint64_t until = in_ms(1500); now() < until;) {
        for (int i = 0; i < 4; i++) {
            while (!ADD(&b[i], WIN_SYNC, token, .token = 1)) sent++;   /* until its channel is full */
            int r = win_send(&b[i]);
            if (i < 2 && r != WIN_LOST) {
                struct win_record ev;
                while ((r = win_event(&b[i], &ev, 0)) == 1) {}
            }
            if (r == WIN_LOST) {
                win_close(&b[i]);
                again += joined(&b[i]);
            }
        }
    }
    for (int i = 0; i < 4; i++) win_close(&b[i]);
    T(sent > 10000 && again > 0, "the flood", again);
    say("flood", sent, " requests");
}

/* Never reads: it may go on for a while, but not for ever. */
static void hang(void) {
    join(&b[0]);
    long n = 0;
    int r;
    uint64_t until = in_ms(60000);
    do {
        ADD(&b[0], WIN_SYNC, token, .token = 1);
        while ((r = win_send(&b[0])) == 1) {
            sys_sleep_ms(1);
            T(now() < until, "its packets aren't taken any more", n);
        }
        n++;
        if (n % 64 == 0) sys_sleep_ms(1);
        T(now() < until, "it may stay without reading", n);
    } while (!r);
    T(r == WIN_LOST && n > C2O_CHAN_QUEUE_MSGS, "how it ended", n);
    win_close(&b[0]);
    say("hang", n, " requests");
}

/* Its window's pixels change all the time while they are read. */
static void pixels(void) {
    struct win_picture p;
    struct win_record ev;
    join(&b[0]);
    uint32_t w = win_window(&b[0]);
    T(!win_picture_new(&b[0], &p, 64, 64, WIN_ARGB8888), "a picture", 0);
    long n = 0;
    for (uint64_t until = in_ms(300); now() < until; n++) {
        T(!win_show(&b[0], w, &p, 0) && !ADD(&b[0], WIN_SYNC, token, .token = 1) && !win_send(&b[0]), "commit", n);
        for (int k = 0; k < 64 * 64; k++) ((volatile uint32_t *)p.px)[k] = any(0xffffffff);
        T(wait_for(&b[0], WIN_DONE, &ev), "DONE", b[0].fatal.code);
    }
    win_picture_free(&p);
    win_close(&b[0]);
    say("pixels", n, " pictures");
}

/* ---- descriptors ---- */
/* The kind of thing behind it: every one is wrong as a pool. */
static int32_t wrong_fd(int kind, int32_t *other) {
    int32_t e[2];
    *other = -1;
    switch (kind) {
    case 0:
    case 1:
        T(!sys_pipe(e), "a pipe", 0);
        *other = e[!kind];
        return e[kind];
    case 2:
        T(!sys_channel_create(e), "a channel", 0);
        *other = e[0];
        return e[1];
    case 3: return (int32_t)sys_open(P("/bin/winbad"), C2O_O_READ);
    case 4: return (int32_t)sys_open(P("/bin"), C2O_O_READ);
    case 5: return (int32_t)sys_timer_create(0);
    default:
        T(sys_dup2(WAY, 60) == 60, "a copy of the way in", 0);
        return 60;
    }
}
/* One end of a channel for the server, without a packet of ours in it. */
static void knock(int32_t fd) {
    struct c2o_msg m = { 0, 0, (uint64_t)&fd, 1, 0, 0 };
    long r;
    while ((r = sys_channel_write(WAY, &m, C2O_CHAN_MOVE)) == C2O_EAGAIN || r == C2O_ENOMEM) sys_sleep_ms(1);
    T(!r, "send it to the way in", r);
}
static int closed(int32_t ch) {
    struct c2o_wait w = { C2O_WAIT_FD, 0, (uint64_t)ch, 0, 0, 0 };
    return sys_wait_many(&w, 1, in_ms(20000), 0) == 1 && (w.got & C2O_WAIT_HUP);
}
static void fds(void) {
    int32_t other, e[2];
    long n = 0;
    for (int round = 0; round < 10; round++) {
        for (int k = 0; k < 7; k++, n++) {
            join(&b[0]);
            int32_t fd = wrong_fd(k, &other);
            T(fd > 0, "something to send", fd);
            struct win_pool_create q = { .id = 1, .bytes = 4096 };
            T(!win_add(&b[0], WIN_POOL_CREATE, &q, 0, 0, &fd, 1), "POOL_CREATE", k);
            uint32_t code = lost(&b[0], "a pool that is none was taken");
            T(code == WIN_E_FORMAT, "the reason", k * 100 + code);
            if (other >= 0) sys_close(other);
            /* The same as a connection. (The way in can't travel through itself.) */
            fd = k < 6 ? wrong_fd(k, &other) : -1;
            if (fd >= 0) knock(fd);
            if (other >= 0) sys_close(other);
        }
        /* Many at once, all closed by the server. */
        join(&b[0]);
        for (int i = 0; i < 200; i++, n++) {
            int32_t p[2];
            T(!sys_pipe(p), "a pipe", i);
            struct win_offer_io q = { .id = WIN_SERVER_ID, .transfer = 1 };
            int r;
            while ((r = win_add(&b[0], WIN_OFFER_READ, &q, 0, 0, &p[1], 1)) == WIN_C_FULL) sys_sleep_ms(1);
            T(!r, "OFFER_READ", r);
            sys_close(p[0]);
        }
        struct win_record ev;
        ADD(&b[0], WIN_SYNC, token, .token = 1);
        T(wait_for(&b[0], WIN_DONE, &ev), "DONE", b[0].fatal.code);
        win_close(&b[0]);
    }
    /* What it got it closes: a pipe's other end sees it. */
    int32_t p[2];
    join(&b[0]);
    T(!sys_pipe(p), "a pipe", 0);
    struct win_offer_io q = { .id = WIN_SERVER_ID, .transfer = 1 };
    T(!win_add(&b[0], WIN_OFFER_READ, &q, 0, 0, &p[1], 1) && !win_send(&b[0]), "OFFER_READ", 0);
    T(closed(p[0]), "a descriptor stayed open", 0);
    sys_close(p[0]);
    win_close(&b[0]);
    /* Channels nobody speaks on, many more than there are places. */
    for (int i = 0; i < 100; i++, n++) {
        T(!sys_channel_create(e), "a channel", i);
        knock(e[1]);
        T(closed(e[0]), "a silent connection stays", i);
        sys_close(e[0]);
    }
    /* Both ends of one: the server would talk to itself. */
    T(!sys_channel_create(e), "a channel", 0);
    knock(e[0]);
    knock(e[1]);
    say("fds", n, " things that are something else");
}

/* ---- processes that end ---- */
static long run(const char *args, size_t len, const int32_t *map, unsigned nmap) {
    static const char path[] = "/bin/winbad";
    struct c2o_spawnx_fds q = { .x = { .path = (uint64_t)path, .path_len = sizeof path - 1, .args = (uint64_t)args, .args_len = len,
                                       .flags = C2O_SPAWNX_FDMAP }, .map = (uint64_t)map, .map_len = nmap };
    long pid = sys_spawnx(&q.x);
    T(pid > 0, "start another", pid);
    return pid;
}
static void ended(long pid) {
    int st;
    T(sys_wait(pid, &st, 0) == pid, "wait for it", pid);
}
#define RUN(args, ...) run(args, sizeof args, (const int32_t[]){ __VA_ARGS__ }, sizeof((const int32_t[]){ __VA_ARGS__ }) / 4)

/* Commits as fast as it can until it is killed. */
static int victim(void) {
    struct win_picture p;
    join(&c);
    uint32_t w = win_window(&c);
    T(!win_picture_new(&c, &p, 80, 60, WIN_XRGB8888), "a picture", 0);
    T(sys_write(4, "x", 1) == 1, "say so", 0);
    struct win_record ev;
    for (;;) {
        T(!win_show(&c, w, &p, 0) && !ADD(&c, WIN_SYNC, token, .token = 1), "commit", 0);
        T(wait_for(&c, WIN_DONE, &ev), "DONE", c.fatal.code);
    }
}
static void killed(void) {
    for (int i = 0; i < 20; i++) {
        int32_t p[2];
        char x;
        T(!sys_pipe(p), "a pipe", 0);
        long pid = RUN("winbad\0victim", -1, 1, 2, WAY, p[1]);
        sys_close(p[1]);
        T(sys_read(p[0], &x, 1) == 1, "it didn't start", i);
        sys_close(p[0]);
        if (any(4)) sys_sleep_ms((long)any(8));
        T(!sys_kill(pid, C2O_SIGKILL), "kill it", pid);
        ended(pid);
    }
    say("kill", 20, " programs");
}

/* Holds four connections, hands them to another process, and ends. That one keeps
 * their ends open: to the kernel the channels are still in use. */
static int holder(void) {
    if (sys_fstat(5, &(struct c2o_stat){ 0 })) {            /* the first of the two */
        for (int i = 0; i < 4; i++) join(&b[i]);
        RUN("winbad\0holder", -1, 1, 2, -1, 4, b[0].ch, b[1].ch, b[2].ch, b[3].ch);
        return 0;
    }
    char x;
    while (sys_read(4, &x, 1) > 0) {}                       /* until the attack is over */
    return 0;
}
static void forkhold(void) {
    int32_t p[2];
    T(!sys_pipe(p), "a pipe", 0);
    /* 48 in all: more than there are places, so the dead ones have to go. (Where
     * starting them takes a second, the server's look at each once a second is
     * enough for that. That they go when room is needed is checked by
     * tests/host/g9/test_ws_bad.c, test_places.) */
    for (int i = 0; i < 12; i++) ended(RUN("winbad\0holder", -1, 1, 2, WAY, p[0]));
    join(&b[0]);
    win_close(&b[0]);
    sys_close(p[1]);
    sys_close(p[0]);
    say("forkhold", 48, " connections of 12 programs that are gone");
}

/* ---- the kernel's room for messages ---- */
/* One process may have a quarter of it. */
static int hoarder(void) {
    static uint8_t much[C2O_CHAN_BYTES];
    int32_t e[2];
    long r = 0;
    for (int i = 0; i < 100 && r != C2O_ENOMEM; i++) {
        if (sys_channel_create(e)) break;
        struct c2o_msg m = { (uint64_t)much, sizeof much, 0, 0, 0, 0 };
        while (!(r = sys_channel_write(e[0], &m, 0))) {}
    }
    char x = r == C2O_ENOMEM;
    T(sys_write(4, &x, 1) == 1, "say so", 0);
    while (sys_read(5, &x, 1) > 0) {}
    return 0;
}
/* Four together take all of it. The server can't be spared that, but it must
 * come through and go on when there is room again. */
static void hoard(void) {
    int32_t up[2], down[2];
    long pid[5];
    char x;
    int full = 0;
    T(!sys_pipe(up) && !sys_pipe(down), "pipes", 0);
    for (int i = 0; i < 5; i++) {
        pid[i] = RUN("winbad\0hoarder", -1, 1, 2, -1, up[1], down[0]);
        T(sys_read(up[0], &x, 1) == 1, "a hoarder", i);
        full += x;
    }
    T(full == 5, "it isn't all taken", full);
    sys_sleep_ms(300);
    for (int i = 0; i < 2; i++) sys_close(down[i]), sys_close(up[i]);
    for (int i = 0; i < 5; i++) ended(pid[i]);
    join(&b[0]);
    win_close(&b[0]);
    say("hoard", full, " programs with all of the kernel's messages");
}

/* ---- the pointer and the keyboard ---- */
/* Wants what is another program's. While the user has the pointer on that one's window and types
 * into it (the harness does, once this says so), it asks for the pointer without having had a press, with any
 * number, and for pictures of the pointer that would cover the screen, for 6 s. Its own window is as large as
 * the screen, but below. It must hear of nothing, and its state page must not move: neither for a key, nor for
 * a Shift, nor for the pointer. */
static void grab(void) {
    struct win_picture p;
    struct win_record ev;
    long n = 0;
    join(&b[0]);
    uint32_t w = win_window(&b[0]);
    T(!ADD(&b[0], WIN_WINDOW_ORDER, window_order, .surface = w, .below = 1), "WINDOW_ORDER", 0);
    T(!ADD(&b[0], WIN_WINDOW_PLACE, window_place, .surface = w, .what = WIN_PLACE_POS), "WINDOW_PLACE", 0);
    T(!win_picture_new(&b[0], &p, 1280, 800, WIN_ARGB8888), "a picture", 0);
    T(!win_show(&b[0], w, &p, 0) && !ADD(&b[0], WIN_CURSOR, cursor, .surface = w, .shape = WIN_CUR_NONE), "a window", 0);
    T(!ADD(&b[0], WIN_SYNC, token, .token = 1) && wait_for(&b[0], WIN_DONE, &ev), "DONE", b[0].fatal.code);
    print("winbad: grab: ready\n");
    print_flush();
    for (uint64_t until = in_ms(6000); now() < until; n++) {
        T(!ADD(&b[0], WIN_CURSOR_IMAGE, cursor_image, .surface = w, .buffer = n % 2 ? p.id : 0, .scale = n % 2 ? 256 : 0,
               .hot_x = n % 2 ? (int32_t)any(1u << 23) : 0), "CURSOR_IMAGE", n);
        T(!ADD(&b[0], WIN_POINTER_CAPTURE, serial_req, .id = w, .serial = n % 3 ? (uint32_t)n + 1 : 1 + any(1000000), .on = 1), "CAPTURE", n);
        if (n % 100) continue;
        ADD(&b[0], WIN_SYNC, token, .token = 1);
        do {
            T(win_event(&b[0], &ev, in_ms(20000)) == 1, "an event", b[0].fatal.code);
            T(ev.op < WIN_FOCUS, "it was told of input", ev.op);
        } while (ev.op != WIN_DONE);
        T(!b[0].state->seq, "the state page moved", b[0].state->seq);
    }
    win_picture_free(&p);
    win_close(&b[0]);
    say("grab", n, " times asked for the pointer");
}

static int snatch(void) {
    struct win_picture p;
    struct win_record ev;
    struct c2o_sigaction ignore = { .handler = C2O_SIG_IGN };
    sys_sigaction(C2O_SIGINT, &ignore, 0);
    sys_sigaction(C2O_SIGTERM, &ignore, 0);
    join(&c);
    uint32_t w = win_window(&c);
    T(!win_picture_new(&c, &p, 1280, 800, WIN_XRGB8888) && !win_show(&c, w, &p, 0), "a window", 0);
    T(!ADD(&c, WIN_CURSOR, cursor, .surface = w, .shape = WIN_CUR_NONE) && !win_send(&c), "no pointer", 0);
    print("winbad: snatch: ready\n");
    print_flush();
    for (int told = 0;;) {
        for (int i = 0; i < 500; i++) ADD(&c, WIN_SYNC, token, .token = 1);
        while (win_event(&c, &ev, 0) == 1) {
            c.pong = 0;                         /* no answer */
            if (ev.op != WIN_BUTTON) continue;
            ADD(&c, WIN_POINTER_CAPTURE, serial_req, .id = w, .serial = ev.f.button.serial, .on = 1);
            if (!told++) print("winbad: snatch: has the pointer\n"), print_flush();
        }
    }
}

static const struct { const char *name; void (*fn)(void); } attack[] = {
    { "garbage", garbage }, { "huge", huge }, { "flood", flood }, { "hang", hang }, { "pixels", pixels },
    { "grab", grab }, { "fds", fds }, { "kill", killed }, { "forkhold", forkhold }, { "hoard", hoard },
};

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "good")) return good();
    if (!strcmp(mode, "snatch")) return snatch();
    if (!strcmp(mode, "victim")) return victim();
    if (!strcmp(mode, "holder")) return holder();
    if (!strcmp(mode, "hoarder")) return hoarder();
    if (strcmp(mode, "bad")) {
        print("winbad good, winbad bad [ATTACK...], winbad snatch (from desk)\n");
        return 2;
    }
    int n = 0;
    for (size_t i = 0; i < sizeof attack / sizeof attack[0]; i++) {
        int named = argc == 2;
        for (int k = 2; k < argc; k++) named |= !strcmp(argv[k], attack[i].name);
        if (!named) continue;
        attack[i].fn();
        n++;
    }
    print("c2o: user: winbad: bad: done, ");
    print_num(n);
    print(" attacks\n");
    return 0;
}
