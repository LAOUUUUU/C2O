/* nc: a TCP connection for the shell and for pipes (N2b, decision 037).
 *   nc ADDRESS PORT      connects
 *   nc -l PORT           takes one connection, on every address of ours
 * What comes in on fd 0 goes out, what arrives goes to fd 1. The end of fd 0
 * ends our side of the connection only; it is over when the other one ends,
 * too. Our own code. */
#include "nets.h"

static char out[16384], in[16384];

static int no(const char *what, long e) {
    print("nc: ");
    print(what);
    print(": ");
    print(net_err(e));
    print("\n");
    return 1;
}

int main(int argc, char **argv) {
    struct c2o_sockaddr a;
    int l = argc == 3 && !strcmp(argv[1], "-l");
    long fd, r;
    if (argc != 3 || net_parse_port(l ? "0.0.0.0" : argv[1], argv[2], &a)) {
        print("usage: nc address port, or nc -l port\n");
        return 2;
    }
    if (l) {
        long s = net_serve(&a, 1);
        if (s < 0) return no("listen", s);
        fd = sys_accept(s, 0, 0, 0, 0);
        sys_close(s);
    } else {
        fd = net_dial(&a, ~0ull);
    }
    if (fd < 0) return no(l ? "accept" : "connect", fd);
    /* One wait for both ways. What can't go out yet waits here, and nothing
     * more is read from fd 0 until it is gone. */
    size_t have = 0, at = 0;
    for (int open = 1, more = 1; more;) {
        struct c2o_wait w[2] = { { C2O_WAIT_FD, C2O_WAIT_READ | (have ? C2O_WAIT_WRITE : 0), (uint64_t)fd, 0, 0, 0 },
                                 { C2O_WAIT_FD, C2O_WAIT_READ, 0, 0, 0, 0 } };
        r = sys_wait_many(w, open && !have ? 2 : 1, ~0ull, 0);
        if (r < 0) return no("wait", r);
        if (w[0].got & C2O_WAIT_READ) {
            r = sys_read((int)fd, in, sizeof in);
            if (r < 0) return no("receive", r);
            more = r > 0;
            if (net_write_all(1, in, (size_t)r)) return 1;
        }
        if (w[1].got && open && !have) {
            r = sys_read(0, out, sizeof out);
            have = r > 0 ? (size_t)r : 0;
            at = 0;
            if (!have) {
                open = 0;
                sys_shutdown(fd, C2O_SHUT_WR);
            }
        }
        if (have) {
            struct c2o_sockmsg m = { .buf = (uint64_t)(uintptr_t)(out + at), .len = have };
            r = sys_send_batch(fd, &m, 1, C2O_MSG_DONTWAIT);
            if (r < 0 && r != C2O_EAGAIN) return no("send", r);
            if (r > 0) {
                have -= m.done;
                at += m.done;
            }
        }
    }
    return 0;
}
