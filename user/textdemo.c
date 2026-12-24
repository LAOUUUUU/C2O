/* /bin/textdemo (G7): real text on the screen. It maps the fonts, opens
 * /dev/display0 and a keyboard in /dev/input, lays a page out with c2o-text,
 * draws it with c2o-gfx (user/textdemo_core.c) and waits. Esc quits; the
 * text console comes back when it ends.
 *
 *   textdemo [UI-FONT MONO-FONT]      show the page until Esc
 *   textdemo -t [UI-FONT MONO-FONT]   the boot case: draw, say how long it
 *                                     took, "c2o: display: frame done
 *                                     textdemo-WxH", wait for a line, end
 *   textdemo -w [UI-FONT MONO-FONT]   for the boot case of a resize before
 *                                     the first flush: after mapping the
 *                                     screen, "c2o: user: textdemo: mapped",
 *                                     wait for a line and for the screen's
 *                                     size to change, then go on as usual
 *
 * The default fonts are Inter and JetBrains Mono in /share/fonts, which the
 * build puts there only with FONT_DIR=<folder>. Our own code. */
#include "c2o.h"
#include "textdemo_core.h"

#define NAME "textdemo"
#define UI_FONT "/share/fonts/InterVariable.ttf"
#define MONO_FONT "/share/fonts/JetBrainsMono[wght].ttf"

/* ---- memory for c2o-text and c2o-gfx: size classes over one mapping, which
 * the kernel fills page by page as it is touched ---- */
#define ARENA (64u << 20)
static uint8_t *arena;
static size_t arena_used;
static void *free_list[32];

static int size_class(size_t n) {
    int c = 4;                                  /* 16 bytes and up */
    while (c < 32 && ((size_t)1 << c) < n + 16) c++;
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
        if (sz > ARENA - arena_used) return 0;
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

static uint64_t pages(void) {
    struct c2o_vmstats st;
    return sys_vm_stats(0, &st) ? 0 : st.private_pages;
}

/* A private, read-only mapping of the file, or NULL after saying why. */
static const void *map_font(const char *path, size_t *len) {
    struct c2o_stat st;
    long fd = sys_open(path, strlen(path), C2O_O_READ);
    if (fd >= 0 && !sys_fstat(fd, &st) && st.size) {
        long a = sys_mmap(0, st.size, C2O_PROT_READ, 0, fd, 0);
        sys_close(fd);
        if (a < 0) fail(NAME, "mmap of a font", a);
        *len = st.size;
        return (const void *)a;
    }
    print("textdemo: missing ");
    print(path);
    print("\n");
    return 0;
}

/* ---- devices ---- */

/* The first keyboard in /dev/input, or -1. */
static long find_keyboard(void) {
    long dir = sys_open(P("/dev/input"), C2O_O_READ), found = -1;
    if (dir < 0) return -1;
    struct c2o_dirent e;
    while (found < 0 && sys_readdir(dir, &e) == 1) {
        char path[32] = "/dev/input/";
        size_t n = strlen(path);
        for (uint32_t i = 0; i < e.name_len && n < sizeof path - 1; i++) path[n++] = e.name[i];
        path[n] = 0;
        long fd = sys_open(path, n, C2O_O_READ | C2O_O_WRITE);
        if (fd < 0) continue;
        struct c2o_input_info info;
        if (!sys_devctl(fd, C2O_DEVCTL_INPUT_INFO, &info, sizeof info) && (info.kinds & C2O_INPUT_KEYBOARD)) found = fd;
        else sys_close(fd);
    }
    sys_close(dir);
    return found;
}

/* 1 if Esc is among the keys waiting. */
static int esc_pressed(long kbd) {
    struct c2o_input_event ev[32];
    int esc = 0;
    for (;;) {
        long n = sys_read(kbd, ev, sizeof ev);
        if (n < 0) fail(NAME, "read of the keyboard", n);
        if (!n) return esc;
        for (long i = 0; i < n / (long)sizeof ev[0]; i++)
            if (ev[i].type == C2O_INPUT_KEY && ev[i].code == 1 && ev[i].value == 1) esc = 1;
    }
}

static long disp = -1;
static struct c2o_display_map map;
static uint8_t *screen;
static gfx_canvas canvas;

static void map_screen(void) {
    if (screen) {
        gfx_canvas_free(&canvas);
        sys_munmap((uint64_t)(uintptr_t)screen, map.bytes);
    }
    long r = sys_devctl(disp, C2O_DEVCTL_DISPLAY_MAP, &map, sizeof map);
    if (r < 0) fail(NAME, "MAP", r);
    long a = sys_mmap(0, map.bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, map.fd, 0);
    if (a < 0) fail(NAME, "mmap of the display buffer", a);
    sys_close(map.fd);                          /* the mapping keeps it */
    screen = (uint8_t *)a;
    gfx_image img = { screen, (int32_t)map.width, (int32_t)map.height, (int32_t)map.stride, GFX_XRGB8888 };
    if (gfx_canvas_init(&canvas, &img, &AL)) fail(NAME, "no memory for the canvas", 0);
}

/* 0, or C2O_ESTALE when the mode changed. */
static long flush(void) {
    struct { struct c2o_display_flush h; struct c2o_rect r; } fl =
        { { map.generation, 1 }, { 0, 0, map.width, map.height } };
    return sys_devctl(disp, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl);
}

static void say_size(void) {
    print("c2o: user: textdemo: the screen is now ");
    print_num(map.width);
    print("x");
    print_num(map.height);
    print("\n");
    print_flush();
}

static struct textdemo demo;
static txt_cache cache;

static long microseconds(void) { return sys_clock_ns(C2O_CLOCK_MONOTONIC) / 1000; }

static void number(const char *before, uint64_t v) {
    print(before);
    print_num((long)v);
}

/* Lays out and draws for the screen's size; with report, says what it cost. */
static void show(int report) {
    uint64_t p0 = pages();
    long t0 = microseconds();
    int e = textdemo_layout(&demo, map.width, map.height, &AL);
    if (e) fail(NAME, "layout", e);
    long t1 = microseconds();
    e = textdemo_paint(&demo, &canvas, &cache);
    if (e) fail(NAME, "drawing", e);
    long t2 = microseconds();
    if (!report) return;
    e = textdemo_paint(&demo, &canvas, &cache); /* again, with the glyphs cached */
    if (e) fail(NAME, "drawing again", e);
    long t3 = microseconds();
    uint32_t lines = 0, glyphs = 0;
    for (uint32_t i = 0; i < demo.nblocks; i++) lines += demo.block[i].l.nlines, glyphs += demo.block[i].l.nglyphs;
    number("c2o: user: textdemo: ", demo.nblocks);
    number(" paragraphs, ", lines);
    number(" lines, ", glyphs);
    print(" glyphs\n");
    number("c2o: user: textdemo: layout ", (uint64_t)(t1 - t0));
    number(" us, first draw ", (uint64_t)(t2 - t1));
    number(" us, again ", (uint64_t)(t3 - t2));
    print(" us\n");
    number("c2o: user: textdemo: glyph cache ", cache.bytes);
    number(" bytes, ", cache.count);
    number(" masks, ", pages() - p0);
    number(" more pages in memory (", pages());
    print(" in all)\n");
}

int main(int argc, char **argv) {
    int test = argc >= 2 && !strcmp(argv[1], "-t");
    int early = argc >= 2 && !strcmp(argv[1], "-w");
    int first = test || early ? 2 : 1;
    const char *ui_path = argc >= first + 2 ? argv[first] : UI_FONT;
    const char *mono_path = argc >= first + 2 ? argv[first + 1] : MONO_FONT;
    size_t ui_len = 0, mono_len = 0;
    const void *ui = map_font(ui_path, &ui_len), *mono = map_font(mono_path, &mono_len);
    if (!ui || !mono) {
        print("textdemo: the fonts are not in this system: build it with FONT_DIR=<folder> (see user/README.md)\n");
        return 1;
    }
    long a = sys_mmap(0, ARENA, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
    if (a < 0) fail(NAME, "no memory", a);
    arena = (uint8_t *)a;
    int e = textdemo_open(&demo, ui, ui_len, mono, mono_len);
    if (e) fail(NAME, "a font can't be read", e);
    if (txt_cache_init(&cache, &AL, 1u << 20)) fail(NAME, "no memory for the glyph cache", 0);
    disp = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    if (disp < 0) {
        print(disp == C2O_EBUSY ? "textdemo: the screen is in use\n" : "textdemo: no /dev/display0\n");
        return 1;
    }
    long kbd = find_keyboard();
    uint32_t nb = C2O_INPUT_NONBLOCK;
    if (kbd >= 0 && sys_devctl(kbd, C2O_DEVCTL_INPUT_SET_FLAGS, &nb, sizeof nb)) fail(NAME, "SET_FLAGS", 0);
    if (!test && kbd < 0) {
        print("textdemo: no keyboard in /dev/input\n");
        return 1;
    }
    map_screen();
    if (early) {                                /* hold until a resize */
        print("c2o: user: textdemo: mapped\n");
        print_flush();
        char buf[16];
        if (sys_read(0, buf, sizeof buf) < 1) fail(NAME, "no answer on stdin", 0);
        struct c2o_display_wait w;
        do {
            long r = sys_devctl(disp, C2O_DEVCTL_DISPLAY_WAIT, &w, sizeof w);
            if (r) fail(NAME, "WAIT", r);
        } while (w.generation == map.generation);
    }
    show(test);
    long r = flush();
    while (r == C2O_ESTALE) {                   /* the screen changed before we showed it */
        map_screen();
        show(0);
        r = flush();
        if (!r) say_size();
    }
    if (r) fail(NAME, "FLUSH", r);
    if (test) {
        number("c2o: display: frame done textdemo-", map.width);
        number("x", map.height);
        print("\n");
        print_flush();
        char buf[16];
        if (sys_read(0, buf, sizeof buf) < 1) fail(NAME, "no answer on stdin", 0);
        print("c2o: user: textdemo: done\n");
        return 0;
    }
    number("c2o: user: textdemo: on ", map.width);
    number("x", map.height);
    print("; Esc ends\n");
    print_flush();
    for (;;) {                                  /* until Esc */
        if (esc_pressed(kbd)) break;
        struct c2o_display_wait w;
        r = sys_devctl(disp, C2O_DEVCTL_DISPLAY_WAIT, &w, sizeof w);
        if (r) fail(NAME, "WAIT", r);
        if (w.generation != map.generation) {   /* the host resized the screen: again */
            map_screen();
            show(0);
            r = flush();
            if (r && r != C2O_ESTALE) fail(NAME, "FLUSH after a resize", r);
            if (!r) say_size();                 /* else the next WAIT sees it */
        }
    }
    print("c2o: user: textdemo: Esc, ending\n");
    return 0;
}
