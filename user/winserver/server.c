/* /bin/winserver: main(), and the line it prints when it ends (ws.h; the loop is
 * in main.c). It runs as a service user who may do nothing special but have an
 * urgent thread. Our own code. */
#include "c2o.h"
#include "pace.h"
#include "seat.h"
#include "sys.h"

#define NAME "winserver"

static struct ws ws;

static void number(const char *before, uint64_t v) {
    print(before);
    print_num((long)v);
}

/* "compose 120, 340 (at most 800)": what half of the frames took at most, what
 * 95 of 100 did, and the longest, in us. */
static void times(const char *what, int kind, uint64_t most) {
    uint32_t half = pace_took(ws.pace, kind, 50), more = pace_took(ws.pace, kind, 95);
    if (most && more > most / 1000) more = (uint32_t)(most / 1000);     /* the table rounds up */
    number(what, half < more ? half : more);
    number(", ", more);
    if (most) number(" (at most ", most / 1000), print(")");
}

int main(void) {
    /* Ctrl-C goes to everything desk started. We end when desk closes the
     * lifeline, in order: it decides. */
    struct c2o_sigaction ignore = { .handler = C2O_SIG_IGN };
    sys_sigaction(C2O_SIGINT, &ignore, 0);
    struct c2o_display_info info;
    char none;
    /* A log that can be read as well is a console: what the user types there is
     * none of our business. */
    if (sys_read(1, &none, 0) != C2O_EBADF || sys_read(2, &none, 0) != C2O_EBADF ||
        sys_devctl(SCREEN_FD, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info) < 0) {
        print("winserver: start it with desk\n");
        return 2;
    }
    /* A busy program on every CPU doesn't keep frames waiting. Without the
     * privilege they come when they can. */
    sys_thread_class(0, C2O_CLASS_URGENT);
    if (ws_open(&ws, &ws_system, CONNECT_FD, LIFE_FD) != WS_OK) fail(NAME, "no buffer for the screen, or no second thread", 0);
    while (ws_turn(&ws)) {}
    struct c2o_vmstats vm = { 0 };
    sys_vm_stats(0, &vm);
    ws_close(&ws);
    sys_give_back();                            /* before anything is printed: a full log would stop us */
    const struct ws_stats *t = &ws.stats;
    number("c2o: user: winserver: ", t->frames);
    times(" frames, compose ", PACE_COMPOSE, t->compose_max);
    times(", flush ", PACE_FLUSH, t->flush_max);
    times(", both ", PACE_WORK, 0);
    if (pace_took(ws.pace, PACE_POINTER, 100)) times(", pointer ", PACE_POINTER, 0);
    number(" us, ", vm.private_pages * 4);
    print(ws.stop > 0 ? " KiB of its own\n" : " KiB of its own; the screen, the wait or the last keyboard failed\n");
    return ws.stop == 1 ? 0 : ws.stop == SEAT_LEFT ? BY_KEYBOARD : 1;
}
