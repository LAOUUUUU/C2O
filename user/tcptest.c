/* TCP's boot tests (N2b, decision 037), started by c2o.test=net with the
 * arguments of c2o.nettest= (kernel/core/ktest_net.c takes this program for
 * words that begin with "tcp-") or by hand:
 *   tcptest tcp-local          the loopback: calls, waiting, closing, fds that
 *                              travel, a server with many clients, a process
 *                              that dies
 *   tcptest tcp-stress         threads that send, read, wait and close at random
 *   tcptest tcp-limits N       one user gets N connections, another still some
 *   tcptest tcp-small          a machine with 10 MiB
 *   tcptest tcp-host PORT      tests/boot/net/tcphost.py behind QEMU's user network
 *   tcptest tcp-clients        the same program's clients come to us
 *   tcptest tcp-rate PORT MB   so much to it and back: how fast
 *   tcptest tcp-peer           tests/boot/net/tcppeer.py, which breaks the rules
 *   tcptest tcp-serve          another C2O's server, until it says bye
 *   tcptest tcp-talk ADDR KB   ... and its client
 *   tcptest tcp-nc             nc and "c2o net connect|listen" between pipes:
 *                              every byte as it came
 * Our own code. */
#include "nets.h"

#define N "tcptest"
#define T(ok, what, v) do { if (!(ok)) fail(N, what, (long)(v)); } while (0)
#define OK(s) print("c2o: user: tcptest: " s "\n")
#define STK (16 * 1024)
#define U64(p) ((uint64_t)(uintptr_t)(p))
#define MS 1000000ull
#define EVER (~0ull)

static int is(const char *a, const char *b) { return !strcmp(a, b); }
static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }
static struct c2o_sockaddr lo(unsigned port) { return net_v4(127, 0, 0, 1, port); }
static struct c2o_sockaddr gw(unsigned port) { return net_v4(10, 0, 2, 2, port); }

static uint32_t ready(long fd, uint32_t want, uint64_t deadline) {
    struct c2o_wait w = { C2O_WAIT_FD, want, (uint64_t)fd, 0, 0, 0 };
    long r = sys_wait_many(&w, 1, deadline, 0);
    T(r >= 0, "wait_many", r);
    return w.got;
}
static long recvd(long fd, void *b, size_t n, long flags, uint64_t deadline) {
    struct c2o_sockmsg m = { .buf = U64(b), .len = n };
    long r = sys_recv_batch_until(fd, &m, 1, flags, deadline);
    return r == 1 ? (long)m.done : r;
}
static struct c2o_tcpinfo info(long fd) {
    struct c2o_tcpinfo i;
    long r = sys_sock_opt(fd, C2O_SO_INFO, &i, sizeof i, 0);
    T(r == sizeof i, "info", r);
    return i;
}
static void set(long fd, long opt, uint32_t v) {
    long r = sys_sock_opt(fd, opt, &v, sizeof v, 1);
    T(!r, "an option", r);
}
static long serve_on(unsigned port, long backlog) {
    struct c2o_sockaddr a = net_v4(0, 0, 0, 0, port);
    long fd = net_serve(&a, backlog);
    T(fd >= 0, "a listener", fd);
    return fd;
}
static long dial(struct c2o_sockaddr a) {
    long fd = net_dial(&a, now() + 20000 * MS);
    T(fd >= 0, "connect", fd);
    return fd;
}
/* Both ends of a connection over the loopback. */
static void pair(long *c, long *s) {
    struct c2o_sockaddr a;
    long l = serve_on(0, 1);
    T(sys_sock_name(l, C2O_NAME_LOCAL, &a, sizeof a) == sizeof a && a.port, "the listener's port", a.port);
    *c = dial(lo(a.port));
    *s = sys_accept(l, 0, 0, 0, 0);
    T(*s >= 0, "accept", *s);
    sys_close(l);
}

/* ---- the text that travels: a block of random bytes again and again. Its
 * length is a prime, so what is lost or misplaced shows. tcphost.py and
 * tcppeer.py make the same. ---- */
#define BLOCK 65521
static uint8_t text[BLOCK + C2O_IO_MAX], in[C2O_IO_MAX];
static void make_text(void) {
    uint32_t x = 1;
    for (size_t i = 0; i < sizeof text; i++) {
        x = x * 1103515245u + 12345;
        text[i] = i < BLOCK ? (uint8_t)(x >> 16) : text[i - BLOCK];
    }
}
static void send_text(long fd, uint64_t from, uint64_t n) {
    for (uint64_t at = from; at < from + n;) {
        uint64_t k = from + n - at < C2O_IO_MAX ? from + n - at : C2O_IO_MAX;
        long r = sys_write((int)fd, text + at % BLOCK, k);
        T(r > 0, "send", r);
        at += (uint64_t)r;
    }
}
static void read_text(long fd, uint64_t from, uint64_t n) {
    for (uint64_t at = from; at < from + n;) {
        uint64_t k = from + n - at < sizeof in ? from + n - at : sizeof in;
        long r = recvd(fd, in, k, C2O_MSG_DEADLINE, now() + 30000 * MS);
        T(r > 0, "receive", r);
        T(!memcmp(in, text + at % BLOCK, (size_t)r), "the text is another at", at);
        at += (uint64_t)r;
    }
}
static void at_end(long fd, const char *what) {
    long r = recvd(fd, in, 1, C2O_MSG_DEADLINE, now() + 30000 * MS);
    T(!r, what, r);
}

/* ---- threads ---- */
static uint8_t stacks[12][STK] __attribute__((aligned(16)));
static long start(int (*fn)(void *), long arg, int slot) {
    long t = thread_start(fn, (void *)arg, stacks[slot], STK, 0, 0, 0);
    T(t > 0, "thread", t);
    return t;
}
static long join(long t) {
    uint32_t v = 0;
    T(sys_thread_join(t, &v, 0) == t, "join", t);
    return (int32_t)v;
}
static int reader(void *fd) {
    char b[8];
    return (int)sys_read((int)(long)fd, b, sizeof b);
}
static int writer(void *fd) { return (int)sys_write((int)(long)fd, text, C2O_IO_MAX); }
static int accepter(void *fd) { return (int)sys_accept((long)fd, 0, 0, 0, 0); }
#define MUCH 3000000
static int text_out(void *fd) {
    send_text((long)fd, 0, MUCH);
    return (int)sys_shutdown((long)fd, C2O_SHUT_WR);
}
static void on_usr1(int sig, struct c2o_siginfo *i, struct c2o_ucontext *u) { (void)sig; (void)i; (void)u; }
/* Sends until the peer's buffer and ours are full. */
static void stuff(long fd) {
    struct c2o_sockmsg m = { .buf = U64(text), .len = C2O_IO_MAX };
    while (sys_send_batch_until(fd, &m, 1, C2O_MSG_DEADLINE, now() + 100 * MS) > 0) {}
}

/* ---- local ---- */
static void calls(void) {
    long c, s, r;
    char b[64];
    struct c2o_sockaddr a = lo(5999), n;
    T((r = net_dial(&a, EVER)) == C2O_ECONNREFUSED, "nobody listens", r);
    a = net_v4(192, 0, 2, 1, 9);
    T((r = net_dial(&a, EVER)) == C2O_ENETUNREACH, "no way there", r);
    long l = serve_on(80, 4);
    T(ready(l, C2O_WAIT_READ, 0) == 0, "nobody yet", 0);
    T((r = sys_accept(l, 0, 0, C2O_MSG_DEADLINE, now() + 20 * MS)) == C2O_EAGAIN, "a deadline for accept", r);
    c = dial(lo(80));
    T(ready(l, C2O_WAIT_READ, EVER) == C2O_WAIT_READ, "somebody", 0);
    s = sys_accept(l, &n, sizeof n, C2O_SOCK_NONBLOCK, 0);
    T(s >= 0 && n.addr[0] == 127 && sys_sock_name(c, C2O_NAME_LOCAL, &a, sizeof a) == 32 && a.port == n.port, "who", s);
    T(sys_read((int)s, b, 1) == C2O_EAGAIN, "non-blocking from the start", 0);
    T(ready(s, C2O_WAIT_READ | C2O_WAIT_WRITE, 0) == C2O_WAIT_WRITE, "it can send", 0);
    struct c2o_sockmsg m[2] = { { .buf = U64("two "), .len = 4 }, { .buf = U64("pieces"), .len = 6 } };
    T((r = sys_send_batch(c, m, 2, 0)) == 2 && ready(s, C2O_WAIT_READ, EVER) == C2O_WAIT_READ, "pieces", r);
    T(recvd(s, b, 64, C2O_MSG_PEEK, 0) == 10 && sys_read((int)s, b, 64) == 10 && !memcmp(b, "two pieces", 10),
      "one text", 0);
    T((r = recvd(c, b, 64, C2O_MSG_DEADLINE, now() + 20 * MS)) == C2O_EAGAIN, "a deadline for reading", r);
    /* a deadline that has passed cuts a send that need not wait */
    struct c2o_sockmsg two[2] = { { .buf = U64(text), .len = C2O_IO_MAX }, { .buf = U64(text), .len = C2O_IO_MAX } };
    T((r = sys_send_batch_until(c, two, 2, C2O_MSG_DEADLINE, now() - 1)) == 1 && two[0].done &&
      two[0].done < C2O_IO_MAX, "a send past its deadline", two[0].done);
    set(s, C2O_SO_NONBLOCK, 0);
    read_text(s, 0, two[0].done);
    /* half closed */
    T(!sys_shutdown(c, C2O_SHUT_WR) && sys_write((int)c, "x", 1) == C2O_EPIPE, "done sending", 0);
    at_end(s, "the peer is done");
    T(sys_write((int)s, "still", 5) == 5 && recvd(c, b, 64, 0, 0) == 5, "the other way", 0);
    T(info(s).state == C2O_TCP_CLOSE_WAIT && info(c).state == C2O_TCP_FIN_WAIT_2, "states", info(c).state);
    sys_close(s);
    T(ready(c, C2O_WAIT_READ, EVER) == (C2O_WAIT_READ | C2O_WAIT_HUP), "both done", 0);
    at_end(c, "the end");
    sys_close(c);
    /* a reset, told once */
    c = dial(lo(80));
    s = sys_accept(l, 0, 0, 0, 0);
    T(!sys_shutdown(s, C2O_SHUT_ABORT), "abort", 0);
    T(sys_read((int)c, b, 1) == C2O_ECONNRESET && sys_read((int)c, b, 1) == 0 && sys_write((int)c, b, 1) == C2O_EPIPE,
      "a reset", 0);
    sys_close(c);
    sys_close(s);
    /* closed with text on its way: it arrives */
    c = dial(lo(80));
    s = sys_accept(l, 0, 0, 0, 0);
    send_text(c, 0, 200000);
    sys_close(c);
    read_text(s, 0, 200000);
    at_end(s, "after the text");
    /* the server again, at once */
    sys_close(s);
    sys_close(l);
    l = serve_on(80, 1);
    sys_close(l);
    OK("calls ok");
}

static void waiting(void) {
    long c, s, t[6], r, l = serve_on(5100, 2);
    T(!set_handler(C2O_SIGUSR1, on_usr1, 0, 0), "handler", 0);
    pair(&c, &s);
    /* a signal ends each kind of wait */
    t[0] = start(reader, s, 0);
    t[1] = start(accepter, l, 1);
    sys_sleep_ms(30);
    for (int i = 0; i < 2; i++) T(!sys_tkill(t[i], C2O_SIGUSR1) && (r = join(t[i])) == C2O_EINTR, "a signal", r);
    /* text for one that waits */
    t[0] = start(reader, s, 0);
    sys_sleep_ms(30);
    T(sys_write((int)c, "wake", 4) == 4 && (r = join(t[0])) == 4, "a blocked read", r);
    /* readers, writers and accepters, and the last fd goes */
    stuff(c);
    for (int i = 0; i < 4; i++) t[i] = start(i % 2 ? reader : writer, c, i);
    for (int i = 4; i < 6; i++) t[i] = start(accepter, l, i);
    sys_sleep_ms(50);
    long d = sys_dup2(c, -1);
    sys_close(c);
    sys_close(l);
    for (int i = 4; i < 6; i++) T((r = join(t[i])) == C2O_EBADF, "accept ended by close", r);
    T(ready(d, C2O_WAIT_READ | C2O_WAIT_WRITE, now() + 20 * MS) == 0, "one fd is left", 0);
    sys_close(d);
    for (int i = 0; i < 4; i++) T((r = join(t[i])) == C2O_EBADF, "ended by close", r);
    sys_close(s);
    /* much, both ways at once */
    pair(&c, &s);
    t[0] = start(text_out, c, 0);
    t[1] = start(text_out, s, 1);
    for (uint64_t gc = 0, gs = 0; gc < MUCH || gs < MUCH;) {
        struct c2o_wait w[2] = { { C2O_WAIT_FD, gc < MUCH ? C2O_WAIT_READ : 0, (uint64_t)c, 0, 0, 0 },
                                 { C2O_WAIT_FD, gs < MUCH ? C2O_WAIT_READ : 0, (uint64_t)s, 0, 0, 0 } };
        T(sys_wait_many(w, 2, now() + 30000 * MS, 0) > 0, "either", gc);
        for (int i = 0; i < 2; i++) {
            uint64_t *g = i ? &gs : &gc;
            if (!(w[i].got & C2O_WAIT_READ)) continue;
            r = recvd((long)w[i].id, in, sizeof in, C2O_MSG_DONTWAIT, 0);
            T(r > 0 && !memcmp(in, text + *g % BLOCK, (size_t)r), "text", r);
            *g += (uint64_t)r;
        }
    }
    T(!join(t[0]) && !join(t[1]), "the senders", 0);
    at_end(c, "one end");
    at_end(s, "the other");
    sys_close(c);
    sys_close(s);
    OK("waiting and closing ok");
}

/* ---- children ---- */
static long start_as(const char *mode, uint32_t uid, uint64_t privs, const int32_t *map, long nmap) {
    static char args[64];
    size_t a = sizeof N, b = strlen(mode) + 1;
    memcpy(args, N, a);
    memcpy(args + a, mode, b);
    struct c2o_cred c = { .uid = uid, .gid = 100, .privs = privs, .session = 7 };
    static const char path[] = "/bin/tcptest";
    struct c2o_spawnx_cred q = {
        .f = { .x = { .path = U64(path), .path_len = sizeof path - 1, .args = U64(args), .args_len = a + b,
                      .flags = C2O_SPAWNX_CRED | C2O_SPAWNX_FDMAP },
               .map = U64(map), .map_len = (uint64_t)nmap }, .cred = U64(&c) };
    long pid = sys_spawnx(&q.f.x);
    T(pid > 0, mode, pid);
    return pid;
}
static void finish(long pid, const char *what) {
    int st = 0;
    T(sys_wait(pid, &st, 0) == pid && !st, what, st);
}

/* fd 3: a listener. One connection, answered in capitals. */
static int child(void) {
    char b[64];
    long s = sys_accept(3, 0, 0, 0, 0), r = sys_read((int)s, b, sizeof b);
    for (long i = 0; i < r; i++)
        if (b[i] >= 'a' && b[i] <= 'z') b[i] = (char)(b[i] - 32);
    T(r > 0 && sys_write((int)s, b, (size_t)r) == r, "the child", r);
    return 0;
}
/* fd 3: a connection with text to send. It dies with that, a listener with
 * somebody in its queue, and threads that wait. */
static int dies(void) {
    long c, s, l = serve_on(5201, 2);
    pair(&c, &s);
    dial(lo(5201));
    start(reader, s, 0);
    start(reader, 3, 1);
    send_text(3, 0, 100000);
    sys_sleep_ms(20);
    (void)l;
    return 0;
}
static int bob(void) {
    struct c2o_sockaddr a = net_v4(0, 0, 0, 0, 1023);
    long fd = net_serve(&a, 1);
    T(fd == C2O_EPRIV, "port 1023", fd);
    a.port = 5200;
    T((fd = net_serve(&a, 1)) == C2O_EADDRINUSE, "somebody's port", fd);
    a.port = 1024;
    T((fd = net_serve(&a, 1)) >= 0, "port 1024", fd);
    return 0;
}
static void fds_and_people(void) {
    char b[64];
    long l = serve_on(5200, 4), c, s, r;
    int32_t map[4] = { 0, 1, 2, (int32_t)l };
    long pid = start_as("child", 1000, 0, map, 4);
    c = dial(lo(5200));
    T(sys_write((int)c, "capitals", 8) == 8 && (r = sys_read((int)c, b, 64)) == 8 && !memcmp(b, "CAPITALS", 8),
      "a child's connection", r);
    finish(pid, "the child");
    at_end(c, "the child has ended");
    sys_close(c);
    finish(start_as("bob", 1001, 0, map, 3), "somebody without privileges");
    /* a connection sent through a channel, its text with it */
    int32_t ch[2], one[1], got[1];
    pair(&c, &s);
    T(!sys_channel_create(ch) && sys_write((int)c, "carried", 7) == 7, "channel", 0);
    one[0] = (int32_t)s;
    struct c2o_msg m = { 0, 0, U64(one), 1, 0, 0 }, g = { 0, 0, U64(got), 1, 0, 0 };
    T(!(r = sys_channel_write(ch[0], &m, C2O_CHAN_MOVE)) && !(r = sys_channel_read(ch[1], &g, 0)), "carry", r);
    T(sys_read(got[0], b, 64) == 7, "read there", 0);
    /* thrown away on its way: the peer sees the end */
    one[0] = got[0];
    T(!sys_channel_write(ch[0], &m, C2O_CHAN_MOVE), "carry again", 0);
    sys_close(ch[0]);
    sys_close(ch[1]);
    at_end(c, "thrown away");
    sys_close(c);
    /* a process that dies: what it had sent arrives, then the end */
    pair(&c, &s);
    map[3] = (int32_t)c;
    pid = start_as("dies", 1000, 0, map, 4);
    sys_close(c);
    read_text(s, 0, 100000);
    at_end(s, "a dead process");
    finish(pid, "one that dies");
    sys_close(s);
    sys_close(l);
    OK("fds and people ok");
}

/* ---- a server ---- */
#define CLIENTS 60
/* Answers every connection with what it says until n have come and all are
 * done (n 0: until one says "bye"). Returns how many there were. */
static long echo_server(long l, long n) {
    static struct { long fd; uint32_t have, at; uint8_t b[4096]; } k[CLIENTS];
    long came = 0, open = 0, bye = 0;
    for (int i = 0; i < CLIENTS; i++) k[i].fd = -1;
    while (open || (n ? came < n : !bye)) {
        struct c2o_wait w[CLIENTS + 1];
        int who[CLIENTS + 1], nw = 0;
        if (open < CLIENTS) {
            w[nw] = (struct c2o_wait){ C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)l, 0, 0, 0 };
            who[nw++] = -1;
        }
        for (int i = 0; i < CLIENTS; i++) {
            if (k[i].fd < 0) continue;
            w[nw] = (struct c2o_wait){ C2O_WAIT_FD, k[i].have ? C2O_WAIT_WRITE : C2O_WAIT_READ, (uint64_t)k[i].fd,
                                       0, 0, 0 };
            who[nw++] = i;
        }
        T(sys_wait_many(w, nw, now() + 40000 * MS, 0) > 0, "clients", came);
        for (int j = 0; j < nw; j++) {
            if (!w[j].got) continue;
            int i = who[j];
            if (i < 0) {
                for (i = 0; k[i].fd >= 0; i++) {}
                k[i].fd = sys_accept(l, 0, 0, C2O_SOCK_NONBLOCK | C2O_MSG_DEADLINE, 0);
                T(k[i].fd >= 0 || k[i].fd == C2O_EAGAIN, "accept", k[i].fd);
                k[i].have = k[i].at = 0;
                if (k[i].fd >= 0) came++, open++;
                continue;
            }
            long r;
            if (k[i].have) {
                r = sys_write((int)k[i].fd, k[i].b + k[i].at, k[i].have);
                if (r > 0) k[i].at += (uint32_t)r, k[i].have -= (uint32_t)r;
            } else {
                r = sys_read((int)k[i].fd, k[i].b, sizeof k[i].b);
                if (r == 3 && !memcmp(k[i].b, "bye", 3)) bye = 1;
                if (r > 0) k[i].at = 0, k[i].have = (uint32_t)r;
            }
            if (r == C2O_EAGAIN || r > 0) continue;
            T(!r || r == C2O_ECONNRESET || r == C2O_EPIPE, "a client", r);
            sys_close(k[i].fd);
            k[i].fd = -1;
            open--;
        }
    }
    return came;
}
static int echo_thread(void *l) { return (int)echo_server((long)l, CLIENTS + 40); }
static void many_clients(void) {
    static long c[CLIENTS];
    long l = serve_on(5300, C2O_BACKLOG_MAX), t = start(echo_thread, l, 0);
    for (int round = 0; round < 2; round++) {
        int n = round ? 40 : CLIENTS;
        for (int i = 0; i < n; i++) c[i] = dial(lo(5300));
        for (int i = 0; i < n; i++) send_text(c[i], (uint64_t)i * 1000, 3000);
        for (int i = 0; i < n; i++) T(!sys_shutdown(c[i], C2O_SHUT_WR), "done", i);
        for (int i = n - 1; i >= 0; i--) {
            read_text(c[i], (uint64_t)i * 1000, 3000);
            at_end(c[i], "a client's end");
            sys_close(c[i]);
        }
    }
    long r = join(t);
    T(r == CLIENTS + 40, "how many clients", r);
    sys_close(l);
    OK("many clients ok");
}

static int local(void) {
    calls();
    waiting();
    fds_and_people();
    many_clients();
    return 0;
}

/* ---- at random ---- */
#define SHARED 6
static long shared[SHARED];
static volatile uint32_t moved, met;
static volatile int stop;
static int worker(void *arg) {
    unsigned seed = (unsigned)(uintptr_t)arg * 7919 + 1;
    uint8_t b[2000];
    memset(b, 1, sizeof b);
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        seed = seed * 1103515245u + 12345;
        unsigned k = seed >> 16;
        long fd = __atomic_load_n(&shared[k % SHARED], __ATOMIC_ACQUIRE), r;
        if (fd < 0) {
            sys_yield();
            continue;
        }
        struct c2o_sockmsg m = { .buf = U64(b), .len = k % sizeof b };
        switch (k / 8 % 6) {
        case 0:
        case 1: r = sys_send_batch_until(fd, &m, 1, C2O_MSG_DEADLINE, now() + 2 * MS); break;
        case 2: r = sys_read((int)fd, b, sizeof b); break;          /* until a close ends it */
        case 3: r = sys_recv_batch_until(fd, &m, 1, C2O_MSG_DEADLINE, now() + 2 * MS); break;
        case 4: r = k / 64 % 32 ? 0 : sys_shutdown(fd, 1l << (k / 512 % 3)); break;
        default: {
            struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)fd, 0, 0, 0 };
            r = sys_wait_many(&w, 1, now() + MS, 0);
        }
        }
        if (r > 0) __atomic_fetch_add(&moved, 1, __ATOMIC_RELAXED);
        else if (r == C2O_EBADF) __atomic_fetch_add(&met, 1, __ATOMIC_RELAXED);
        else if (r && r != C2O_EAGAIN && r != C2O_EPIPE && r != C2O_ECONNRESET && r != C2O_ENOTCONN &&
                 r != C2O_ENOTSOCK && r != C2O_ENOMEM)
            return (int)r;
    }
    return 0;
}
/* A worker with an old number may shut or read what has the number now, also
 * while it is being made: then another try. */
static void pair_among_them(long *c, long *s) {
    for (;;) {
        struct c2o_sockaddr a;
        long l = serve_on(0, 1);
        T(sys_sock_name(l, C2O_NAME_LOCAL, &a, sizeof a) == sizeof a, "name", 0);
        a = lo(a.port);
        *c = net_dial(&a, now() + 1000 * MS);
        *s = *c < 0 ? *c : sys_accept(l, 0, 0, C2O_MSG_DEADLINE, now() + 1000 * MS);
        sys_close(l);
        if (*s >= 0) return;
        if (*c >= 0) sys_close(*c);
    }
}
static int stress(void) {
    long t[12];
    int rounds = 0;
    for (int i = 0; i < SHARED; i += 2) pair(&shared[i], &shared[i + 1]);
    for (int i = 0; i < 12; i++) t[i] = start(worker, i + 1, i);
    /* Until enough has happened; how long that takes is up to the machine. */
    uint64_t t0 = now();
    for (; now() < t0 + 1500 * MS || ((moved < 1000 || rounds < 50) && now() < t0 + 10000 * MS); rounds++) {
        int i = rounds % (SHARED / 2) * 2;
        long c = shared[i], s = shared[i + 1];
        __atomic_store_n(&shared[i], -1, __ATOMIC_RELEASE);
        __atomic_store_n(&shared[i + 1], -1, __ATOMIC_RELEASE);
        T(!sys_close(c) && !sys_close(s), "close", rounds);
        pair_among_them(&c, &s);
        __atomic_store_n(&shared[i], c, __ATOMIC_RELEASE);
        __atomic_store_n(&shared[i + 1], s, __ATOMIC_RELEASE);
        if (rounds % 4 == 0) sys_sleep_ms(1);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < SHARED; i++) sys_close(shared[i]);
    for (int i = 0; i < 12; i++) {
        long r = join(t[i]);
        T(!r, "a worker", r);
    }
    print("c2o: user: tcptest: stress: ");
    print_num(rounds);
    print(" connections, ");
    print_num(moved);
    print(" calls moved text, ");
    print_num(met);
    print(" met a closed one\n");
    T(moved && met, "nothing happened", moved);
    OK("stress ok");
    return 0;
}

/* ---- limits ---- */
/* fd 3: how many it got goes there; it ends when fd 4 does. */
static int hold(void) {
    uint32_t n = 0;
    long fd;
    char b;
    while ((fd = sys_socket(C2O_AF_INET, C2O_SOCK_STREAM, 0, 0)) >= 0) n++;
    T(fd == C2O_EAGAIN || fd == C2O_EMFILE, "until there are no more", fd);
    T(sys_write(3, &n, 4) == 4 && sys_read(4, &b, 1) == 0, "holding them", n);
    return 0;
}
static int limits(unsigned long want) {
    int32_t count[2], go[2];
    long pid[8];
    uint32_t n, all = 0;
    int k = 0;
    T(!sys_pipe(count) && !sys_pipe(go), "pipes", 0);
    int32_t map[5] = { 0, 1, 2, count[1], go[0] };
    do {
        pid[k++] = start_as("hold", 1000, 0, map, 5);
        T(sys_read(count[0], &n, 4) == 4, "how many", 0);
        all += n;
    } while (n && k < 7);
    print("c2o: user: tcptest: one user has ");
    print_num(all);
    print(" connections\n");
    T(all == want, "a user's connections", all);
    pid[k++] = start_as("hold", 1001, 0, map, 5);
    T(sys_read(count[0], &n, 4) == 4 && n >= (want < 250 ? want : 250), "another user's", n);
    sys_close(go[0]);
    sys_close(go[1]);
    while (k) finish(pid[--k], "holders");
    long fd = serve_on(5400, 1);
    sys_close(fd);
    OK("limits ok");
    return 0;
}

/* 10 MiB: some connections, all of them full at once, and datagrams beside. */
static int small(void) {
    static long c[6], s[6];
    for (int i = 0; i < 6; i++) {
        pair(&c[i], &s[i]);
        send_text(c[i], (uint64_t)i, 4000);
    }
    for (int i = 0; i < 6; i++) stuff(c[i]);
    long u = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, 0, 0), r;
    struct c2o_sockaddr a = lo(5500);
    struct c2o_sockmsg m = { .buf = U64(text), .len = C2O_DGRAM_MAX, .addr = U64(&a), .addr_len = sizeof a };
    T(!sys_bind(u, &a, sizeof a) && (r = sys_send_batch(u, &m, 1, 0)) == 1, "the largest datagram", r);
    T((r = sys_read((int)u, in, sizeof in)) == C2O_DGRAM_MAX, "it arrived", r);
    sys_close(u);
    for (int i = 0; i < 6; i++) {
        read_text(s[i], (uint64_t)i, 4000);
        sys_close(c[i]);
        sys_close(s[i]);
    }
    pair(&c[0], &s[0]);
    long t = start(text_out, c[0], 0);
    read_text(s[0], 0, MUCH);
    at_end(s[0], "the end");
    T(!join(t), "the sender", 0);
    sys_close(c[0]);
    sys_close(s[0]);
    OK("small machine ok");
    return 0;
}

/* ---- the host ---- */
static uint64_t counter(const char *name) {
    static struct c2o_netcount c[160];
    long k = sys_net_config(C2O_NET_COUNTERS, c, sizeof c);
    for (long i = 0; i < k && i < 160; i++)
        if (is(c[i].name, name)) return c[i].value;
    fail(N, name, k);
}
static long ask(unsigned port, const char *command) {
    long fd = dial(gw(port));
    long r = net_write_all(fd, command, strlen(command));
    T(!r, command, r);
    return fd;
}
/* "word N\n" */
static const char *line(const char *word, uint64_t n) {
    static char b[64];
    char d[24];
    size_t k = strlen(word), i = 0;
    memcpy(b, word, k);
    b[k++] = ' ';
    do d[i++] = (char)('0' + n % 10); while (n /= 10);
    while (i) b[k++] = d[--i];
    b[k++] = '\n';
    b[k] = 0;
    return b;
}
/* n bytes to the host, which compares their SHA-256: the ns it took. */
static uint64_t up(unsigned port, uint64_t n) {
    char b[8] = { 0 };
    long fd = ask(port, line("sink", n)), r;
    uint64_t t = now();
    send_text(fd, 0, n);
    if (n >= 64u << 20) {                /* what held it back */
        struct c2o_tcpinfo i = info(fd);
        print("c2o: user: tcptest: rate: the host's window ");
        print_num(i.snd_wnd);
        print(", ours for the way ");
        print_num(i.cwnd);
        print(", under way ");
        print_num(i.unacked);
        print(", round trip ");
        print_num(i.rtt_us);
        print(" us\n");
    }
    T(!sys_shutdown(fd, C2O_SHUT_WR), "done", 0);
    r = recvd(fd, b, 7, C2O_MSG_DEADLINE, now() + 60000 * MS);
    t = now() - t;
    T(r == 2 && !memcmp(b, "ok", 2), "the host's SHA-256", r);
    sys_close(fd);
    return t;
}
static uint64_t down(unsigned port, uint64_t n) {
    long fd = ask(port, line("source", n));
    uint64_t t = now();
    read_text(fd, 0, n);
    at_end(fd, "the end");
    t = now() - t;
    sys_close(fd);
    return t;
}
static int host(unsigned port) {
    char b[64];
    long fd = ask(port, "echo\n"), r;
    for (int i = 0; i < 20; i++) {
        send_text(fd, (uint64_t)i * 777, 1 + (uint64_t)i * 700);
        read_text(fd, (uint64_t)i * 777, 1 + (uint64_t)i * 700);
    }
    T(!sys_shutdown(fd, C2O_SHUT_WR), "done", 0);
    at_end(fd, "the echo's end");
    sys_close(fd);
    /* the host ends it, in good order and not */
    fd = ask(port, "close\n");
    at_end(fd, "closed");
    sys_close(fd);
    fd = ask(port, "reset\n");
    r = recvd(fd, b, 1, C2O_MSG_DEADLINE, now() + 10000 * MS);
    T(r == C2O_ECONNRESET, "reset by the host", r);
    sys_close(fd);
    /* nobody there: neither at the port nor at the address */
    struct c2o_sockaddr a = gw(1);
    T((r = net_dial(&a, now() + 10000 * MS)) == C2O_ECONNREFUSED, "a port nobody has", r);
    a = net_v4(10, 0, 2, 77, 9);
    uint64_t t = now();
    T((r = net_dial(&a, now() + 100 * MS)) == C2O_EINPROGRESS && now() - t < 1500 * MS, "a deadline", r);
    T((r = net_dial(&a, EVER)) == C2O_EHOSTUNREACH, "nobody has the address", r);
    up(port, 5000000);
    down(port, 5000000);
    T(!counter("tcp_rx_bad") && !counter("tcp_rx_bad_checksum"), "clean segments", 0);
    OK("host ok");
    return 0;
}
static void speed(const char *what, uint64_t n, uint64_t ns) {
    print("c2o: user: tcptest: rate: ");
    print_num((long)(n >> 20));
    print(" MiB ");
    print(what);
    print(": ");
    print_num((long)(n * 8 / (ns / 1000)));
    print(" Mbit/s\n");
}
#define LOOP_BYTES ((uint64_t)256 << 20)
static int into(void *fd) {
    send_text((long)fd, 0, LOOP_BYTES);
    return (int)sys_shutdown((long)fd, C2O_SHUT_WR);
}
static int rate(unsigned port, unsigned long mib) {
    uint64_t n = (uint64_t)mib << 20, again = counter("tcp_retransmits");
    speed("to the host", n, up(port, n));
    speed("from the host", n, down(port, n));
    print("c2o: user: tcptest: ");
    print_num((long)(counter("tcp_retransmits") - again));
    print(" segments sent again\n");
    if (mib >= 64) {
        long c, s;
        pair(&c, &s);
        uint64_t t = now();
        long th = start(into, c, 0);
        read_text(s, 0, LOOP_BYTES);
        speed("over the loopback", LOOP_BYTES, now() - t);
        T(!join(th), "the sender", 0);
        sys_close(c);
        sys_close(s);
    }
    OK("rate ok");
    return 0;
}

/* The host's clients come through a port QEMU passes on, then "bye". */
static int clients(void) {
    long l = serve_on(7000, 64);
    OK("serving");
    long n = echo_server(l, 0);
    sys_close(l);
    print("c2o: user: tcptest: ");
    print_num(n);
    print(" clients\n");
    T(n >= 40, "clients", n);
    OK("clients ok");
    return 0;
}

/* ---- tcppeer.py ---- */
static int peer(void) {
    char b[64];
    long r;
    /* It says nothing to a SYN; and it refuses. */
    struct c2o_sockaddr a = gw(7010);
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_STREAM, 0, 0);
    uint64_t t = now();
    r = sys_connect_until(fd, &a, sizeof a, C2O_MSG_DEADLINE, now() + 1500 * MS);
    T(r == C2O_EINPROGRESS && info(fd).state == C2O_TCP_SYN_SENT && now() - t >= 1500 * MS, "no answer", r);
    T(info(fd).retries >= 1, "asked again", info(fd).retries);
    sys_close(fd);
    a = gw(7011);
    T((r = net_dial(&a, EVER)) == C2O_ECONNREFUSED, "refused", r);
    /* Its window is 0, a byte, large, smaller again; acknowledgements of what
     * never was; then it says whether it got the text. */
    fd = dial(gw(7012));
    send_text(fd, 0, 60000);
    T(!sys_shutdown(fd, C2O_SHUT_WR), "done", 0);
    r = recvd(fd, b, 2, C2O_MSG_DEADLINE, now() + 40000 * MS);
    T(r == 2 && !memcmp(b, "ok", 2), "window tricks", r);
    at_end(fd, "its end");
    sys_close(fd);
    /* Thousands of segments that aren't right between those that are. */
    fd = dial(gw(7013));
    T(sys_write((int)fd, "go", 2) == 2, "go", 0);
    read_text(fd, 0, 100000);
    at_end(fd, "after the junk");
    T(counter("tcp_rx_bad_checksum") && counter("tcp_rx_bad") && counter("tcp_out_of_window") &&
      counter("tcp_challenge"), "each kind was met", 0);
    sys_close(fd);
    /* One that never answers our text. */
    fd = dial(gw(7014));
    set(fd, C2O_SO_USER_TIMEOUT, 2000);
    T(sys_write((int)fd, "hello?", 6) == 6, "text", 0);
    r = recvd(fd, b, 1, C2O_MSG_DEADLINE, now() + 30000 * MS);
    T(r == C2O_ETIMEDOUT, "given up", r);
    sys_close(fd);
    /* SYNs without end for our port, and an honest client among them. */
    long l = serve_on(7000, 8);
    fd = dial(gw(7015));
    T(sys_write((int)fd, "flood", 5) == 5, "flood", 0);
    long s = sys_accept(l, 0, 0, C2O_MSG_DEADLINE, now() + 40000 * MS);
    T(s >= 0, "an honest client", s);
    r = recvd(s, b, 64, C2O_MSG_DEADLINE, now() + 20000 * MS);
    T(r == 6 && !memcmp(b, "honest", 6) && sys_write((int)s, b, 6) == 6, "what it says", r);
    at_end(s, "its end");
    T(counter("tcp_cookies_sent") > 500 && counter("tcp_cookies_ok") >= 1, "cookies", counter("tcp_cookies_ok"));
    sys_close(s);
    sys_close(l);
    sys_close(fd);
    /* And a reset while text is on its way. */
    fd = dial(gw(7016));
    uint64_t sent = 0;
    while ((r = sys_write((int)fd, text, C2O_IO_MAX)) > 0) sent += (uint64_t)r;
    T(r == C2O_ECONNRESET && sent, "reset", r);
    sys_close(fd);
    OK("peer ok");
    return 0;
}

/* ---- two C2Os ---- */
static int serve(void) {
    long l = serve_on(7000, 16);
    OK("serving");
    echo_server(l, 0);
    sys_close(l);
    OK("served");
    return 0;
}
static uint64_t talk_n;
static int sends(void *fd) {
    send_text((long)fd, 0, talk_n);
    return (int)sys_shutdown((long)fd, C2O_SHUT_WR);
}
static int talk(const char *addr, unsigned long kib) {
    struct c2o_sockaddr a;
    long fd = -1, t[4], c[4];
    T(!net_parse(addr, &a), "the address", 0);
    a.port = 7000;
    for (int i = 0; fd < 0; i++) {                       /* the other one is still booting */
        fd = net_dial(&a, now() + 3000 * MS);
        T(fd >= 0 || i < 60, "nobody serves", fd);
        if (fd < 0) sys_sleep_ms(200);
    }
    talk_n = (uint64_t)kib << 10;
    c[0] = fd;
    for (int i = 1; i < 4; i++) c[i] = dial(a);
    for (int i = 0; i < 4; i++) t[i] = start(sends, c[i], i);
    for (int i = 0; i < 4; i++) {
        read_text(c[i], 0, talk_n);
        at_end(c[i], "the echo's end");
        T(!join(t[i]), "a sender", i);
        sys_close(c[i]);
    }
    fd = dial(a);
    T(sys_write((int)fd, "bye", 3) == 3 && !sys_shutdown(fd, C2O_SHUT_WR) &&
      recvd(fd, in, 9, C2O_MSG_DEADLINE, now() + 20000 * MS) == 3, "bye", 0);
    at_end(fd, "the last end");
    sys_close(fd);
    /* The other machine closed the last connection and may still need our
     * answer to its end: ours, in TIME-WAIT, gives it again as long as this
     * machine is on. That is four tries, as TCP spaces them. */
    sys_sleep_ms(4000);
    print("c2o: user: tcptest: talk: ");
    print_num((long)counter("tcp_retransmits"));
    print(" segments sent again\n");
    OK("talk ok");
    return 0;
}

/* ---- nc and its long names between pipes (decision 038) ----
 * On a screen they clean what arrives; here not a byte may change. */
#define NC_BYTES (1u << 20)
static uint8_t nc_byte(uint32_t i) {               /* every value, what a terminal obeys, and line ends of both kinds */
    static const uint8_t odd[] = { 0, 0x1b, '[', '2', 'J', '\r', '\n', '\n', '\r', 0x9b, 0xff, 0xe2, 0x80, 0xae, 0x7f, 8 };
    return i % 512 < 256 ? (uint8_t)i : i % 512 < 272 ? odd[i % 512 - 256] : (uint8_t)(i * 31 + (i >> 9));
}
static int nc_send(void *arg) {
    static uint8_t b[16384];
    long fd = *(const long *)arg;
    for (uint32_t at = 0; at < NC_BYTES; at += sizeof b) {
        for (uint32_t i = 0; i < sizeof b; i++) b[i] = nc_byte(at + i);
        if (net_write_all(fd, b, sizeof b)) return 1;
    }
    return 0;
}
/* All of it comes out of `to` in order, while a thread puts it into `from`. */
static void nc_through(long from, long to, const char *what) {
    static uint8_t b[7001], stack[STK] __attribute__((aligned(16)));
    long t = thread_start(nc_send, &from, stack, sizeof stack, 0, 0, 0);
    T(t > 0, "a sender", t);
    sys_sleep_ms(200);                              /* so that every buffer on the way is full once */
    for (uint32_t at = 0; at < NC_BYTES;) {
        long r = sys_read((int)to, b, sizeof b);
        T(r > 0, what, r);
        for (long i = 0; i < r; i++) T(b[i] == nc_byte(at + (uint32_t)i), what, at + (uint32_t)i);
        at += (uint32_t)r;
    }
    uint32_t v = 1;
    T(sys_thread_join(t, &v, 0) == t && !v, what, v);
}
static int nc_raw(void) {
    static const struct { const char *path, *argv[6]; int serves; } how[] = {
        { "/bin/nc", { "nc", "127.0.0.1", "7100" }, 0 }, { "/bin/c2o", { "c2o", "net", "connect", "127.0.0.1", "7100" }, 0 },
        { "/bin/nc", { "nc", "-l", "7101" }, 1 }, { "/bin/c2o", { "c2o", "net", "listen", "7101" }, 1 },
    };
    for (size_t k = 0; k < sizeof how / sizeof how[0]; k++) {
        int32_t in[2], out[2];
        T(!sys_pipe(in) && !sys_pipe(out), "pipes", k);
        long l = how[k].serves ? -1 : serve_on(7100, 1), s = -1;
        char args[C2O_ARGS_MAX];
        long n = pack_args(how[k].argv, args, sizeof args);
        int32_t map[3] = { in[0], out[1], 2 };
        struct c2o_spawnx_fds q = { .x = { .path = U64(how[k].path), .path_len = strlen(how[k].path), .args = U64(args),
                                           .args_len = (uint64_t)n, .flags = C2O_SPAWNX_FDMAP }, .map = U64(map), .map_len = 3 };
        long pid = sys_spawnx(&q.x);
        T(pid > 0, "start it", pid);
        sys_close(in[0]);
        sys_close(out[1]);
        if (l >= 0) {
            s = sys_accept(l, 0, 0, 0, 0);
            sys_close(l);
        }
        struct c2o_sockaddr a = lo(7101);
        for (int i = 0; how[k].serves && i < 100 && (s = net_dial(&a, now() + 5000 * MS)) == C2O_ECONNREFUSED; i++) sys_sleep_ms(50);
        T(s >= 0, "a connection with it", s);
        nc_through(in[1], s, "pipe to connection");
        nc_through(s, out[0], "connection to pipe");
        sys_close(in[1]);                           /* the end goes through as well, each way */
        char c;
        T(!sys_read((int)s, &c, 1), "its end", k);
        sys_close(s);
        T(!sys_read(out[0], &c, 1), "the pipe's end", k);
        int st = -1;
        T(sys_wait(pid, &st, 0) == pid && !st, "how it ended", st);
        sys_close(out[0]);
    }
    OK("nc between pipes ok");
    return 0;
}

int main(int argc, char **argv) {
    const char *w = argc > 1 ? argv[1] : "tcp-local", *s = argc > 2 ? argv[2] : "0", *s2 = argc > 3 ? argv[3] : "0";
    unsigned long n = 0, m = 0;
    make_text();
    if (net_number(&s2, 1000000, &m)) return 2;
    if (is(w, "tcp-talk")) return talk(s, m);
    if (net_number(&s, 65535, &n)) return 2;
    if (is(w, "tcp-local")) return local();
    if (is(w, "child")) return child();
    if (is(w, "dies")) return dies();
    if (is(w, "bob")) return bob();
    if (is(w, "hold")) return hold();
    if (is(w, "tcp-stress")) return stress();
    if (is(w, "tcp-limits")) return limits(n);
    if (is(w, "tcp-small")) return small();
    if (is(w, "tcp-host")) return host((unsigned)n);
    if (is(w, "tcp-rate")) return rate((unsigned)n, m);
    if (is(w, "tcp-clients")) return clients();
    if (is(w, "tcp-peer")) return peer();
    if (is(w, "tcp-serve")) return serve();
    if (is(w, "tcp-nc")) return nc_raw();
    print("tcptest: see user/tcptest.c for its words\n");
    return 2;
}
