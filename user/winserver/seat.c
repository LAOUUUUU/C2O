/* The pointer and the keyboard (ws.h): which program gets them. There is no input
 * before G9.4, so nobody has either, and nothing was pressed: a request that
 * needs the user's doing is refused. Our own code. */
#include "ws.h"

void seat_focus(struct ws *w, struct ws_surface *s) { (void)w, (void)s; }
struct ws_surface *seat_focused(const struct ws *w) {
    (void)w;
    return 0;
}

void seat_grab(struct ws *w, const struct ws_grab *g) { (void)w, (void)g; }
void seat_release(struct ws *w, const void *u) { (void)w, (void)u; }

int seat_held(const struct ws *w, const struct ws_client *c, uint32_t serial) {
    (void)w, (void)c, (void)serial;
    return 0;
}
int seat_recent(const struct ws *w, const struct ws_client *c, uint32_t serial) {
    (void)w, (void)c, (void)serial;
    return 0;
}
