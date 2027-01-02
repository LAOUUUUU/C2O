/* The scene of the boot case g9-three (G9.3): three programs' windows over each
 * other. /bin/wintest runs it in C2O and ws_replay on the host, against the same
 * library, so the goldens are of the same requests. Our own code. */
#ifndef C2O_WINTEST_CORE_H
#define C2O_WINTEST_CORE_H
#include "win_client.h"

#define WINTEST_W 420
#define WINTEST_H 300
/* A see-through panel with an opaque card in the middle, premultiplied ARGB;
 * w * h words, both at least 80. */
#define WINTEST_EDGE 40
void wintest_panel(uint32_t *px, uint32_t w, uint32_t h);

/* Ask for FRAME_SHOWN with the next COMMIT; wait until `token` is on the screen: 0,
 * or 1 (it never was, or the connection ended). */
int wintest_ask(struct win_client *c, uint32_t window, uint64_t token);
int wintest_shown(struct win_client *c, uint64_t token);

/* Three connections through `way`, a window each: opened, one raised, one moved,
 * one changed in part, one gone. frame is called with the golden's name when each
 * is on the screen. 0: all went well, else the step that didn't. */
int wintest_three(int32_t way, void (*frame)(const char *tag));

/* The boot cases for the pointer and the keyboard (G9.4): two connections with a window
 * each, over each other. For each step of tests/boot/g9/input.script that belongs to
 * `which` ("input", "mouse", "type"): step says it is ready for it, the events come,
 * and every one that is told is a line for say. "try": no steps, whatever comes. frame as above. 0, or what went wrong. */
struct wintest_io {
    void (*step)(const char *name);
    void (*say)(const char *line);
    void (*frame)(const char *tag);
};
int wintest_input(int32_t way, const char *which, const struct wintest_io *io);
#endif
