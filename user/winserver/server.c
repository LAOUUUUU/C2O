/* /bin/winserver: main(), and the line it prints when it ends (ws.h; the loop is
 * in main.c). It runs as a service user who may do nothing special but have an
 * urgent thread. Our own code. */
#include "c2o.h"
#include "sys.h"

#define NAME "winserver"

static struct ws ws;

static void number(const char *before, uint64_t v) {
    print(before);
    print_num((long)v);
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
    if (ws_open(&ws, &ws_system, CONNECT_FD, LIFE_FD) != WS_OK) fail(NAME, "no buffer for the screen", 0);
    while (ws_turn(&ws)) {}
    struct c2o_vmstats vm = { 0 };
    sys_vm_stats(0, &vm);
    ws_close(&ws);
    const struct ws_stats *t = &ws.stats;
    uint64_t n = t->frames ? t->frames : 1;
    number("c2o: user: winserver: ", t->frames);
    number(" frames, compose ", t->compose_ns / n / 1000);
    number(" us (at most ", t->compose_max / 1000);
    number("), flush ", t->flush_ns / n / 1000);
    number(" us (at most ", t->flush_max / 1000);
    number("), ", vm.private_pages * 4);
    print(ws.stop == 1 ? " KiB of its own\n" : " KiB of its own; the screen or the wait failed\n");
    return ws.stop == 1 ? 0 : 1;
}
