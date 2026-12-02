/* The panic QR code's kernel side: collects the report (message, the trap
 * frame, build id, CPU, thread, uptime, the log ring up to the panic),
 * builds the code (kernel/lib/panic_payload.c) and prints it. Our own code.
 *
 * Runs after panic_begin: interrupts off, other CPUs told to stop, any lock
 * possibly held by a CPU that will never let go. So: no locks, no heap,
 * everything static, output only through the raw console path it is given.
 * A panic or fault inside this code comes back here through panic(): the
 * busy flag turns that into one line, and the caller halts. */
#include "panic.h"
#include "buildid.h"
#include "fdt.h"
#include "kernel.h"
#include "kfmt.h"
#include "klog.h"
#include "panic_payload.h"
#include "percpu.h"
#include "qr.h"
#include "thread.h"
#include "timer.h"
#include "trap.h"

_Static_assert(sizeof(struct trap_frame) == PANIC_FRAME_WORDS * 8,
               "the fault field is the trap frame, word for word");

static int enabled = 1, colour = 1, max_version = PANIC_QR_DEFAULT_MAX;
static volatile int busy;
static uint64_t log_end;
static int log_marked;
static const struct panic_screen *volatile screen;
volatile int panic_qr_test_nested;

static struct qr_code qr;
static struct panic_report rep;
static char log_copy[PANIC_LOG_MAX];
static char line[160];

static int is(const char *s, uint32_t n, const char *word) {
    uint32_t k = 0;
    while (word[k] && k < n && s[k] == word[k]) k++;
    return !word[k] && k == n;
}

void panic_qr_init(const struct fdt *f) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len;
    const char *a = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    if (!a) return;
    for (uint32_t i = 0; i < len;) {
        while (i < len && (a[i] == ' ' || a[i] == 0)) i++;
        uint32_t s = i;
        while (i < len && a[i] != ' ' && a[i] != 0) i++;
        const char *tok = a + s;
        uint32_t n = i - s;
        static const char key[] = "c2o.panic_qr=", maxkey[] = "c2o.panic_qr_max=";
        if (n >= sizeof key - 1 && !memcmp(tok, key, sizeof key - 1)) {
            const char *v = tok + sizeof key - 1;
            uint32_t vn = n - (uint32_t)(sizeof key - 1);
            if (is(v, vn, "0") || is(v, vn, "off")) enabled = 0;
            else if (is(v, vn, "1") || is(v, vn, "on")) { enabled = 1; colour = 1; }
            else if (is(v, vn, "plain")) { enabled = 1; colour = 0; }
            else kprintf("c2o: panic qr: unknown c2o.panic_qr value, kept the default\n");
        } else if (n > sizeof maxkey - 1 && !memcmp(tok, maxkey, sizeof maxkey - 1)) {
            int v = 0;
            for (uint32_t k = sizeof maxkey - 1; k < n && v <= QR_MAX_VERSION; k++)
                v = (tok[k] >= '0' && tok[k] <= '9') ? v * 10 + (tok[k] - '0') : 1000;
            if (v >= QR_MIN_VERSION && v <= QR_MAX_VERSION) max_version = v;
            else kprintf("c2o: panic qr: c2o.panic_qr_max must be 1-40, kept %d\n", max_version);
        }
    }
    if (!enabled) kprintf("c2o: panic qr: off (c2o.panic_qr=0)\n");
}

void panic_qr_mark(void) {
    log_end = klog_head();
    log_marked = 1;
}

void panic_screen_set(const struct panic_screen *s) { screen = s; }

static void put(void (*out)(char), const char *s) {
    while (*s) out(*s++);
}

static uint64_t uptime_ms(void) {
    uint64_t c = counter_now(), f = counter_freq();
    return f ? c / f * 1000 + c % f * 1000 / f : 0;
}

void panic_qr_emit(const char *msg, size_t len, int cut, const struct trap_frame *f, uint64_t vector,
                   void (*out)(char)) {
    if (!enabled) return;
    if (busy) {
        put(out, "c2o: panic qr: a second panic while making the QR code; no code\n");
        return;
    }
    busy = 1;

    struct cpu *c = this_cpu();
    struct thread *t = c->current;
    rep.msg = msg;
    rep.msg_len = len;
    rep.msg_cut = cut;
    rep.build = C2O_BUILD_ID;
    rep.thread = t ? t->name : 0;
    rep.cpu = c->id;
    rep.uptime_ms = uptime_ms();
    rep.has_fault = f != 0;
    if (f) {
        rep.vector = (uint8_t)vector;
        memcpy(rep.frame, f, sizeof rep.frame);
    }
    int whole = 0;
    rep.log_len = klog_read(log_marked ? log_end : klog_head(), log_copy, sizeof log_copy, &whole);
    rep.log = log_copy;
    rep.log_whole = whole;

    if (panic_qr_test_nested) (void)*(volatile uint64_t *)0;   /* the boot test's fault */

    struct panic_qr_info info;
    if (panic_payload_build(&rep, max_version, &qr, &info) < 0) {
        put(out, "c2o: panic qr: the report doesn't fit a QR code\n");
        return;
    }
    ksnprintf(line, sizeof line, "c2o: panic qr: version %d, %u log line%s%s; scan it to read the report\n",
              info.version, (unsigned)info.log_lines, info.log_lines == 1 ? "" : "s",
              info.flags & PF_LOG_CUT ? " (older ones cut)" : "");
    put(out, line);
    panic_qr_render(&qr, colour, out);
    put(out, "c2o: panic qr end\n");
    put(out, "c2o: panic url: ");
    put(out, panic_payload_url());
    put(out, "\n");

    const struct panic_screen *s = screen;
    if (s && s->draw) s->draw(&qr, "C2O PANIC: scan to read the report");
}
