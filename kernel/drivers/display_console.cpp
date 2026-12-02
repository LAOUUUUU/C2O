// The text console on the display (G4): the screen side of kprintf and of
// programs' output (console.c's second sink), drawn by display_console_core
// into the primary display's frame; a thread that flushes what changed;
// the console follows host resizes as the display's client; and the panic
// screen (panic.h's struct panic_screen): the caption and the panic QR
// code, drawn lock-free and made visible with display_panic_present.
// See docs/modules/display.md. Our own code.
#include "display.h"
#include "fdt.h"
#include "kernel.h"
#include "spinlock.h"
#include "thread.h"
extern "C" {
#include "panic.h"
}

namespace {

// The sink runs under console.c's output lock (rank 250, interrupts off),
// so this lock ranks above it; the resize path takes it inside the display
// lock (a sleeping lock, unranked). Never print while holding it.
constexpr uint8_t LOCK_RANK_DISPLAY_CONSOLE = 252;
spinlock lock = SPINLOCK_INIT("display-console", LOCK_RANK_DISPLAY_CONSOLE);
display_console con;
display_surface surf;               // px 0 while a mode change is under way
volatile bool active;
constexpr uint64_t FLUSH_MS = 20;   // what the sink drew reaches the screen within this

void screen_putc(char c) {
    uint64_t f = spin_lock_irqsave(&lock);
    con_putc(&con, surf.px ? &surf : nullptr, c);
    spin_unlock_irqrestore(&lock, f);
}

void suspend() {
    uint64_t f = spin_lock_irqsave(&lock);
    surf.px = nullptr;
    spin_unlock_irqrestore(&lock, f);
}

// Lazy mode: the new size changes only the cells here; the flush thread
// repaints the frame in short steps.
void resume(const display_surface *s) {
    uint64_t f = spin_lock_irqsave(&lock);
    if (s && s->px) {
        surf = *s;
        con_resize(&con, &surf);
    }
    spin_unlock_irqrestore(&lock, f);
}

const display_client client = { suspend, resume };

// The sink can't sleep or wake threads, so this thread flushes what it drew.
// After a scroll, a resize or the start (the console is stale) it first
// repaints the frame one text row per lock hold, so interrupts are never off
// for more than a row's drawing. New staleness meanwhile restarts the pass
// (a few times per tick; a flood of output then shows on the next ticks).
void repaint() {
    for (int pass = 0; pass < 3; pass++) {
        uint32_t gen;
        int step = 0;
        for (;;) {
            uint64_t f = spin_lock_irqsave(&lock);
            if (!con.stale && step == 0) {
                spin_unlock_irqrestore(&lock, f);
                return;
            }
            step = surf.px ? con_repaint(&con, &surf, step, &gen) : 0;
            spin_unlock_irqrestore(&lock, f);
            if (step <= 0) break;
        }
        if (step == 0) return;
    }
}

int flusher(void *) {
    for (;;) {
        thread_sleep_ms(FLUSH_MS);
        repaint();
        display_rect r;
        uint64_t f = spin_lock_irqsave(&lock);
        int got = con_take_dirty(&con, &r);
        spin_unlock_irqrestore(&lock, f);
        if (got) display_flush(&r, 1);
    }
    return 0;
}

// The panic screen: on the panicking CPU, interrupts off, other CPUs
// stopped. No locks (the console's may be held by a stopped CPU), no
// allocation; display_panic_present resets virtio-gpu if it must.
void panic_draw(const struct qr_code *q, const char *caption) {
    display_surface s;
    if (display_panic_surface(&s) != 0) return;
    display_panic_screen(&s, q, caption);
    display_panic_present();
}

const panic_screen screen = { "display", panic_draw };

}  // namespace

extern "C" void display_panic_screen_register(void) { panic_screen_set(&screen); }

extern "C" int display_console_active(void) { return active; }

extern "C" void display_console_start(const struct fdt *f) {
    char arg[24];
    if (active || display_surface_get(&surf) != 0) return;   // no display
    if (display_bootarg(f, "c2o.console", arg, sizeof arg) == 0 && !strcmp(arg, "off")) {
        kprintf("c2o: display: console off (c2o.console=off)\n");
        return;
    }
    // The display and input tests own the screen and the keys; other tests
    // (a forced panic, say) run with the console on.
    if (display_bootarg(f, "c2o.test", arg, sizeof arg) == 0 &&
        (!strncmp(arg, "display-", 8) || !strncmp(arg, "input-", 6)))
        return;
    // The thread first: without it the screen must stay as it is.
    if (!thread_create("console-flush", flusher, nullptr, THREAD_ANY_CPU)) {
        kprintf("c2o: display: no thread to flush the console; console off\n");
        return;
    }
    display_lock();
    display_surface_get(&surf);
    uint64_t fl = spin_lock_irqsave(&lock);
    con.lazy = 1;                    // the sink runs with interrupts off: no big drawing there
    con_init(&con, &surf);           // cells only; the flush thread paints the screen
    spin_unlock_irqrestore(&lock, fl);
    display_set_client(&client);
    display_unlock();
    // The sink before this line, so the screen and the serial port get
    // every byte from here on (the boot tests replay from this line).
    console_set_screen(screen_putc);
    active = true;
    kprintf("c2o: display: console on, %ux%u cells on %ux%u\n", con.cols, con.rows, surf.w, surf.h);
}
