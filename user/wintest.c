/* /bin/wintest (G9): what the window server's boot cases run
 * (tests/boot/cases.d/g9.sh). Our own code.
 *
 * Started by desk, with a window as winhello's:
 *   wintest first     shows it, prints the display harness's marker "c2o:
 *                     display: frame done g9-first", waits for a line, ends
 *   wintest nopriv    who we are, and what that keeps us from; shows it, ends
 *   wintest hold      shows it, prints its own and the server's pid, stays
 *                     until the server is gone
 *   wintest stay      the same, but nothing makes it end: not Ctrl-C, nor a
 *                     server that is gone
 *   wintest three     three connections with a window each, over each other:
 *                     raised, moved, changed, gone (wintest_core.c), with the
 *                     harness's marker after each
 *   wintest pace [N]  120 frames, a part of 300x200 in one of three windows; N
 *                     threads that never rest beside it. Each FRAME has to be
 *                     answered once and in order
 *   wintest input|mouse|type
 *                     two windows, and what each is told of the pointer and the
 *                     keyboard, step by step (tests/boot/g9/input.script)
 *   wintest try       those two windows and what they are told, until the desktop ends
 *   wintest full      the same with a window as large as the screen, all of it new
 *                     each time (for the times the server prints)
 * From the shell, as the system:
 *   wintest ends      desk with a holding program, ended in every way there is:
 *                     the program, the server or desk killed, desk asked to end,
 *                     that also with a program and a server that don't listen.
 *                     Each time the screen must be free again, the console must have
 *                     its keyboard, and nobody may be left */
#include "c2o.h"
#include "win_client.h"
#include "winhello_core.h"
#include "wintest_core.h"

#define NAME "wintest"
#define T(ok, what, v) do { if (!(ok)) fail(NAME, what, (long)(v)); } while (0)

static struct win_client c;
static struct win_picture p;

/* Events until one of this kind. */
static struct win_record wait_for(uint16_t op) {
    struct win_record ev;
    long r;
    while ((r = win_event(&c, &ev, ~0ull)) == 1)
        if (ev.op == op) return ev;
    fail(NAME, "the connection ended", c.fatal.code ? (long)c.fatal.code : r);
}

static void show_window(char **envp) {
    long r = win_connect(&c, win_env_fd(envp), "c2o.wintest");
    T(!r, "connect", r);
    wait_for(WIN_WELCOME);
    T(c.welcome.version == 1 && c.state && !c.state->seq, "WELCOME and the state page", c.welcome.version);
    struct win_record o = wait_for(WIN_OUTPUT);
    T(o.f.output.px_w == 1280 && o.f.output.px_h == 800, "the screen's size", o.f.output.px_w);
    uint32_t window = win_window(&c);
    struct win_record f = wait_for(WIN_CONFIGURE);
    T(f.f.configure.surface == window, "CONFIGURE", f.f.configure.surface);
    T(!(r = win_picture_new(&c, &p, WINHELLO_W, WINHELLO_H, WIN_XRGB8888)), "a picture", r);
    winhello_draw(p.px, p.w, p.h);
    T(!(r = wintest_ask(&c, window, 42)) && !(r = win_show(&c, window, &p, f.f.configure.serial)), "commit", r);
    T(!wintest_shown(&c, 42), "FRAME_SHOWN", c.fatal.code);
}

static int done(void) {
    win_picture_free(&p);
    win_close(&c);
    print("c2o: user: wintest: done\n");
    return 0;
}

/* The harness looks at the screen, then says so. */
static void frame_done(const char *tag) {
    print("c2o: display: frame done ");
    print(tag);
    print("\n");
    print_flush();
    char buf[16];
    T(sys_read(0, buf, sizeof buf) > 0, "no answer on stdin", 0);
}

static int first(char **envp) {
    show_window(envp);
    frame_done("g9-first");
    return done();
}

static int three(char **envp) {
    int r = wintest_three(win_env_fd(envp), frame_done);
    T(!r, "the step that went wrong", r);
    print("c2o: user: wintest: done\n");
    return 0;
}

/* The harness does this step of its script with QEMU's keyboard and pointer, then
 * answers over the serial line with an empty line. That has to be all the console has: what is typed on
 * the desktop is none of its business. */
static void step(const char *name) {
    char buf[64];
    print("c2o: input: ready ");
    print(name);
    print("\n");
    print_flush();
    long n = sys_read(0, buf, sizeof buf);
    T(n > 0, "no answer on stdin", n);
    T(n == 1, "the console got what was typed on the desktop", n);
}
/* The desktop is gone: what is typed is the console's again. */
static void typed_here(void) {
    char buf[64];
    print("c2o: input: ready shell\n");
    print_flush();
    long n = sys_read(0, buf, sizeof buf);
    T(n == 5 && !memcmp(buf, "exit\n", 5), "the console's keyboard afterwards", n);
    T(sys_read(0, buf, sizeof buf) == 1, "the harness's answer", 0);
}
static void say(const char *line) {
    print(line);
    print("\n");
    print_flush();
}
static int input(char **envp, const char *which) {
    static const struct wintest_io io = { step, say, frame_done };
    int r = wintest_input(win_env_fd(envp), which, &io);
    T(!r, "the step that went wrong", r);
    print("c2o: user: wintest: done\n");
    return 0;
}

/* ---- the pace ---- */
#define FRAMES 120
static volatile int rest;
static int busy(void *arg) {
    (void)arg;
    while (!rest) {}
    return 0;
}

/* A window with two pictures, drawn in turn. */
struct moving { uint32_t window; struct win_picture p[2]; };
static void moving_new(struct moving *m, uint32_t w, uint32_t h, int32_t x, int32_t y) {
    struct win_window_place at = { .what = WIN_PLACE_POS, .r = { x * WIN_FX, y * WIN_FX, 0, 0 } };
    m->window = at.surface = win_window(&c);
    long r = m->window ? 0 : 1;
    for (int i = 0; !r && i < 2; i++) r = win_picture_new(&c, &m->p[i], w, h, WIN_XRGB8888);
    T(!r && !(r = win_add(&c, WIN_WINDOW_PLACE, &at, 0, 0, 0, 0)), "a window", r);
}
/* Frame n of it: w x h pixels from 20, 20 on are new (0: all). */
static void moving_draw(struct moving *m, uint32_t n, uint32_t w, uint32_t h) {
    struct win_picture *q = &m->p[n % 2];
    uint32_t x0 = w ? 20 : 0, y0 = x0;
    if (!w) w = q->w, h = q->h;
    for (uint32_t y = y0; y < y0 + h; y++) {
        uint32_t *row = q->px + (uint64_t)y * (q->stride / 4), colour = (y + n * 4) % 64 < 32 ? 0x00599c : 0x1c2026;
        for (uint32_t x = x0; x < x0 + w; x++) row[x] = colour;
    }
    struct win_attach a = { .surface = m->window, .buffer = q->id, .scale = WIN_FX };
    struct win_rects d = { .surface = m->window, .count = 1 };
    struct win_rect part = { (int32_t)x0 * WIN_FX, (int32_t)y0 * WIN_FX, (int32_t)w * WIN_FX, (int32_t)h * WIN_FX };
    struct win_frame f = { .surface = m->window, .want = WIN_WANT_DRAW | WIN_WANT_SHOWN, .token = n };
    struct win_commit k = { .surface = m->window };
    struct win_piece one = { &part, sizeof part };
    T(!win_add(&c, WIN_ATTACH, &a, 0, 0, 0, 0) && !win_add(&c, WIN_DAMAGE, &d, &one, 1, 0, 0) &&
      !win_add(&c, WIN_FRAME, &f, 0, 0, 0, 0) && !win_add(&c, WIN_COMMIT, &k, 0, 0, 0, 0), "a frame", n);
}
static uint64_t told(uint16_t op, uint32_t n, uint32_t flags) {
    struct win_record ev;
    do T(win_event(&c, &ev, ~0ull) == 1, "the connection ended", c.fatal.code);
    while (ev.op != WIN_FRAME_SHOWN && ev.op != WIN_FRAME_DRAW);
    T(ev.op == op && ev.f.frame_event.token == n && ev.f.frame_event.flags == flags, "another answer than frame", n);
    return ev.f.frame_event.time;
}

static int pace(char **envp, const char *threads, int full) {
    static struct moving m[3];
    static uint8_t stack[8][4096] __attribute__((aligned(16)));
    long tid[8], r = win_connect(&c, win_env_fd(envp), "c2o.wintest");
    T(!r, "connect", r);
    struct win_record o = wait_for(WIN_OUTPUT);
    int nbusy = threads[0] >= '1' && threads[0] <= '8' ? threads[0] - '0' : 0;
    for (int i = 0; i < nbusy; i++)
        T((tid[i] = thread_start(busy, 0, stack[i], sizeof stack[i], 0, 0, 0)) > 0, "a thread", tid[i]);
    int last = full ? 0 : 2;
    if (full) moving_new(&m[0], o.f.output.px_w, o.f.output.px_h, 0, 0);
    else for (int i = 0; i < 3; i++) moving_new(&m[i], 640, 400, 100 + 150 * i, 80 + 100 * i);
    for (int i = 0; i <= last; i++) {
        moving_draw(&m[i], 1000, 0, 0);
        told(WIN_FRAME_SHOWN, 1000, WIN_SHOWN_HANDED);
        told(WIN_FRAME_DRAW, 1000, 0);
    }
    uint64_t from = 0, was = 0, longest = 0;
    for (uint32_t n = 1; n <= FRAMES; n++) {
        moving_draw(&m[0], n, full ? 0 : 300, 200);
        uint64_t t = told(WIN_FRAME_SHOWN, n, WIN_SHOWN_HANDED);
        T(t > was && t <= (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC) + 1000000000 / 60, "the time of frame", n);
        told(WIN_FRAME_DRAW, n, 0);
        if (n == 1) from = t;
        else if (t - was > longest) longest = t - was;
        was = t;
    }
    /* Three for one time: only the last is shown, and one FRAME_DRAW is enough. */
    for (uint32_t n = 1; n <= 3; n++) moving_draw(&m[0], FRAMES + n, 0, 0);
    for (uint32_t n = 1; n <= 3; n++) {
        told(WIN_FRAME_SHOWN, FRAMES + n, n == 3 ? WIN_SHOWN_HANDED : WIN_SHOWN_DISCARDED);
    }
    told(WIN_FRAME_DRAW, FRAMES + 3, 0);
    rest = 1;
    for (int i = 0; i < nbusy; i++) sys_thread_join(tid[i], 0, 0);
    win_close(&c);
    print("c2o: user: wintest: 120 frames, each told once and in order ok: ");
    print_num((long)((was - from) / (FRAMES - 1) / 1000));
    print(" us each, at most ");
    print_num((long)(longest / 1000));
    print("\n");
    return 0;
}

static int nopriv(char **envp) {
    struct c2o_cred me;
    T(!sys_getcred(&me) && me.uid == 1000 && me.gid == 1000 && !me.privs && !me.ngroups, "who I am", me.uid);
    long r = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    T(r == C2O_EPRIV, "the screen", r);
    r = sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE);
    T(r == C2O_EPRIV, "an input device", r);
    T((r = sys_thread_class(0, C2O_CLASS_URGENT)) == C2O_EPRIV, "an urgent thread", r);
    /* What the user types: we have no input, and what we write to can't be read,
     * not by another name either. (0 bytes: one that can be read says 0.) */
    char key;
    for (long fd = 0; fd < 3; fd++) T((r = sys_read((int)fd, &key, 0)) == C2O_EBADF, "read what is typed", fd);
    T(sys_dup2(1, 9) == 9 && (r = sys_read(9, &key, 0)) == C2O_EBADF, "read a copy of the output", r);
    sys_close(9);
    T((r = sys_open(P("/dev/console"), C2O_O_READ)) == C2O_EPRIV, "open the console to read", r);
    T((r = sys_open(P("/dev/console"), C2O_O_READ | C2O_O_WRITE)) == C2O_EPRIV, "open the console", r);
    int32_t me_in_front = (int32_t)sys_getpid();
    T((r = sys_devctl(1, C2O_DEVCTL_TTY_FOREGROUND, &me_in_front, sizeof me_in_front)) == C2O_EBADF, "take the front", r);
    int32_t nobody = 0;
    T((r = sys_devctl(1, C2O_DEVCTL_TTY_FOREGROUND, &nobody, sizeof nobody)) == C2O_EBADF, "clear the front", r);
    /* Nothing else came with us: 1 to 3 are all there is. */
    struct c2o_stat st;
    for (long fd = 4; fd < C2O_FD_MAX; fd++) T(sys_fstat(fd, &st) == C2O_EBADF, "another descriptor", fd);
    T(!sys_fstat(3, &st) && st.type == C2O_T_CHANNEL, "the way to the server", st.type);
    show_window(envp);
    T(c.server > 0 && c.server_uid == 20 && c.server_privs == C2O_PRIV_URGENT, "who the server is", c.server_uid);
    T((r = sys_kill(c.server, C2O_SIGKILL)) == C2O_EPRIV, "end the server", r);
    /* The way in carries requests only: nobody's to read here. */
    uint8_t b[8];
    struct c2o_msg m = { (uint64_t)b, sizeof b, 0, 0, 0, 0 };
    T((r = sys_channel_read(3, &m, 0)) == C2O_EAGAIN, "read the way in", r);
    print("c2o: user: wintest: no privileges ok\n");
    return done();
}

static int hold(char **envp, int stay) {
    struct c2o_sigaction ignore = { .handler = C2O_SIG_IGN };
    if (stay) sys_sigaction(C2O_SIGINT, &ignore, 0);
    show_window(envp);
    print("holding ");
    print_num(sys_getpid());
    print(" ");
    print_num(c.server);
    print("\n");
    print_flush();
    struct win_record ev;
    while (win_event(&c, &ev, ~0ull) == 1) {}
    while (stay) sys_sleep_ms(1000);
    return 0;
}

/* ---- every way to end ---- */
static uint64_t ms(long n) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC) + (uint64_t)n * 1000000; }

static long number(const char **s) {
    long v = 0;
    while (**s == ' ') ++*s;
    for (; **s >= '0' && **s <= '9'; ++*s) v = v * 10 + (**s - '0');
    return v;
}

#define LOG 10             /* what desk and the server print can be read here; */
#define LOG_IN 11          /* and with `stay`, written here */
/* desk with one holding program (stay: one that stays): its pid; and the other
 * two's. */
static long start_desk(long *holder, long *server, int stay) {
    static const char holds[] = "desk\0wintest hold", stays[] = "desk\0wintest stay", path[] = "/bin/desk";
    _Static_assert(sizeof holds == sizeof stays, "one length for both");
    int32_t line[2];
    T(!sys_pipe(line), "a pipe", 0);
    int32_t map[] = { -1, line[1], 2 };
    struct c2o_spawnx_fds q = {
        .x = { .path = (uint64_t)path, .path_len = sizeof path - 1, .args = (uint64_t)(stay ? stays : holds),
               .args_len = sizeof holds, .flags = C2O_SPAWNX_FDMAP }, .map = (uint64_t)map, .map_len = 3 };
    long pid = sys_spawnx(&q.x);
    T(pid > 0, "start desk", pid);
    if (stay) T(sys_dup2(line[1], LOG_IN) == LOG_IN, "keep the pipe's other end", 0);
    sys_close(line[1]);
    char buf[128];
    size_t n = 0;
    const char *s = 0;
    while (!s) {
        long r = sys_read(line[0], buf + n, sizeof buf - 1 - n);
        T(r > 0, "desk said nothing of a holding program", r);
        n += (size_t)r;
        buf[n] = 0;
        if (buf[n - 1] == '\n' && !memcmp(buf, "holding ", 8)) s = buf + 8;
    }
    *holder = number(&s);
    *server = number(&s);
    T(*holder > 0 && *server > 0, "the pids", *server);
    long busy = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    T(busy == C2O_EBUSY, "the screen while the server has it", busy);
    /* What desk still prints goes nowhere; without a reader it would get a SIGPIPE. */
    T(sys_dup2(line[0], LOG) == LOG, "keep the pipe", 0);
    sys_close(line[0]);
    return pid;
}

static void gone(long pid, const char *what) {
    uint64_t until = ms(5000);
    while (sys_kill(pid, 0) != C2O_ESRCH) {
        T((uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC) < until, what, pid);
        sys_sleep_ms(5);
    }
}

static void screen_free(void) {
    long s = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    T(s >= 0, "the screen afterwards", s);
    sys_close(s);
}

/* desk asked to end when nobody else does: the program ignores everything, and
 * the server is stuck in its last line, as its log is full. desk kills both. */
static void nobody_listens(void) {
    static char much[4096];
    long holder, server, desk = start_desk(&holder, &server, 1);
    for (int i = 0; i < C2O_PIPE_SIZE / (int)sizeof much; i++) T(sys_write(LOG_IN, much, sizeof much) == sizeof much, "fill the log", i);
    T(!sys_kill(holder, C2O_SIGINT) && !sys_kill(server, C2O_SIGINT), "Ctrl-C for both", 0);
    T(!sys_kill(desk, C2O_SIGTERM), "ask desk", 0);
    gone(holder, "the program that stays is still there");
    gone(server, "the stuck server is still there");
    sys_close(LOG_IN);                          /* now what desk has to say fits */
    while (sys_read(LOG, much, sizeof much) > 0) {}
    int st = 0;
    T(sys_wait(desk, &st, 0) == desk && st == 1, "how desk ended", st);
    screen_free();
    typed_here();
    sys_close(LOG);
    print("c2o: user: wintest: desk asked to end, nobody listens: all gone ok\n");
}

static int ends(void) {
    static const char *const way[] = { "the program killed", "the server killed", "desk killed", "desk asked to end" };
    for (int i = 0; i < 12; i++) {
        long holder, server, desk = start_desk(&holder, &server, 0);
        int k = i % 4, st = 0, sig = k == 3 ? C2O_SIGTERM : C2O_SIGKILL;
        if (i < 4) step("exit");
        T(!sys_kill(k == 0 ? holder : k == 1 ? server : desk, sig), way[k], 0);
        T(sys_wait(desk, &st, 0) == desk, "wait for desk", desk);
        T(st == (k == 2 ? C2O_STATUS_SIGNAL(C2O_SIGKILL) : k == 3 ? 0 : 1), "how desk ended", st);
        gone(server, "the server is still there");
        gone(holder, "the program is still there");
        screen_free();
        sys_close(LOG);
        if (i < 4) {
            typed_here();
            print("c2o: user: wintest: ");
            print(way[k]);
            print(": all gone ok\n");
        }
    }
    nobody_listens();
    return 0;
}

int main(int argc, char **argv, char **envp) {
    const char *mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "first")) return first(envp);
    if (!strcmp(mode, "three")) return three(envp);
    if (!strcmp(mode, "input") || !strcmp(mode, "mouse") || !strcmp(mode, "type") || !strcmp(mode, "try")) return input(envp, mode);
    if (!strcmp(mode, "pace")) return pace(envp, argc > 2 ? argv[2] : "", 0);
    if (!strcmp(mode, "full")) return pace(envp, "", 1);
    if (!strcmp(mode, "nopriv")) return nopriv(envp);
    if (!strcmp(mode, "hold")) return hold(envp, 0);
    if (!strcmp(mode, "stay")) return hold(envp, 1);
    if (!strcmp(mode, "ends")) return ends();
    print("wintest first|three|input|mouse|type|try|pace|full|nopriv|hold|stay (from desk), wintest ends\n");
    return 2;
}
