/* The kernel's socket calls on streams (N2b, decision 037), the real files on
 * the host (sock_env.h): what each call says, waiting and what ends it,
 * descriptors that go and come, limits, and threads at random. Our own code. */
#include "sock_env.h"
#include "../../../kernel/net/core/tcp_int.h"
#include "../../../kernel/net/sock_int.h"

static struct prog ga, gb;
static struct process *A, *B;
#define ANY ~0ull

static struct c2o_sockaddr at(unsigned a, unsigned b, unsigned c, unsigned d, unsigned port)
{
    return (struct c2o_sockaddr){ .family = C2O_AF_INET, .port = (uint16_t)port,
                                  .addr = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d } };
}
static struct c2o_sockaddr lo(unsigned port) { return at(127, 0, 0, 1, port); }
static long tcp(struct process *p) { return sock_create(p, C2O_AF_INET, C2O_SOCK_STREAM, 0, 0); }
static long udp(struct process *p) { return sock_create(p, C2O_AF_INET, C2O_SOCK_DGRAM, 0, 0); }
static long bind_to(struct process *p, long fd, struct c2o_sockaddr a) { return sock_bind(p, fd, U(&a), sizeof(a)); }
static long conn(struct process *p, long fd, struct c2o_sockaddr a, uint64_t flags, uint64_t deadline)
{
    return sock_connect(p, fd, U(&a), sizeof(a), flags, deadline);
}
static long server(struct process *p, unsigned port, int backlog)
{
    long fd = tcp(p);
    CHECK(fd >= 0 && bind_to(p, fd, at(0, 0, 0, 0, port)) == 0 && sock_listen(p, fd, (uint64_t)backlog, 0) == 0);
    return fd;
}
static long acc(struct process *p, long fd) { return sock_accept(p, fd, 0, 0, 0, 0); }
/* A connection: its two ends, the first the caller's. */
static void pair(struct process *p, long *c, long *s)
{
    long l = server(p, 0, 1);
    struct c2o_sockaddr a;
    CHECK(sock_name(p, l, C2O_NAME_LOCAL, U(&a), sizeof(a)) == sizeof(a) && a.port);
    a.addr[0] = 127;
    a.addr[3] = 1;
    *c = tcp(p);
    CHECK(conn(p, *c, a, 0, 0) == 0);
    *s = acc(p, l);
    CHECK(*c >= 0 && *s >= 0);
    CHECK(p_close(p, l) == 0);
}
static long set(struct process *p, long fd, unsigned opt, uint32_t v) { return sock_opt(p, fd, opt, U(&v), 4, 1); }
static long get(struct process *p, long fd, unsigned opt)
{
    uint32_t v = 0;
    long r = sock_opt(p, fd, opt, U(&v), 4, 0);
    return r == 4 ? (long)v : r;
}
static struct c2o_tcpinfo info(struct process *p, long fd)
{
    struct c2o_tcpinfo i;
    CHECK(sock_opt(p, fd, C2O_SO_INFO, U(&i), sizeof(i), 0) == sizeof(i));
    return i;
}
static long last_error(struct process *p, long fd)
{
    struct c2o_sockerr e;
    CHECK(sock_opt(p, fd, C2O_SO_ERROR, U(&e), sizeof(e), 0) == sizeof(e));
    return e.error;
}
static long send1(struct process *p, long fd, const void *b, size_t n, uint64_t flags, uint64_t deadline)
{
    struct c2o_sockmsg m = { .buf = U(b), .len = n };
    long r = sock_send_batch(p, fd, U(&m), 1, flags, deadline);
    return r == 1 ? (long)m.done : r;
}
static long recv1(struct process *p, long fd, void *b, size_t n, uint64_t flags, uint64_t deadline)
{
    struct c2o_sockmsg m = { .buf = U(b), .len = n };
    long r = sock_recv_batch(p, fd, U(&m), 1, flags, deadline);
    return r == 1 ? (long)m.done : r;
}

/* ---- threads that make one call ---- */
enum { C_READ, C_WRITE, C_ACCEPT, C_CONNECT, C_RECV };
struct job {
    pthread_t t;
    struct process *p;
    int what;
    long fd, r;
    void *b;
    size_t n;
    struct c2o_sockaddr a;
    uint64_t flags, deadline;
    struct sig sig;
};
static void *work(void *arg)
{
    struct job *j = arg;
    my_sig = &j->sig;
    switch (j->what) {
    case C_READ: j->r = p_read(j->p, j->fd, j->b, j->n); break;
    case C_WRITE: j->r = p_write(j->p, j->fd, j->b, j->n); break;
    case C_ACCEPT: j->r = sock_accept(j->p, j->fd, 0, 0, j->flags, j->deadline); break;
    case C_CONNECT: j->r = conn(j->p, j->fd, j->a, j->flags, j->deadline); break;
    default: j->r = recv1(j->p, j->fd, j->b, j->n, j->flags, j->deadline);
    }
    return NULL;
}
static void begin(struct job *j) { pthread_create(&j->t, NULL, work, j); }
static long end(struct job *j)
{
    pthread_join(j->t, NULL);
    return j->r;
}

static uint8_t big[300000], back[300000];
/* Sends until nothing goes for a while (longer than an ACK may wait): how much. */
static long stuff(struct process *p, long fd)
{
    long k = 0, n;
    while ((n = send1(p, fd, big, 65536, C2O_MSG_DEADLINE, clock_monotonic_ns() + 80 * MS)) > 0)
        k += n;
    CHECK(n == C2O_EAGAIN && !(p_ready(p, fd) & C2O_WAIT_WRITE));
    return k;
}
static void fill(uint8_t *b, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++)
        b[i] = (uint8_t)((i + seed) * 13 + (i >> 8));
}

/* ---- what each call says ---- */
static void refusals(void)
{
    struct c2o_sockaddr a = lo(4000), x;
    CHECK(sock_create(A, C2O_AF_INET, C2O_SOCK_STREAM, C2O_PROTO_UDP, 0) == C2O_EPROTONOSUPPORT);
    CHECK(sock_create(A, C2O_AF_INET, C2O_SOCK_STREAM, C2O_PROTO_ICMP, 0) == C2O_EPROTONOSUPPORT);
    CHECK(sock_create(A, C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_TCP, 0) == C2O_EPROTONOSUPPORT);
    CHECK(sock_create(A, C2O_AF_INET, 3, 0, 0) == C2O_EPROTONOSUPPORT);
    CHECK(sock_create(A, C2O_AF_INET6, C2O_SOCK_STREAM, 0, 0) == C2O_EAFNOSUPPORT);
    CHECK(sock_create(A, C2O_AF_INET, C2O_SOCK_STREAM, 0, 2) == C2O_EINVAL);
    long t = sock_create(A, C2O_AF_INET, C2O_SOCK_STREAM, C2O_PROTO_TCP, 0), u = udp(A);
    CHECK(t >= 0 && u >= 0);
    /* never connected: every call fails at once, and wait_many says so */
    char b[8];
    CHECK(p_ready(A, t) == (C2O_WAIT_READ | C2O_WAIT_WRITE | C2O_WAIT_HUP));
    CHECK(p_read(A, t, b, 1) == C2O_ENOTCONN && p_write(A, t, b, 1) == C2O_ENOTCONN);
    CHECK(sock_shutdown(A, t, C2O_SHUT_WR) == C2O_ENOTCONN);
    CHECK(acc(A, t) == C2O_EINVAL);
    CHECK(sock_name(A, t, C2O_NAME_PEER, U(&x), sizeof(x)) == C2O_ENOTCONN);
    CHECK(sock_name(A, t, C2O_NAME_LOCAL, U(&x), sizeof(x)) == sizeof(x) && x.port == 0);
    /* calls that only streams have */
    CHECK(sock_listen(A, u, 1, 0) == C2O_EINVAL && acc(A, u) == C2O_EINVAL && sock_shutdown(A, u, 1) == C2O_EINVAL);
    CHECK(sock_listen(A, 30, 1, 0) == C2O_EBADF && acc(A, 30) == C2O_EBADF && sock_shutdown(A, 30, 1) == C2O_EBADF);
    CHECK(recv1(A, u, b, 1, C2O_MSG_PEEK | C2O_MSG_DONTWAIT, 0) == C2O_EINVAL);
    CHECK(send1(A, u, b, 1, C2O_MSG_MORE, 0) == C2O_EINVAL);
    CHECK(get(A, u, C2O_SO_NODELAY) == C2O_EINVAL && set(A, u, C2O_SO_NODELAY, 1) == C2O_EINVAL);
    CHECK(sock_opt(A, u, C2O_SO_INFO, U(big), 64, 0) == C2O_EINVAL);
    /* flags */
    CHECK(conn(A, t, a, C2O_MSG_PEEK, 0) == C2O_EINVAL && sock_listen(A, t, 1, 1) == C2O_EINVAL);
    CHECK(sock_accept(A, t, 0, 0, 2, 0) == C2O_EINVAL && sock_accept(A, t, 8, 32, 0, 0) == C2O_EFAULT);
    CHECK(send1(A, t, b, 1, C2O_MSG_PEEK, 0) == C2O_EINVAL && recv1(A, t, b, 1, C2O_MSG_MORE, 0) == C2O_EINVAL);
    CHECK(sock_shutdown(A, t, 0) == C2O_EINVAL && sock_shutdown(A, t, 5) == C2O_EINVAL
          && sock_shutdown(A, t, 8) == C2O_EINVAL && sock_shutdown(A, t, 1ull << 32) == C2O_EINVAL
          && sock_shutdown(A, t, 1ull << 32 | 1) == C2O_EINVAL);
    /* addresses */
    CHECK(sock_connect(A, t, U(&a), 31, 0, 0) == C2O_EINVAL && sock_connect(A, t, 8, 32, 0, 0) == C2O_EFAULT);
    CHECK(conn(A, t, lo(0), 0, 0) == C2O_EINVAL && conn(A, t, at(0, 0, 0, 0, 5), 0, 0) == C2O_EINVAL);
    CHECK(conn(A, t, at(192, 0, 2, 1, 5), 0, 0) == C2O_ENETUNREACH);
    CHECK(conn(A, t, at(10, 0, 0, 255, 5), 0, 0) == C2O_EACCES);
    CHECK(bind_to(A, t, at(10, 9, 9, 9, 4000)) == C2O_EADDRNOTAVAIL);
    /* ports under 1024 are NET_ADMIN's */
    CHECK(bind_to(B, tcp(B), at(0, 0, 0, 0, 1023)) == C2O_EPRIV && bind_to(B, 0, at(0, 0, 0, 0, 1024)) == 0);
    CHECK(bind_to(A, t, at(0, 0, 0, 0, 80)) == 0);
    long v = tcp(A);
    CHECK(bind_to(A, v, at(0, 0, 0, 0, 80)) == C2O_EADDRINUSE);
    p_end(A);
    p_end(B);
}

static void options(void)
{
    static const struct { unsigned opt; uint32_t usual, good, bad; } o[] = {
        { C2O_SO_NONBLOCK, 0, 1, 2 }, { C2O_SO_TTL, 64, 3, 256 }, { C2O_SO_IFINDEX, 0, 2, 0 },
        { C2O_SO_NODELAY, 0, 1, 2 }, { C2O_SO_KEEPALIVE, 0, 1, 2 }, { C2O_SO_KEEPIDLE, 7200, 9, 0 },
        { C2O_SO_KEEPINTVL, 75, 8, 0 }, { C2O_SO_KEEPCNT, 9, 7, 256 }, { C2O_SO_USER_TIMEOUT, 300000, 100, ~0u },
        { C2O_SO_SNDBUF, 0, 9000, 0 }, { C2O_SO_RCVBUF, 0, 10000, 0 },
    };
    enum { N = sizeof(o) / sizeof(o[0]) };
    long t = tcp(A), r;
    for (int i = 0; i < N; i++) {
        r = get(A, t, o[i].opt);
        CHECK(o[i].opt == C2O_SO_SNDBUF || o[i].opt == C2O_SO_RCVBUF ? r > 10000 : r == (long)o[i].usual);
        if (o[i].bad)
            CHECK(set(A, t, o[i].opt, o[i].bad) == C2O_EINVAL && get(A, t, o[i].opt) == r);
        CHECK(set(A, t, o[i].opt, o[i].good) == 0);
    }
    for (int i = 0; i < N; i++)
        CHECK(get(A, t, o[i].opt) == (long)o[i].good);
    CHECK(set(A, t, C2O_SO_IFINDEX, 9) == C2O_ENODEV && set(A, t, C2O_SO_IFINDEX, 258) == C2O_ENODEV);
    CHECK(get(A, t, C2O_SO_REUSEADDR) == 1 && set(A, t, C2O_SO_REUSEADDR, 0) == 0 && set(A, t, C2O_SO_REUSEADDR, 1) == 0
          && set(A, t, C2O_SO_REUSEADDR, 2) == C2O_EINVAL && get(A, t, C2O_SO_REUSEADDR) == 1);
    CHECK(get(A, t, C2O_SO_BROADCAST) == C2O_EINVAL && set(A, t, C2O_SO_BROADCAST, 1) == C2O_EINVAL);
    CHECK(get(A, t, 0) == C2O_EINVAL && set(A, t, 0, 0) == C2O_EINVAL);
    CHECK(get(A, t, C2O_SO_INFO + 1) == C2O_EINVAL && set(A, t, C2O_SO_INFO + 1, 0) == C2O_EINVAL);
    CHECK(set(A, t, C2O_SO_INFO, 0) == C2O_EINVAL && set(A, t, C2O_SO_ERROR, 0) == C2O_EINVAL);
    uint64_t w = 0;
    CHECK(sock_opt(A, t, C2O_SO_NODELAY, U(&w), 8, 0) == C2O_EINVAL);
    /* a structure that grew: what fits, and its real size */
    struct c2o_tcpinfo i;
    memset(&i, 0xee, sizeof(i));
    CHECK(sock_opt(A, t, C2O_SO_INFO, U(&i), 4, 0) == sizeof(i) && i.state == C2O_TCP_CLOSED && i.error == (int32_t)0xeeeeeeee);
    CHECK(sock_opt(A, t, C2O_SO_INFO, 8, 4, 0) == C2O_EFAULT && sock_opt(A, t, C2O_SO_INFO, 0, 0, 0) == sizeof(i));
    p_close(A, t);
    /* a listener's options are its connections' */
    long l = tcp(A), c = tcp(A), s;
    struct c2o_sockaddr n = { 0 }, m;
    CHECK(set(A, l, C2O_SO_NODELAY, 1) == 0 && set(A, l, C2O_SO_SNDBUF, 5000) == 0 && set(A, l, C2O_SO_NONBLOCK, 1) == 0);
    CHECK(bind_to(A, l, lo(4100)) == 0 && sock_listen(A, l, 5, 0) == 0);
    CHECK(acc(A, l) == C2O_EAGAIN && p_ready(A, l) == 0);
    CHECK(info(A, l).state == C2O_TCP_LISTEN);
    CHECK(conn(A, c, lo(4100), 0, 0) == 0 && p_ready(A, l) == C2O_WAIT_READ && info(A, l).waiting == 1);
    s = sock_accept(A, l, U(&n), sizeof(n), 0, 0);
    CHECK(s >= 0 && get(A, s, C2O_SO_NODELAY) == 1 && get(A, s, C2O_SO_SNDBUF) == 5000);
    CHECK(get(A, s, C2O_SO_NONBLOCK) == 0);
    CHECK(sock_name(A, c, C2O_NAME_LOCAL, U(&m), sizeof(m)) == 32 && !memcmp(&m, &n, sizeof(m)) && n.addr[0] == 127);
    CHECK(sock_name(A, c, C2O_NAME_PEER, U(&m), sizeof(m)) == 32 && m.port == 4100);
    CHECK(sock_name(A, s, C2O_NAME_LOCAL, U(&m), sizeof(m)) == 32 && m.port == 4100);
    CHECK(info(A, c).state == C2O_TCP_ESTABLISHED && info(A, c).mss > 1000 && (info(A, c).flags & 3) == 3);
    /* one that is non-blocking from the start, its address cut short */
    long d = tcp(A);
    CHECK(conn(A, d, lo(4100), 0, 0) == 0);
    memset(&n, 0xee, sizeof(n));
    long s2 = sock_accept(A, l, U(&n), 2, C2O_SOCK_NONBLOCK, 0);
    CHECK(s2 >= 0 && get(A, s2, C2O_SO_NONBLOCK) == 1 && n.family == C2O_AF_INET && n.port == 0xeeee);
    CHECK(p_read(A, s2, big, 1) == C2O_EAGAIN && p_ready(A, s2) == C2O_WAIT_WRITE);
    struct c2o_stat st = { 0 };
    struct file *f = fd_get(&A->fds, s2);
    f->v->ops->stat(f->v, &st);
    vfs_close(f);
    CHECK(st.type == C2O_T_SOCKET && st.ino);
    p_end(A);
}

/* ---- connecting ---- */
static void connecting(void)
{
    struct c2o_sockaddr nobody = at(10, 0, 0, 77, 5);       /* a cable to nowhere: 3 s of questions */
    long c = tcp(A);
    CHECK(conn(A, c, lo(4999), 0, 0) == C2O_ECONNREFUSED);
    CHECK(conn(A, c, lo(4999), 0, 0) == C2O_EINVAL);        /* one socket, one connection */
    CHECK(p_close(A, c) == 0);
    /* non-blocking: refused, told once */
    c = sock_create(A, C2O_AF_INET, C2O_SOCK_STREAM, 0, C2O_SOCK_NONBLOCK);
    CHECK(conn(A, c, lo(4999), 0, 0) == C2O_EINPROGRESS);
    CHECK(p_ready(A, c) == (C2O_WAIT_READ | C2O_WAIT_WRITE | C2O_WAIT_HUP) && info(A, c).error == C2O_ECONNREFUSED);
    struct c2o_sockerr e;
    CHECK(sock_opt(A, c, C2O_SO_ERROR, U(&e), sizeof(e), 0) == 40 && e.error == C2O_ECONNREFUSED && e.dst.port == 4999);
    CHECK(last_error(A, c) == 0 && info(A, c).error == 0);
    p_close(A, c);
    /* and connected */
    long l = server(A, 4200, 4);
    c = tcp(A);
    CHECK(conn(A, c, lo(4200), C2O_MSG_DONTWAIT, 0) == C2O_EINPROGRESS);
    CHECK(p_ready(A, c) == C2O_WAIT_WRITE && last_error(A, c) == 0 && conn(A, c, lo(4200), 0, 0) == 0);
    p_close(A, c);
    /* under way: DONTWAIT and other addresses are refused, a deadline passes,
     * the same call again goes on waiting */
    c = tcp(A);
    uint64_t t0 = clock_monotonic_ns();
    CHECK(conn(A, c, nobody, C2O_MSG_DEADLINE, t0 + 30 * MS) == C2O_EINPROGRESS);
    CHECK(clock_monotonic_ns() >= t0 + 30 * MS && info(A, c).state == C2O_TCP_SYN_SENT && p_ready(A, c) == 0);
    CHECK(conn(A, c, nobody, C2O_MSG_DONTWAIT, 0) == C2O_EALREADY);
    CHECK(conn(A, c, at(10, 0, 0, 78, 5), 0, 0) == C2O_EALREADY && conn(A, c, at(10, 0, 0, 77, 6), 0, 0) == C2O_EALREADY);
    CHECK(conn(A, c, nobody, C2O_MSG_DEADLINE, 0) == C2O_EALREADY);
    CHECK(conn(A, c, nobody, C2O_MSG_DEADLINE, clock_monotonic_ns() + 10 * MS) == C2O_EINPROGRESS);
    CHECK(p_write(A, c, "x", 0) == 0 && send1(A, c, "x", 1, C2O_MSG_DONTWAIT, 0) == C2O_EAGAIN);
    struct job j = { .p = A, .what = C_CONNECT, .fd = c, .a = nobody };
    begin(&j);
    until_asleep(1);
    interrupt(&j.sig);
    CHECK(end(&j) == C2O_EINTR);
    j.sig.on = 0;
    begin(&j);
    until_asleep(1);
    CHECK(end(&j) == C2O_EHOSTUNREACH);
    CHECK(clock_monotonic_ns() - t0 > 2000 * MS);
    p_close(A, c);
    /* closed under it; aborted under it */
    for (int k = 0; k < 2; k++) {
        c = tcp(A);
        j = (struct job){ .p = A, .what = C_CONNECT, .fd = c, .a = nobody };
        begin(&j);
        until_asleep(1);
        CHECK((k ? sock_shutdown(A, c, C2O_SHUT_ABORT) : p_close(A, c)) == 0);
        CHECK(end(&j) == (k ? C2O_ECONNRESET : C2O_EBADF));
    }
    /* two that wait for one connection: one is told why it failed, the other
     * that it did */
    struct job two[2];
    c = tcp(A);
    for (int i = 0; i < 2; i++) {
        two[i] = (struct job){ .p = A, .what = C_CONNECT, .fd = c, .a = nobody };
        begin(&two[i]);
        until_asleep(i + 1);
    }
    long r0 = end(&two[0]), r1 = end(&two[1]);
    CHECK((r0 == C2O_EHOSTUNREACH && r1 == C2O_ENOTCONN) || (r1 == C2O_EHOSTUNREACH && r0 == C2O_ENOTCONN));
    (void)l;
    p_end(A);
}

/* Whatever may set a nearer deadline tells the net thread, which sleeps until
 * the one it knows. */
static int kicked(void) { return __atomic_exchange_n(&kicks, 0, __ATOMIC_RELAXED) > 0; }
static void deadlines_told(void)
{
    long l = server(A, 4250, 2), c = tcp(A), s;
    char b[4];
    kicked();
    CHECK(conn(A, c, lo(4250), 0, 0) == 0 && kicked());
    s = acc(A, l);
    kicked();
    CHECK(p_write(A, c, "abc", 3) == 3 && kicked() && p_read(A, s, b, 4) == 3 && kicked());
    CHECK(set(A, c, C2O_SO_KEEPALIVE, 1) == 0 && kicked() && sock_shutdown(A, c, C2O_SHUT_WR) == 0 && kicked());
    p_close(A, s);
    CHECK(kicked());
    p_end(A);
}

/* ---- text ---- */
static void text(void)
{
    long c, s;
    char b[64];
    pair(A, &c, &s);
    CHECK(set(A, c, C2O_SO_NODELAY, 1) == 0);
    CHECK(p_write(A, c, "hello", 5) == 5 && p_ready(A, s) == (C2O_WAIT_READ | C2O_WAIT_WRITE));
    CHECK(info(A, s).unread == 5);
    CHECK(recv1(A, s, b, 3, C2O_MSG_PEEK, 0) == 3 && recv1(A, s, b, 64, C2O_MSG_PEEK, 0) == 5 && !memcmp(b, "hello", 5));
    CHECK(p_read(A, s, b, 2) == 2 && !memcmp(b, "he", 2) && p_read(A, s, b, 64) == 3 && !memcmp(b, "llo", 3));
    CHECK(recv1(A, s, b, 0, C2O_MSG_DONTWAIT, 0) == 0);     /* no room asks nothing */
    CHECK(recv1(A, s, b, 64, C2O_MSG_DONTWAIT, 0) == C2O_EAGAIN && p_read(A, s, b, 0) == 0);
    /* a deadline: DONTWAIT's answer, not before */
    uint64_t t0 = clock_monotonic_ns();
    CHECK(recv1(A, s, b, 64, C2O_MSG_DEADLINE, t0 + 25 * MS) == C2O_EAGAIN && clock_monotonic_ns() >= t0 + 25 * MS);
    CHECK(recv1(A, s, b, 64, C2O_MSG_DEADLINE, 0) == C2O_EAGAIN);
    struct job j = { .p = A, .what = C_RECV, .fd = s, .b = b, .n = 64, .flags = C2O_MSG_DEADLINE, .deadline = ANY };
    begin(&j);
    until_asleep(1);
    CHECK(p_write(A, c, "late", 4) == 4 && end(&j) == 4);
    /* pieces */
    char x[4][4];
    struct c2o_sockmsg m[4] = { { .buf = U("ab"), .len = 2 }, { .buf = U(""), .len = 0 }, { .buf = U("cde"), .len = 3 },
                                { .buf = U("f"), .len = 1 } };
    CHECK(sock_send_batch(A, c, U(m), 4, 0, 0) == 4 && m[0].done == 2 && m[1].done == 0 && m[2].done == 3 && m[3].done == 1);
    for (int i = 0; i < 4; i++)
        m[i] = (struct c2o_sockmsg){ .buf = U(x[i]), .len = 4, .done = 9, .full = 9, .flags = 9, .addr_len = 9 };
    m[1].len = 0;
    CHECK(sock_recv_batch(A, s, U(m), 4, 0, 0) == 3 && m[0].done == 4 && m[1].done == 0 && m[2].done == 2 && m[2].full == 2);
    CHECK(!memcmp(x[0], "abcd", 4) && !memcmp(x[2], "ef", 2) && !m[2].flags && !m[2].addr_len && m[3].done == 9);
    CHECK(sock_recv_batch(A, s, U(m), 4, C2O_MSG_DONTWAIT, 0) == C2O_EAGAIN);
    /* what is wrong with a message */
    m[0] = m[1] = (struct c2o_sockmsg){ .buf = U("ab"), .len = 2 };
    struct c2o_sockaddr a = lo(1);
    m[1].addr = U(&a);
    m[1].addr_len = 32;
    CHECK(sock_send_batch(A, c, U(m), 2, 0, 0) == 1 && sock_send_batch(A, c, U(m + 1), 1, 0, 0) == C2O_EINVAL);
    CHECK(info(A, c).unsent == 0);              /* the first is not kept back for the one that failed */
    CHECK(p_read(A, s, b, 64) == 2);
    /* "more": a short segment waits, until there is more or not */
    CHECK(send1(A, c, "one ", 4, C2O_MSG_MORE, 0) == 4 && info(A, c).unsent == 4 && p_ready(A, s) == C2O_WAIT_WRITE);
    CHECK(send1(A, c, "two", 3, 0, 0) == 3 && p_read(A, s, b, 64) == 7 && !memcmp(b, "one two", 7));
    /* bad memory takes nothing, or what came before it */
    CHECK(p_write(A, c, (void *)8, 4) == C2O_EFAULT);
    fill(big, 20000, 1);
    hole.at = U(big) + 10000;
    hole.n = 1;
    hole.late = 1;
    long r = p_write(A, c, big, 20000);
    CHECK(r > 0 && r <= 10000 && p_write(A, c, big + 10000, 5) == C2O_EFAULT);
    CHECK(info(A, c).unsent == 0);
    /* a piece that is cut is the last, though the next one could go */
    long c2, s2;
    pair(A, &c2, &s2);
    m[0] = (struct c2o_sockmsg){ .buf = U(big), .len = 20000 };
    m[1] = (struct c2o_sockmsg){ .buf = U(big), .len = 10 };
    CHECK(sock_send_batch(A, c2, U(m), 2, 0, 0) == 1 && m[0].done > 0 && m[0].done <= 10000);
    p_close(A, c2);
    p_close(A, s2);
    hole.at = U(back) + 5000;
    long g = p_read(A, s, back, 20000);
    CHECK(g > 0 && g <= 5000);
    CHECK(p_read(A, s, back + 5000, 100) == C2O_EFAULT);
    hole.late = 0;
    m[0] = (struct c2o_sockmsg){ .buf = U(back), .len = 100 };
    m[1] = (struct c2o_sockmsg){ .buf = U(back) + 4990, .len = 100 };
    CHECK(sock_recv_batch(A, s, U(m), 2, 0, 0) == C2O_EFAULT);
    hole.n = 0;
    CHECK(g + p_read(A, s, back + g, 30000) == r && !memcmp(big, back, (size_t)r));
    heap_fails = 1;
    CHECK(recv1(A, s, b, 1, C2O_MSG_DONTWAIT, 0) == C2O_ENOMEM);
    p_end(A);
}

/* More than any buffer holds, through a small one, in odd pieces. */
static void a_lot(void)
{
    long c, s;
    pair(A, &c, &s);
    CHECK(set(A, c, C2O_SO_SNDBUF, 20000) == 0);
    fill(big, sizeof(big), 7);
    memset(back, 0, sizeof(back));
    for (size_t sent = 0; sent < sizeof(big); sent += 60000) {
        struct job j = { .p = A, .what = C_WRITE, .fd = c, .b = big + sent, .n = 60000 };
        begin(&j);
        size_t got = 0;
        static uint8_t y[3][20001];
        while (got < 60000) {
            struct c2o_sockmsg m[3];
            for (int i = 0; i < 3; i++)
                m[i] = (struct c2o_sockmsg){ .buf = U(y[i]), .len = (uint64_t)(1 + (got * 7 + (size_t)i * 991) % 20000) };
            long n = sock_recv_batch(A, s, U(m), 3, 0, 0);
            CHECK(n > 0);
            for (long i = 0; i < n; i++) {
                CHECK(m[i].done == m[i].len || i == n - 1);
                CHECK(sent + got + m[i].done <= sizeof(back));
                memcpy(back + sent + got, y[i], m[i].done);
                got += m[i].done;
            }
        }
        CHECK(end(&j) == 60000);
    }
    CHECK(!memcmp(big, back, sizeof(big)));
    /* Nobody reads: DONTWAIT and a deadline give what went, then EAGAIN; a
     * signal the same. */
    long n = send1(A, c, big, 65536, C2O_MSG_DONTWAIT, 0);
    CHECK(n > 0 && n <= 65536 && stuff(A, c) > 20000);
    CHECK(send1(A, c, big, 1, C2O_MSG_DONTWAIT, 0) == C2O_EAGAIN);
    /* one read gives all of 64 KiB, and no batch more than that */
    CHECK(info(A, s).unread > 2 * 65536 + 100 && p_read(A, s, back, 100) == 100);
    CHECK(p_read(A, s, back, 65536) == 65536);
    struct c2o_sockmsg q[2] = { { .buf = U(back), .len = 60000 }, { .buf = U(back) + 60000, .len = 60000 } };
    CHECK(sock_recv_batch(A, s, U(q), 2, 0, 0) == 2 && q[0].done == 60000 && q[1].done == 5536);
    stuff(A, c);
    struct job j = { .p = A, .what = C_WRITE, .fd = c, .b = big, .n = 10 };
    begin(&j);
    until_asleep(1);
    interrupt(&j.sig);
    CHECK(end(&j) == C2O_EINTR);
    /* interrupted in the middle: the count of what went */
    CHECK(p_read(A, s, back, 30000) == 30000);
    for (int i = 0; i < 2000 && !(p_ready(A, c) & C2O_WAIT_WRITE); i++)
        nanosleep(&(struct timespec){ 0, 1000000 }, NULL);
    j = (struct job){ .p = A, .what = C_WRITE, .fd = c, .b = big, .n = 65536 };
    begin(&j);
    until_asleep(1);
    interrupt(&j.sig);
    n = end(&j);
    CHECK(n > 0 && n < 65536);
    p_end(A);
}

static uint64_t segments(void)
{
    struct net_tcp_stats st;
    net_tcp_stats_get(stack, &st);
    return st.tx;
}

/* What one call sends goes in as few segments as it can, and what a batch had
 * no room for is cut at the end, not in the middle. */
static void in_one_go(void)
{
    long c, s, n;
    pair(A, &c, &s);
    CHECK(set(A, c, C2O_SO_NODELAY, 1) == 0);
    fill(big, sizeof(big), 9);
    for (int i = 0; i < 6; i++)         /* the way is open for more than a few segments */
        CHECK(p_write(A, c, big, 60000) == 60000 && p_read(A, s, back, 65536) > 0);
    while (recv1(A, s, back, 65536, C2O_MSG_DEADLINE, clock_monotonic_ns() + 80 * MS) > 0)
        ;
    struct c2o_sockmsg m[3];
    uint64_t two = 99, long1 = 99;      /* the best of five: an ACK that was put off may come between */
    for (int i = 0; i < 5; i++) {
        m[0] = (struct c2o_sockmsg){ .buf = U(big), .len = 1000 };
        m[1] = (struct c2o_sockmsg){ .buf = U(big) + 1000, .len = 1000 };
        uint64_t was = segments();
        CHECK(sock_send_batch(A, c, U(m), 2, 0, 0) == 2);
        uint64_t k = segments() - was;
        two = k < two ? k : two;
        CHECK(p_read(A, s, back, 65536) == 2000 && !memcmp(big, back, 2000));
        nanosleep(&(struct timespec){ 0, 60000000 }, NULL);
        was = segments();
        CHECK(p_write(A, c, big, 33000) == 33000);
        k = segments() - was;
        long1 = k < long1 ? k : long1;
        for (size_t got = 0; got < 33000; got += (size_t)n)
            CHECK((n = p_read(A, s, back, 65536)) > 0);
        nanosleep(&(struct timespec){ 0, 60000000 }, NULL);
    }
    CHECK(two == 1);
    CHECK(long1 <= 4);                  /* three, and an answer to the first two */
    /* lengths whose sum says nothing */
    m[0].len = m[1].len = 1ull << 63;
    m[0].buf = m[1].buf = U(back);
    CHECK(p_write(A, c, "abc", 3) == 3 && sock_recv_batch(A, s, U(m), 2, C2O_MSG_DONTWAIT, 0) == 1 && m[0].done == 3);
    /* three pieces, room for less */
    CHECK(set(A, c, C2O_SO_SNDBUF, 20000) == 0 && set(A, s, C2O_SO_RCVBUF, 30000) == 0);
    stuff(A, c);
    size_t left = info(A, s).unread + info(A, c).unacked + info(A, c).unsent;
    while (left) {
        n = recv1(A, s, back, left > 65536 ? 65536 : left, C2O_MSG_DEADLINE, clock_monotonic_ns() + 200 * MS);
        CHECK(n > 0);
        if (n <= 0)
            break;
        left -= (size_t)n;
    }
    nanosleep(&(struct timespec){ 0, 60000000 }, NULL);
    for (int i = 0; i < 3; i++)
        m[i] = (struct c2o_sockmsg){ .buf = U(big) + 90000 * (uint64_t)i, .len = 90000 };
    long r = sock_send_batch(A, c, U(m), 3, C2O_MSG_DONTWAIT, 0);
    size_t sent = 0, got = 0;
    CHECK(r >= 1 && r <= 3 && m[r - 1].done < 90000);
    for (long i = 0; i < r; i++)
        sent += m[i].done;
    while ((n = recv1(A, s, back + got, 65536, C2O_MSG_DEADLINE, clock_monotonic_ns() + 300 * MS)) > 0)
        got += (size_t)n;
    CHECK(got == sent && !memcmp(big, back, got));
    p_end(A);
}

/* ---- how it ends ---- */
static void ends(void)
{
    long c, s;
    char b[64];
    /* half closed: the other way still works */
    pair(A, &c, &s);
    CHECK(p_write(A, c, "last", 4) == 4 && sock_shutdown(A, c, C2O_SHUT_WR) == 0);
    CHECK(p_write(A, c, "x", 1) == C2O_EPIPE && (p_ready(A, c) & C2O_WAIT_WRITE) && !(p_ready(A, c) & C2O_WAIT_HUP));
    CHECK(p_read(A, s, b, 64) == 4 && p_read(A, s, b, 64) == 0 && p_read(A, s, b, 64) == 0);
    CHECK(info(A, s).state == C2O_TCP_CLOSE_WAIT && recv1(A, s, b, 64, 0, 0) == 0);
    CHECK(p_write(A, s, "answer", 6) == 6 && p_read(A, c, b, 64) == 6);
    p_close(A, s);
    CHECK(p_read(A, c, b, 64) == 0 && (p_ready(A, c) & C2O_WAIT_HUP));
    struct c2o_sockaddr n;
    CHECK(sock_name(A, c, C2O_NAME_PEER, U(&n), sizeof(n)) == 32 && n.port);
    p_close(A, c);
    /* a blocked reader hears the end, and shutdown of its own side */
    pair(A, &c, &s);
    struct job j = { .p = A, .what = C_READ, .fd = s, .b = b, .n = 64 };
    begin(&j);
    until_asleep(1);
    CHECK(sock_shutdown(A, c, C2O_SHUT_WR) == 0 && end(&j) == 0);
    j.fd = c;
    begin(&j);
    until_asleep(1);
    CHECK(sock_shutdown(A, c, C2O_SHUT_RD) == 0 && end(&j) == 0);
    p_close(A, c);
    p_close(A, s);
    /* a reset is told once, to whoever asks first, also behind text */
    pair(A, &c, &s);
    CHECK(sock_shutdown(A, c, C2O_SHUT_ABORT) == 0 && p_read(A, c, b, 1) == C2O_ECONNRESET);
    CHECK(info(A, s).error == C2O_ECONNRESET && p_ready(A, s) == (C2O_WAIT_READ | C2O_WAIT_WRITE | C2O_WAIT_HUP));
    CHECK(p_write(A, s, "x", 1) == C2O_ECONNRESET && p_write(A, s, "x", 1) == C2O_EPIPE && p_read(A, s, b, 1) == 0);
    p_close(A, c);
    p_close(A, s);
    /* a writer stopped by a reset gets its count, and the next call the error */
    pair(A, &c, &s);
    CHECK(set(A, c, C2O_SO_SNDBUF, 8000) == 0 && set(A, s, C2O_SO_RCVBUF, 8000) == 0);
    stuff(A, c);
    CHECK(p_read(A, s, back, 40000) == 40000);
    for (int i = 0; i < 2000 && !(p_ready(A, c) & C2O_WAIT_WRITE); i++)
        nanosleep(&(struct timespec){ 0, 1000000 }, NULL);
    uint32_t was = info(A, s).unread;
    j = (struct job){ .p = A, .what = C_WRITE, .fd = c, .b = big, .n = 65536 };
    begin(&j);
    while (info(A, s).unread + info(A, c).unacked + info(A, c).unsent <= was)
        sched_yield();
    until_asleep(1);
    CHECK(sock_shutdown(A, s, C2O_SHUT_ABORT) == 0);
    long r = end(&j);
    CHECK(r > 0 && r < 65536 && info(A, c).error == C2O_ECONNRESET && p_write(A, c, "x", 1) == C2O_ECONNRESET);
    p_close(A, c);
    p_close(A, s);
    /* the same behind a message of a batch, also an empty one */
    pair(A, &c, &s);
    CHECK(sock_shutdown(A, s, C2O_SHUT_ABORT) == 0);
    struct c2o_sockmsg m[2] = { { .len = 0 }, { .buf = U("x"), .len = 1 } };
    CHECK(sock_send_batch(A, c, U(m), 2, 0, 0) == 1 && sock_send_batch(A, c, U(m + 1), 1, 0, 0) == C2O_ECONNRESET);
    p_close(A, c);
    p_close(A, s);
    /* closing with unread text resets; with text to send it is delivered */
    pair(A, &c, &s);
    CHECK(p_write(A, c, "unread", 6) == 6 && p_close(A, s) == 0 && p_read(A, c, b, 1) == C2O_ECONNRESET);
    p_close(A, c);
    pair(A, &c, &s);
    fill(big, 60000, 3);
    CHECK(p_write(A, c, big, 60000) == 60000 && p_close(A, c) == 0);
    size_t got = 0;
    for (long k; (k = p_read(A, s, back + got, 7000)) > 0; got += (size_t)k)
        ;
    CHECK(got == 60000 && !memcmp(big, back, 60000));
    /* a listener that is ended wakes those in accept */
    long l = server(A, 4300, 2);
    struct job a[3];
    for (int i = 0; i < 3; i++) {
        a[i] = (struct job){ .p = A, .what = C_ACCEPT, .fd = l };
        begin(&a[i]);
    }
    until_asleep(3);
    CHECK(sock_shutdown(A, l, C2O_SHUT_ABORT) == 0);
    for (int i = 0; i < 3; i++)
        CHECK(end(&a[i]) == C2O_EINVAL);
    p_end(A);
}

/* Closing the last descriptor ends what is blocked on it, whatever it is and
 * however many; one that is left anywhere keeps it. */
static void closed_under_them(void)
{
    long c, s, l = server(A, 4400, 2);
    static char b[8][8];
    struct job j[8];
    pair(A, &c, &s);
    stuff(A, c);
    for (int i = 0; i < 6; i++) {
        j[i] = (struct job){ .p = A, .what = i < 3 ? C_READ : C_WRITE, .fd = c, .b = i < 3 ? (void *)b[i] : (void *)big, .n = 8 };
        begin(&j[i]);
    }
    for (int i = 6; i < 8; i++) {
        j[i] = (struct job){ .p = A, .what = C_ACCEPT, .fd = l };
        begin(&j[i]);
    }
    until_asleep(8);
    long d = p_dup(A, c, B);
    CHECK(d >= 0 && p_close(A, c) == 0);
    until_asleep(8);
    CHECK(p_close(A, l) == 0);
    CHECK(end(&j[6]) == C2O_EBADF && end(&j[7]) == C2O_EBADF);
    until_asleep(6);
    CHECK(p_close(B, d) == 0);
    for (int i = 0; i < 6; i++)
        CHECK(end(&j[i]) == C2O_EBADF);
    /* what was queued still goes out */
    size_t got = 0;
    for (long k; (k = p_read(A, s, back, sizeof(back) > C2O_IO_MAX ? C2O_IO_MAX : sizeof(back))) > 0; got += (size_t)k)
        ;
    CHECK(got > 65536);
    p_end(A);
}

/* ---- accept: nothing is lost ---- */
static void accepting(void)
{
    long l = server(A, 4500, 3), c[2], fd;
    struct c2o_sockaddr n;
    CHECK(sock_accept(A, l, 0, 0, C2O_MSG_DEADLINE, 0) == C2O_EAGAIN);
    CHECK(sock_accept(A, l, 0, 0, C2O_MSG_DEADLINE, clock_monotonic_ns() + 5 * MS) == C2O_EAGAIN);
    for (int i = 0; i < 2; i++) {
        c[i] = tcp(A);
        CHECK(conn(A, c[i], lo(4500), 0, 0) == 0);
    }
    /* no descriptor, no memory (three allocations), an address that goes bad */
    fd_most = 3;
    CHECK(sock_accept(A, l, U(&n), sizeof(n), 0, 0) == C2O_EMFILE && info(A, l).waiting == 2);
    fd_most = FD_INLINE;
    heap_fails = 1;
    CHECK(acc(A, l) == C2O_ENOMEM && info(A, l).waiting == 2);
    hole.at = U(&n);
    hole.n = sizeof(n);
    CHECK(sock_accept(A, l, U(&n), sizeof(n), 0, 0) == C2O_EFAULT && info(A, l).waiting == 2);
    hole.late = 1;
    CHECK(sock_accept(A, l, U(&n), sizeof(n), 0, 0) == C2O_EFAULT && info(A, l).waiting == 2);
    hole.n = hole.late = 0;
    CHECK(sock_count() == 3);
    /* in the order they came */
    for (int i = 0; i < 2; i++) {
        struct c2o_sockaddr m;
        CHECK((fd = sock_accept(A, l, U(&n), sizeof(n), 0, 0)) >= 0);
        CHECK(sock_name(A, c[i], C2O_NAME_LOCAL, U(&m), sizeof(m)) == 32 && m.port == n.port);
        CHECK(p_write(A, c[i], "hi", 2) == 2 && p_read(A, fd, back, 9) == 2);
    }
    /* one that waits gets the next */
    struct job j = { .p = A, .what = C_ACCEPT, .fd = l };
    begin(&j);
    until_asleep(1);
    long d = tcp(A);
    CHECK(conn(A, d, lo(4500), 0, 0) == 0 && end(&j) >= 0);
    /* the server starts again on its port at once */
    p_end(A);
    l = server(A, 4500, 3);
    p_end(A);
}

/* What comes between a look and the sleep after it ends the sleep. */
static long ev_fd;
static void ev_connect(void) { CHECK(conn(A, ev_fd, lo(4550), C2O_MSG_DONTWAIT, 0) == C2O_EINPROGRESS); }
static void ev_write(void) { CHECK(p_write(A, ev_fd, "now", 3) == 3); }
static void ev_datagram(void)
{
    struct c2o_sockaddr a = lo(4551);
    struct c2o_sockmsg m = { .buf = U("now"), .len = 3, .addr = U(&a), .addr_len = sizeof(a) };
    CHECK(sock_send_batch(A, ev_fd, U(&m), 1, 0, 0) == 1);
}
static void ev_close(void) { CHECK(p_close(A, ev_fd) == 0); }
static void nothing_lost(void)
{
    long l = server(A, 4550, 2), c, s, u = udp(A);
    char b[8];
    uint64_t t0 = clock_monotonic_ns(), till = t0 + 3000 * MS;
    ev_fd = tcp(A);
    after_look = ev_connect;
    CHECK(sock_accept(A, l, 0, 0, C2O_MSG_DEADLINE, till) >= 0);
    pair(A, &c, &s);
    ev_fd = c;
    after_look = ev_write;
    CHECK(recv1(A, s, b, 8, C2O_MSG_DEADLINE, till) == 3);
    CHECK(bind_to(A, u, lo(4551)) == 0);
    ev_fd = udp(A);
    after_look = ev_datagram;
    CHECK(recv1(A, u, b, 8, C2O_MSG_DEADLINE, till) == 3);
    /* the last fd goes just then */
    ev_fd = s;
    after_look = ev_close;
    CHECK(recv1(A, s, b, 8, C2O_MSG_DEADLINE, till) == C2O_EBADF);
    ev_fd = l;
    after_look = ev_close;
    CHECK(sock_accept(A, l, 0, 0, C2O_MSG_DEADLINE, till) == C2O_EBADF);
    CHECK(clock_monotonic_ns() - t0 < 1500 * MS);
    p_end(A);
}

/* ---- what the review of N2b found ---- */
static long rv_fd;
static void *shut_wr(void *arg)
{
    (void)arg;
    CHECK(sock_shutdown(A, rv_fd, C2O_SHUT_WR) == 0);
    return NULL;
}
static pthread_t rv_thread;
static void ev_shut_wr(void)            /* somebody else's shutdown, while a send copies */
{
    pthread_create(&rv_thread, NULL, shut_wr, NULL);
    nanosleep(&(struct timespec){ 0, 20000000 }, NULL);
}
static void ev_abort(void) { CHECK(sock_shutdown(A, rv_fd, C2O_SHUT_ABORT) == 0); }

/* What a send counts is what it handed over, whatever ends the sending
 * between its look and its text. */
static void counted_is_sent(void)
{
    long c, s, n;
    size_t got = 0;
    pair(A, &c, &s);
    rv_fd = c;
    after_look = ev_shut_wr;
    long r = p_write(A, c, big, 4000);
    pthread_join(rv_thread, NULL);
    while ((n = p_read(A, s, back, 65536)) > 0)
        got += (size_t)n;
    CHECK(n == 0 && r == 4000 && got == 4000);
    CHECK(p_write(A, c, "x", 1) == C2O_EPIPE);
    p_close(A, c);
    p_close(A, s);
    pair(A, &c, &s);
    rv_fd = c;
    after_look = ev_abort;
    CHECK(p_write(A, c, big, 4000) == C2O_ECONNRESET);     /* nothing was taken, so nothing is counted */
    p_end(A);
}

/* The peer's address: from the moment there is a peer until the connection is
 * over, in every state. */
static void peer_name(void)
{
    static const uint8_t has[] = { [NET_TCP_ESTABLISHED] = 1, [NET_TCP_FIN_WAIT_1] = 1, [NET_TCP_FIN_WAIT_2] = 1,
                                   [NET_TCP_CLOSE_WAIT] = 1, [NET_TCP_CLOSING] = 1, [NET_TCP_LAST_ACK] = 1,
                                   [NET_TCP_TIME_WAIT] = 1 };
    struct c2o_sockaddr n;
    long c, s;
    pair(A, &c, &s);
    struct file *f = fd_get(&A->fds, c);
    struct net_tcp *t = ((struct sockfd *)f->v)->t;
    for (int state = 0; state < (int)sizeof(has); state++) {
        pthread_mutex_lock(&net_mutex);         /* (the name takes the lock itself) */
        uint8_t was = t->state;
        t->state = (uint8_t)state;
        pthread_mutex_unlock(&net_mutex);
        long r = sock_name(A, c, C2O_NAME_PEER, U(&n), sizeof(n));
        pthread_mutex_lock(&net_mutex);
        t->state = was;
        pthread_mutex_unlock(&net_mutex);
        CHECK(r == (has[state] ? (long)sizeof(n) : C2O_ENOTCONN));
    }
    vfs_close(f);
    /* and for real: while it is being made, and after a reset */
    long d = tcp(A);
    CHECK(conn(A, d, at(10, 0, 0, 77, 5), C2O_MSG_DONTWAIT, 0) == C2O_EINPROGRESS);
    CHECK(sock_name(A, d, C2O_NAME_PEER, U(&n), sizeof(n)) == C2O_ENOTCONN);
    CHECK(sock_shutdown(A, s, C2O_SHUT_ABORT) == 0);
    CHECK(sock_name(A, c, C2O_NAME_PEER, U(&n), sizeof(n)) == C2O_ENOTCONN);
    CHECK(sock_name(A, s, C2O_NAME_PEER, U(&n), sizeof(n)) == C2O_ENOTCONN);
    p_end(A);
}

struct drain { pthread_t t; long fd; uint64_t got; };
static void *drain(void *arg)
{
    struct drain *d = arg;
    static uint8_t b[65536];
    for (long r; (r = p_read(A, d->fd, b, sizeof(b))) > 0;)
        d->got += (uint64_t)r;
    return NULL;
}

/* A buffer smaller than a segment: full is as much as there will be, so its
 * text goes at once. (An ACK may be put off for 40 ms each time.) */
static void small_buffer(void)
{
    long c, s;
    pair(A, &c, &s);
    CHECK(set(A, c, C2O_SO_SNDBUF, 8000) == 0);
    struct drain d = { .fd = s };
    pthread_create(&d.t, NULL, drain, &d);
    uint64_t t0 = clock_monotonic_ns();
    for (int i = 0; i < 2; i++)
        CHECK(p_write(A, c, big, 40000) == 40000);
    CHECK(clock_monotonic_ns() - t0 < 1200 * MS);
    CHECK(sock_shutdown(A, c, C2O_SHUT_WR) == 0);
    pthread_join(d.t, NULL);
    CHECK(d.got == 80000);
    p_end(A);
}

/* A send that never has to wait still looks at the clock and at signals. */
static void never_waiting(void)
{
    static uint8_t much[48u << 20];
    long c, s;
    pair(A, &c, &s);
    struct drain d = { .fd = s };
    pthread_create(&d.t, NULL, drain, &d);
    struct c2o_sockmsg m[4];
    uint64_t t0 = clock_monotonic_ns(), sent = 0;
    for (int i = 0; i < 4; i++)
        m[i] = (struct c2o_sockmsg){ .buf = U(much), .len = sizeof(much) };
    long r = sock_send_batch(A, c, U(m), 4, C2O_MSG_DEADLINE, t0 + 5 * MS);
    uint64_t took = clock_monotonic_ns() - t0;
    CHECK(r >= 1 && r <= 4 && m[r - 1].done < sizeof(much) && took >= 5 * MS && took < 60 * MS);
    for (long i = 0; i < r; i++)
        sent += m[i].done;
    /* a deadline long gone: a look, not all of it */
    r = send1(A, c, much, sizeof(much), C2O_MSG_DEADLINE, t0);
    CHECK((r > 0 && r <= 65536) || r == C2O_EAGAIN);
    sent += r > 0 ? (uint64_t)r : 0;
    /* a signal that is there already */
    struct sig sg = { 1 };
    my_sig = &sg;
    r = send1(A, c, much, sizeof(much), 0, 0);
    CHECK((r > 0 && r <= 65536) || r == C2O_EINTR);
    sent += r > 0 ? (uint64_t)r : 0;
    m[0].len = 5;
    r = sock_send_batch(A, c, U(m), 2, 0, 0);               /* also between two pieces */
    CHECK(r == 1 || r == C2O_EINTR);
    sent += r > 0 ? m[0].done : 0;
    my_sig = NULL;
    CHECK(sock_shutdown(A, c, C2O_SHUT_WR) == 0);
    pthread_join(d.t, NULL);
    CHECK(d.got == sent);
    p_end(A);
}

/* Woken after every look for nothing, a call still ends at its deadline. */
static struct sockfd *pestered;
static uint64_t pest_until;
static void ev_wake(void)
{
    if (clock_monotonic_ns() < pest_until)
        after_look = ev_wake;
    waitq_wake_all(&pestered->q);
}
static void woken_for_nothing(void)
{
    long c, s;
    char b[4];
    pair(A, &c, &s);
    struct file *f = fd_get(&A->fds, s);
    pestered = (struct sockfd *)f->v;
    uint64_t t0 = clock_monotonic_ns();
    pest_until = t0 + 2000 * MS;
    after_look = ev_wake;
    CHECK(recv1(A, s, b, 4, C2O_MSG_DEADLINE, t0 + 10 * MS) == C2O_EAGAIN);
    CHECK(clock_monotonic_ns() - t0 < 1000 * MS);
    after_look = NULL;
    vfs_close(f);
    /* What fits goes, though the deadline is past or a signal is there. */
    CHECK(send1(A, c, big, 100, C2O_MSG_DEADLINE, t0) == 100);
    struct sig sg = { 1 };
    my_sig = &sg;
    CHECK(send1(A, c, big, 100, 0, 0) == 100);
    my_sig = NULL;
    p_end(A);
}

/* An empty message at the end doesn't keep the one before it back. */
static void empty_last(void)
{
    long c, s;
    char b[16];
    pair(A, &c, &s);
    struct c2o_sockmsg m[3] = { { .buf = U("ten bytes!"), .len = 10 }, { .len = 0 }, { .len = 0 } };
    for (int i = 2; i <= 3; i++) {
        CHECK(sock_send_batch(A, c, U(m), (uint64_t)i, 0, 0) == i && info(A, c).unsent == 0);
        CHECK(p_read(A, s, b, 16) == 10);
        nanosleep(&(struct timespec){ 0, 60000000 }, NULL);             /* its ACK, so that nothing else holds back */
    }
    CHECK(sock_send_batch(A, c, U(m), 2, C2O_MSG_MORE, 0) == 2 && info(A, c).unsent == 10);     /* asked for */
    p_end(A);
}

/* A connect that was not waited for to its end: the next one tells that it
 * worked, once. */
static void connect_told_once(void)
{
    long l = server(A, 4620, 4), c = tcp(A);
    CHECK(conn(A, c, lo(4620), C2O_MSG_DONTWAIT, 0) == C2O_EINPROGRESS);
    CHECK(conn(A, c, lo(4621), 0, 0) == C2O_EISCONN);       /* another address is another question */
    CHECK(conn(A, c, lo(4620), 0, 0) == 0 && conn(A, c, lo(4620), 0, 0) == C2O_EISCONN);
    c = tcp(A);
    CHECK(conn(A, c, lo(4620), 0, 0) == 0 && conn(A, c, lo(4620), 0, 0) == C2O_EISCONN);
    (void)l;
    p_end(A);
}

/* No connection is left that no program holds. */
static void at_rest(void)
{
    struct net_tcp_usage u;
    for (int i = 0; i < 2000; i++) {
        net_tcp_drop_closed(stack, netk_now());
        net_tcp_usage_get(stack, &u);
        if (!u.conns)
            return;
        nanosleep(&(struct timespec){ 0, 1000000 }, NULL);
    }
    CHECK(!"connections stay");
}

/* However many users take all they can, an administrator still gets some. */
static void kept_for_admins(void)
{
    static struct prog g[12];
    struct net_tcp_usage u;
    long fd = 0, n = 0, more = 0;
    net_tcp_usage_get(stack, &u);
    CHECK(u.conns == 0);
    for (int i = 0; i < 12; i++) {
        struct process *p = prog(&g[i], 100 + i, 3000 + (unsigned)i / 4, 0);
        while ((fd = tcp(p)) >= 0)
            n++;
    }
    CHECK(fd == C2O_EAGAIN && n == (long)(u.conn_max - u.conn_max / 8));
    struct prog ad;
    struct process *p = prog(&ad, 200, 4000, C2O_PRIV_NET_ADMIN);
    while ((fd = tcp(p)) >= 0)
        more++;
    CHECK(fd == C2O_EAGAIN && more == (long)(u.conn_max / 8));
    p_end(p);
    /* what strangers do never takes the reserve, though an administrator
     * listens */
    struct process *v = prog(&ad, 200, 4000, C2O_PRIV_NET_ADMIN);
    long l = server(v, 4630, 4), c = tcp(v);
    CHECK(conn(v, c, lo(4630), C2O_MSG_DEADLINE, clock_monotonic_ns() + 30 * MS) == 0);
    CHECK(sock_accept(v, l, 0, 0, C2O_MSG_DEADLINE, clock_monotonic_ns() + 30 * MS) == C2O_EAGAIN);
    p_end(v);
    for (int i = 0; i < 12; i++)
        p_end(&g[i].p);
}

/* ---- limits, and whose they are ---- */
static void limits(void)
{
    struct net_tcp_owner o;
    struct net_tcp_usage u;
    long fd = 0, n = 0;
    static struct prog more[12];
    /* TCP's sockets have no part in the datagrams' limits */
    for (int i = 0; i < 20; i++)
        CHECK(tcp(B) >= 0);
    CHECK(udp(B) >= 0);
    p_end(B);
    /* B's user may have so many, in however many processes; A's still can */
    net_tcp_owner_get(stack, 1001, &o);
    CHECK(o.conn_max > 40 && o.conn_max < 8 * FD_INLINE);
    for (int i = 0; i < 8; i++) {
        struct process *p = prog(&more[i], 20 + i, 1001, 0);
        while ((fd = tcp(p)) >= 0)
            n++;
        if (fd != C2O_EMFILE)
            break;
    }
    CHECK(fd == C2O_EAGAIN && n == (long)o.conn_max);
    CHECK(tcp(B) == C2O_EAGAIN && tcp(A) >= 0);
    net_tcp_owner_get(stack, 1001, &o);
    CHECK(o.conns == o.conn_max);
    for (int i = 0; i < 8; i++)
        p_end(&more[i].p);
    /* and all of them together no more than there are */
    n = 0;
    net_tcp_usage_get(stack, &u);
    for (int i = 0; i < 12; i++) {
        struct process *p = prog(&more[i], 20 + i, 2000 + (unsigned)i / 4, 0);
        while ((fd = tcp(p)) >= 0)
            n++;
        CHECK(fd == C2O_EAGAIN || fd == C2O_EMFILE);
    }
    CHECK(fd == C2O_EAGAIN && n == (long)(u.conn_max - u.conn_max / 8 - u.conns) && n > (long)(2 * o.conn_max));
    /* which leaves the datagram sockets theirs */
    CHECK(n > 200 && udp(B) >= 0);
    p_end(B);
    for (int i = 0; i < 12; i++)
        p_end(&more[i].p);
    /* connections that were accepted are no datagram sockets either: more than
     * 64 in one process, and it still gets one of those */
    long l = server(B, 4610, 3), k;
    for (int i = 0; i < 6; i++)
        prog(&more[i], i < 3 ? 50 : 60 + i, i < 3 ? 1001 : 1000, 0);
    for (int i = 0; i < 3; i++) {
        k = p_dup(B, l, &more[i].p);
        for (int j = 0; j < 24; j++)
            CHECK(conn(&more[3 + i].p, tcp(&more[3 + i].p), lo(4610), 0, 0) == 0 && acc(&more[i].p, k) >= 0);
    }
    CHECK(udp(&more[0].p) >= 0);
    p_end(B);
    for (int i = 0; i < 6; i++)
        p_end(&more[i].p);
    /* the highest user number has limits like everybody */
    struct process *x = prog(&more[0], 40, NET_TCP_NO_OWNER, 0);
    CHECK(tcp(x) >= 0);
    net_tcp_owner_get(stack, NET_TCP_NO_OWNER - 1, &o);
    CHECK(o.conns == 1);
    p_end(x);
    /* a connection is the listener's user's, whoever accepts it */
    l = server(B, 4600, 2);
    k = p_dup(B, l, A);
    long c = tcp(A);
    CHECK(conn(A, c, lo(4600), 0, 0) == 0 && acc(A, k) >= 0);
    net_tcp_owner_get(stack, 1001, &o);
    CHECK(o.conns == 2);
    p_end(A);
    p_end(B);
}

/* ---- at random ---- */
#define SHARED 6
static long shared[SHARED];
static volatile int stop;
static long moved_bytes, calls_made;
static void *random_calls(void *arg)
{
    uint32_t seed = (uint32_t)(uintptr_t)arg * 7919 + 1;
    uint8_t b[5000];
    memset(b, 1, sizeof(b));
    while (!__atomic_load_n(&stop, __ATOMIC_RELAXED)) {
        seed = seed * 1103515245u + 12345;
        uint32_t k = seed >> 16;
        long fd = __atomic_load_n(&shared[k % SHARED], __ATOMIC_ACQUIRE), r = 0;
        if (fd < 0) {
            sched_yield();
            continue;
        }
        uint64_t soon = clock_monotonic_ns() + MS / 2;
        switch (k / 8 % 8) {
        case 0:
        case 1: r = send1(A, fd, b, k % sizeof(b), C2O_MSG_DEADLINE, soon); break;
        case 2:
        case 3: r = recv1(A, fd, b, k % sizeof(b), C2O_MSG_DEADLINE, soon); break;
        case 4: r = p_read(A, fd, b, sizeof(b)); break;         /* until a close ends it */
        case 5: r = k % 64 ? 0 : sock_shutdown(A, fd, 1u << (k / 512 % 3)); break;
        case 6: r = send1(A, fd, b, k % 100, C2O_MSG_MORE | C2O_MSG_DONTWAIT, 0); break;
        default: r = sock_accept(A, fd, 0, 0, C2O_MSG_DEADLINE, 0);
        }
        if (r > 0)
            __atomic_fetch_add(&moved_bytes, r, __ATOMIC_RELAXED);
        __atomic_fetch_add(&calls_made, 1, __ATOMIC_RELAXED);
    }
    return NULL;
}
static void at_random(int ms)
{
    pthread_t t[8];
    long keep = tcp(A);                 /* fd 0: stays */
    CHECK(keep == 0);
    for (int i = 0; i < SHARED; i += 2)
        pair(A, &shared[i], &shared[i + 1]);
    for (int i = 0; i < 8; i++)
        pthread_create(&t[i], NULL, random_calls, (void *)(uintptr_t)(i + 1));
    int rounds = 0;
    for (uint64_t till = clock_monotonic_ns() + (uint64_t)ms * MS; clock_monotonic_ns() < till; rounds++) {
        int i = rounds % (SHARED / 2) * 2;
        long c = shared[i], s = shared[i + 1];
        __atomic_store_n(&shared[i], -1, __ATOMIC_RELEASE);
        __atomic_store_n(&shared[i + 1], -1, __ATOMIC_RELEASE);
        p_close(A, c);
        p_close(A, s);
        pair(A, &c, &s);
        __atomic_store_n(&shared[i], c, __ATOMIC_RELEASE);
        __atomic_store_n(&shared[i + 1], s, __ATOMIC_RELEASE);
        nanosleep(&(struct timespec){ 0, 2000000 }, NULL);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELAXED);
    p_end(A);
    for (int i = 0; i < 8; i++)
        pthread_join(t[i], NULL);
    CHECK(moved_bytes > 100000 && rounds > 20);
    printf("sockets at random: %ld calls, %ld bytes, %d connections\n", calls_made, moved_bytes, rounds);
}

int main(int argc, char **argv)
{
    A = prog(&ga, 1, 1000, C2O_PRIV_NET_ADMIN);
    B = prog(&gb, 2, 1001, 0);
    env_up(0);
    refusals();
    options();
    connecting();
    deadlines_told();
    text();
    a_lot();
    in_one_go();
    ends();
    closed_under_them();
    accepting();
    nothing_lost();
    counted_is_sent();
    peer_name();
    small_buffer();
    never_waiting();
    woken_for_nothing();
    empty_last();
    connect_told_once();
    limits();
    at_rest();
    kept_for_admins();
    at_random(argc > 1 ? atoi(argv[1]) : 1000);
    env_down();
    CHECK_DONE("test_sock");
}
