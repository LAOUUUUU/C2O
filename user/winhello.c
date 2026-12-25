/* /bin/winhello (G9): the smallest program with a window: one plain rectangle
 * with the C2O mark on it. Start it with desk:
 *
 *   desk winhello         until Ctrl-C
 *
 * Our own code. */
#include "c2o.h"
#include "win_client.h"
#include "winhello_core.h"

#define NAME "winhello"

int main(int argc, char **argv, char **envp) {
    (void)argc, (void)argv;
    static struct win_client c;
    static struct win_picture p;
    int32_t way = win_env_fd(envp);
    if (way < 0) {
        print("winhello: there is no window server: start it with \"desk winhello\"\n");
        return 1;
    }
    long r = win_connect(&c, way, "c2o.winhello");
    if (r) fail(NAME, "connect", r);
    uint32_t window = win_window(&c);
    if ((r = win_picture_new(&c, &p, WINHELLO_W, WINHELLO_H, WIN_XRGB8888))) fail(NAME, "a picture", r);
    winhello_draw(p.px, p.w, p.h);

    struct win_record ev;
    while ((r = win_event(&c, &ev, ~0ull)) == 1) {
        if (ev.op == WIN_CONFIGURE && !p.busy) {   /* it may have any size: ours */
            struct win_frame seen = { .surface = window, .want = WIN_WANT_SHOWN, .token = 1 };
            p.busy = 1;
            if ((r = win_add(&c, WIN_FRAME, &seen, 0, 0, 0, 0)) || (r = win_show(&c, window, &p, ev.f.configure.serial)))
                fail(NAME, "show", r);
        } else if (ev.op == WIN_FRAME_SHOWN) {
            print("c2o: user: winhello: on the screen\n");
            print_flush();
        } else if (ev.op == WIN_BUFFER_RELEASE) {
            p.busy = 0;
        } else if (ev.op == WIN_CLOSE) {
            return 0;
        }
    }
    print(c.fatal.code ? "winhello: the window server refused something\n" : "winhello: the window server is gone\n");
    return 1;
}
