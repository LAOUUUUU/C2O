/* /bin/paint (G5): the first program that draws on the screen itself. It
 * opens /dev/display0 and a pointer (and a keyboard) in /dev/input, maps
 * the display buffer the kernel gives it, draws with c2o-gfx
 * (user/paint_core.c) and flushes what changed. The left button paints on
 * the page; a click on a swatch in the toolbar picks the colour. Esc on the
 * keyboard quits; the text console comes back when it ends.
 *
 *   paint           draw until Esc
 *   paint -t N      the boot cases' script: N steps, each "c2o: input: ready
 *                   K", the events (printed), a flush, "c2o: display: frame
 *                   done paintK-WxH"; every marker waits for a line on stdin
 *   paint -crash    show the first frame, then fault (the console must return)
 *   paint -panic    show the first frame, then the deliberate panic
 *                   (only booted with c2o.g5=panic)
 * Our own code. */
#include "c2o.h"
#include "paint_core.h"

#define NAME "paint"

/* ---- memory for c2o-gfx: size classes over one anonymous mapping ---- */
#define ARENA (8u << 20)
static uint8_t *arena;
static size_t arena_used;
static void *free_list[32];

static int size_class(size_t n) {
    int c = 4;                                  /* 16 bytes and up */
    while (((size_t)1 << c) < n + 16) c++;
    return c;
}

static void *al_alloc(size_t n, void *u) {
    (void)u;
    int c = size_class(n);
    if (c >= 32) return 0;
    uint8_t *b = free_list[c];
    if (b) {
        free_list[c] = *(void **)(b + 8);
    } else {
        size_t sz = (size_t)1 << c;
        if (arena_used + sz > ARENA) return 0;
        b = arena + arena_used;
        arena_used += sz;
    }
    *(uint64_t *)b = (uint64_t)c;
    return b + 16;
}

static void al_free(void *p, void *u) {
    (void)u;
    if (!p) return;
    uint8_t *b = (uint8_t *)p - 16;
    int c = (int)*(uint64_t *)b;
    *(void **)(b + 8) = free_list[c];
    free_list[c] = b;
}

static const gfx_allocator AL = { al_alloc, al_free, 0 };

static void *map_anon(uint64_t bytes) {
    long a = sys_mmap(0, bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
    return a < 0 ? 0 : (void *)a;
}

/* ---- devices ---- */
struct pdev {
    long fd;
    uint32_t kinds;
    const char *kind;
};

static const char *kind_name(uint32_t k) {
    return k & C2O_INPUT_KEYBOARD ? "keyboard" : k & C2O_INPUT_TABLET ? "tablet" : k & C2O_INPUT_MOUSE ? "mouse"
                                                                                                    : "other";
}

/* The first pointer and the first keyboard in /dev/input; the others are
 * closed again (opening one claims it while it is open). */
static void find_inputs(struct pdev *ptr, struct pdev *kbd) {
    ptr->fd = kbd->fd = -1;
    long dir = sys_open(P("/dev/input"), C2O_O_READ);
    if (dir < 0) return;
    struct c2o_dirent e;
    while (sys_readdir(dir, &e) == 1) {
        char path[32] = "/dev/input/";
        size_t n = strlen(path);
        for (uint32_t i = 0; i < e.name_len && n < sizeof path - 1; i++) path[n++] = e.name[i];
        path[n] = 0;
        long fd = sys_open(path, n, C2O_O_READ | C2O_O_WRITE);
        if (fd < 0) continue;
        struct c2o_input_info info;
        if (sys_devctl(fd, C2O_DEVCTL_INPUT_INFO, &info, sizeof info) != 0) {
            sys_close(fd);
            continue;
        }
        if (ptr->fd < 0 && (info.kinds & (C2O_INPUT_TABLET | C2O_INPUT_MOUSE)) && !(info.kinds & C2O_INPUT_KEYBOARD)) {
            *ptr = (struct pdev){ fd, info.kinds, kind_name(info.kinds) };
        } else if (kbd->fd < 0 && (info.kinds & C2O_INPUT_KEYBOARD)) {
            *kbd = (struct pdev){ fd, info.kinds, kind_name(info.kinds) };
        } else {
            sys_close(fd);
        }
    }
    sys_close(dir);
}

static void print_event(const struct pdev *d, const struct c2o_input_event *e) {
    static const char *const types[] = { "sync", "key", "rel", "abs" };
    print("c2o: input: ev ");
    print(d->kind);
    if (e->type == C2O_INPUT_SYNC) {
        print(e->flags & C2O_INPUT_F_DROPPED ? " sync dropped\n" : " sync\n");
        return;
    }
    print(" ");
    print(e->type < 4 ? types[e->type] : "?");
    print(" ");
    print_num(e->code);
    print(" ");
    print_num(e->value);
    print("\n");
}

static void wait_answer(void) {
    print_flush();
    char buf[16];
    if (sys_read(0, buf, sizeof buf) < 1) fail(NAME, "no answer on stdin", 0);
}

/* ---- the display ---- */
static long disp = -1;
static struct c2o_display_map map;
static uint32_t *out;

static void map_buffer(void) {
    long r = sys_devctl(disp, C2O_DEVCTL_DISPLAY_MAP, &map, sizeof map);
    if (r < 0) fail(NAME, "MAP", r);
    long a = sys_mmap(0, map.bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, map.fd, 0);
    if (a < 0) fail(NAME, "mmap of the display buffer", a);
    sys_close(map.fd);                          /* the mapping keeps it */
    out = (uint32_t *)a;
}

/* Show what changed: 0, or C2O_ESTALE when the mode changed. */
static long flush(struct paint *p) {
    struct { struct c2o_display_flush h; struct c2o_rect r; } fl = { { map.generation, 1 }, { 0, 0, 0, 0 } };
    if (!paint_take_damage(p, &fl.r)) return 0;
    return sys_devctl(disp, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl);
}

static void frame_done(int step) {
    print("c2o: display: frame done paint");
    print_num(step);
    print("-");
    print_num(map.width);
    print("x");
    print_num(map.height);
    print("\n");
    wait_answer();
}

static uint32_t *canvas;
static uint64_t canvas_bytes, out_bytes;

static int start(struct paint *p) {
    /* After a resize: the old buffer and canvas go back first. */
    if (out) sys_munmap((uint64_t)(uintptr_t)out, out_bytes);
    if (canvas) sys_munmap((uint64_t)(uintptr_t)canvas, canvas_bytes);
    map_buffer();
    out_bytes = map.bytes;
    canvas_bytes = (uint64_t)map.width * map.height * 4;
    canvas = map_anon(canvas_bytes);
    if (!canvas) fail(NAME, "no memory for the canvas", 0);
    if (paint_init(p, map.width, map.height, canvas, out, map.stride, &AL)) fail(NAME, "paint_init", 0);
    return 0;
}

/* Every event queued on d now (non-blocking), into paint; 1 if Esc came. */
static int drain(struct paint *p, const struct pdev *d, int echo) {
    struct c2o_input_event ev[32];
    int esc = 0, stale = 0;
    for (;;) {
        long n = sys_read(d->fd, ev, sizeof ev);
        if (n < 0) fail(NAME, "read of an input device", n);
        if (n == 0) return stale ? -1 : esc;
        for (long i = 0; i < n / (long)sizeof ev[0]; i++) {
            if (echo) print_event(d, &ev[i]);
            if (d->kinds & C2O_INPUT_KEYBOARD) {
                if (ev[i].type == C2O_INPUT_KEY && ev[i].code == 1 && ev[i].value == 1) esc = 1;
                continue;
            }
            paint_event(p, &ev[i], d->kinds);
            if (ev[i].type == C2O_INPUT_SYNC) {
                long r = flush(p);
                if (r < 0 && r != C2O_ESTALE) fail(NAME, "FLUSH", r);
                if (r == C2O_ESTALE) stale = 1;   /* keep reading; the caller starts over */
            }
        }
    }
}

int main(int argc, char **argv) {
    int steps = -1, crash = 0, panic = 0;
    if (argc >= 2 && !strcmp(argv[1], "-t")) steps = (int)(argc >= 3 ? arg_num(argc - 1, argv + 1) : 1);
    if (argc >= 2 && !strcmp(argv[1], "-crash")) crash = 1;
    if (argc >= 2 && !strcmp(argv[1], "-panic")) panic = 1;
    arena = map_anon(ARENA);
    if (!arena) fail(NAME, "no memory for drawing", 0);
    disp = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    if (disp < 0) {
        print(disp == C2O_EBUSY ? "paint: the screen is in use\n" : "paint: no /dev/display0\n");
        return 1;
    }
    struct pdev ptr, kbd;
    find_inputs(&ptr, &kbd);
    if (ptr.fd < 0) {
        print("paint: no pointer in /dev/input\n");
        return 1;
    }
    uint32_t nb = C2O_INPUT_NONBLOCK;
    if (sys_devctl(ptr.fd, C2O_DEVCTL_INPUT_SET_FLAGS, &nb, sizeof nb) != 0 ||
        (kbd.fd >= 0 && sys_devctl(kbd.fd, C2O_DEVCTL_INPUT_SET_FLAGS, &nb, sizeof nb) != 0))
        fail(NAME, "SET_FLAGS", 0);
    struct paint p;
    start(&p);
    long r = flush(&p);
    if (r) fail(NAME, "first FLUSH", r);

    if (crash || panic) {
        print(crash ? "c2o: user: paint: first frame shown, now faulting\n"
                    : "c2o: user: paint: first frame shown, now the deliberate panic\n");
        print_flush();
        if (panic) {
            sys_devctl(disp, C2O_DEVCTL_DISPLAY_TEST_PANIC, 0, 0);
            fail(NAME, "TEST_PANIC returned", 0);
        }
        *(volatile uint32_t *)8 = 1;            /* a fault: the kernel ends us */
    }

    if (steps >= 0) {                           /* the boot cases' script */
        print("c2o: user: paint: ");
        print(ptr.kind);
        print(" pointer, ");
        print_num(map.width);
        print("x");
        print_num(map.height);
        print(" buffer\n");
        frame_done(0);
        for (int k = 1; k <= steps; k++) {
            print("c2o: input: ready ");
            print_num(k);
            print("\n");
            wait_answer();
            if (drain(&p, &ptr, 1) < 0) fail(NAME, "the mode changed during the script", 0);
            frame_done(k);
        }
        print("c2o: user: paint: done, ");
        print_num(p.events);
        print(" events, ");
        print_num(p.strokes);
        print(" strokes\n");
        return 0;
    }

    print("c2o: user: paint: drawing on ");
    print_num(map.width);
    print("x");
    print_num(map.height);
    print(" with the ");
    print(ptr.kind);
    print(kbd.fd >= 0 ? "; Esc ends\n" : "\n");
    print_flush();
    int restart = 0;
    for (;;) {                                  /* draw until Esc */
        if (kbd.fd >= 0 && drain(&p, &kbd, 0) == 1) break;
        if (drain(&p, &ptr, 0) < 0) restart = 1;
        if (restart) {                          /* the host resized the screen: start over */
            restart = 0;
            paint_free(&p);
            start(&p);
            if (flush(&p)) fail(NAME, "FLUSH after a resize", 0);
            print("c2o: user: paint: the screen is now ");
            print_num(map.width);
            print("x");
            print_num(map.height);
            print("\n");
            print_flush();
        }
        struct c2o_display_wait w;
        r = sys_devctl(disp, C2O_DEVCTL_DISPLAY_WAIT, &w, sizeof w);
        if (r) fail(NAME, "WAIT", r);
        if (w.generation != map.generation) restart = 1;
    }
    print("c2o: user: paint: Esc, ending\n");
    return 0;
}
