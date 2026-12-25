/* The network's boot tests (N1, decision 034), started by c2o.test=net with
 * the arguments of c2o.nettest= (kernel/core/ktest_net.c) or by hand:
 *   nettest local              needs no device: the calls, refusals, waiting,
 *                              closing, two people, over the loopback
 *   nettest stress             threads that send, wait and close at random
 *   nettest none               a machine without a network device
 *   nettest refused            c2o.net= was refused: nothing of it is done
 *   nettest small              a machine with 10 MiB
 *   nettest gw PORT            QEMU's user network: ping, UDP echo on PORT of
 *                              the host, a port nobody has
 *   nettest rate PORT          the same echo server: how fast
 *   nettest mtu PORT           an interface with an MTU of its own
 *   nettest link PORT          the cable goes out and comes back (link.py does it)
 *   nettest peer               tests/boot/net/peer.py on the other end
 *   nettest flood              the same peer, flooding ports nobody reads
 *   nettest talk ADDR          another C2O (nettest serve) at ADDR
 *   nettest serve              ... until it says bye
 *   nettest dead               the device dies meanwhile
 * Our own code. */
#include "nets.h"

#define N "nettest"
#define T(ok, what, v) do { if (!(ok)) fail(N, what, (long)(v)); } while (0)
#define OK(s) print("c2o: user: nettest: " s "\n")
#define STK (32 * 1024)
#define U64(p) ((uint64_t)(uintptr_t)(p))
#define MS 1000000ull

static int is(const char *a, const char *b) { return !strcmp(a, b); }
static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }

/* ---- small forms of the batch calls ---- */
static struct c2o_sockaddr from;
static struct c2o_sockmsg last;
static long sendn(long fd, const void *b, size_t n, const struct c2o_sockaddr *to) {
    struct c2o_sockmsg m = { .buf = U64(b), .len = n, .addr = U64(to), .addr_len = to ? sizeof *to : 0 };
    long r = sys_send_batch(fd, &m, 1, 0);
    return r == 1 ? (long)m.done : r;
}
static long recvn(long fd, void *b, size_t n, long flags) {
    struct c2o_sockmsg m = { .buf = U64(b), .len = n, .addr = U64(&from), .addr_len = sizeof from };
    long r = sys_recv_batch(fd, &m, 1, flags);
    last = m;
    return r == 1 ? (long)m.done : r;
}
static uint32_t ready(long fd, uint32_t want, uint64_t deadline) {
    struct c2o_wait w = { C2O_WAIT_FD, want, (uint64_t)fd, 0, 0, 0 };
    long r = sys_wait_many(&w, 1, deadline, 0);
    T(r >= 0, "wait_many", r);
    return w.got;
}
/* recvn within ms, or C2O_ETIMEDOUT. */
static long recvt(long fd, void *b, size_t n, unsigned ms) {
    if (!ready(fd, C2O_WAIT_READ, now() + ms * MS)) return C2O_ETIMEDOUT;
    return recvn(fd, b, n, C2O_MSG_DONTWAIT);
}
static long udp(void) { return sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, 0, 0); }
static struct c2o_sockaddr lo(unsigned port) { return net_v4(127, 0, 0, 1, port); }
static long bound(unsigned port) {
    long fd = udp();
    struct c2o_sockaddr a = net_v4(0, 0, 0, 0, port);
    T(fd >= 0, "socket", fd);
    long r = sys_bind(fd, &a, sizeof a);
    T(!r, "bind", r);
    return fd;
}
static unsigned port_of(long fd) {
    struct c2o_sockaddr a;
    T(sys_sock_name(fd, C2O_NAME_LOCAL, &a, sizeof a) == sizeof a, "sock_name", 0);
    return a.port;
}
static uint8_t big[65536], back[65536];
static void fill(uint8_t *b, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)((i + seed) * 13 + (i >> 8));
}
static int same(const uint8_t *b, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; i++)
        if (b[i] != (uint8_t)((i + seed) * 13 + (i >> 8))) return 0;
    return 1;
}

/* ---- local ---- */

static void calls(void) {
    long r;
    char b[64];
    long a = udp(), c = udp();
    T(a >= 0 && c >= 0, "socket", a);
    struct c2o_stat st, st2;
    T(!sys_fstat(a, &st) && st.type == C2O_T_SOCKET && st.ino && !sys_fstat(c, &st2) && st2.ino != st.ino, "fstat",
      st.type);
    T(sys_seek(a, 0, C2O_SEEK_SET) == C2O_EINVAL, "seek", 0);
    struct c2o_sockaddr n, at = lo(5001), any = net_v4(0, 0, 0, 0, 0);
    T(sys_sock_name(a, C2O_NAME_LOCAL, &n, sizeof n) == 32 && !n.port && n.family == C2O_AF_INET, "a fresh name",
      n.port);
    T(sys_sock_name(a, C2O_NAME_PEER, &n, sizeof n) == C2O_ENOTCONN, "no peer", 0);
    T(recvn(a, b, sizeof b, C2O_MSG_DONTWAIT) == C2O_EAGAIN, "nothing there", 0);
    T(ready(a, C2O_WAIT_READ | C2O_WAIT_WRITE, 0) == C2O_WAIT_WRITE, "ready: empty", 0);
    T(!(r = sys_bind(a, &at, sizeof at)) && port_of(a) == 5001, "bind", r);
    T(sys_bind(a, &at, sizeof at) == C2O_EINVAL, "bind twice", 0);
    T(sys_bind(c, &at, sizeof at) == C2O_EADDRINUSE, "a port in use", 0);
    any.port = 5001;
    T(sys_bind(c, &any, sizeof any) == C2O_EADDRINUSE, "the same port at every address", 0);
    any.port = 0;
    T(!sys_bind(c, &any, sizeof any) && port_of(c) >= 1024, "a port of the kernel's choice", port_of(c));
    T(sendn(c, "hello", 5, &at) == 5, "send", 0);
    T(ready(a, C2O_WAIT_READ, now() + 2000 * MS) == C2O_WAIT_READ, "ready: a datagram", 0);
    T(recvn(a, b, sizeof b, 0) == 5 && !memcmp(b, "hello", 5), "receive", last.done);
    T(from.port == port_of(c) && from.addr[0] == 127 && from.addr[3] == 1 && last.full == 5 && !last.flags &&
      last.ifindex == 1 && last.ttl == 64 && last.addr_len == 32, "who sent it", from.port);
    /* cut short, empty, answered */
    T(sendn(c, "0123456789", 10, &at) == 10 && recvn(a, b, 4, 0) == 4 && last.full == 10 && last.flags == C2O_MSG_TRUNC,
      "too long for the room", last.full);
    T(sendn(c, 0, 0, &at) == 0 && recvn(a, b, 4, 0) == 0 && !last.full, "an empty datagram", last.full);
    T(sendn(a, "back", 4, &from) == 4 && recvn(c, b, sizeof b, 0) == 4 && from.port == 5001, "the way back", from.port);
    /* read and write once connected */
    T(sys_write(c, "x", 1) == C2O_EDESTADDRREQ && sendn(c, "x", 1, 0) == C2O_EDESTADDRREQ, "no destination", 0);
    T(!(r = sys_connect(c, &at, sizeof at)), "connect", r);
    T(sys_sock_name(c, C2O_NAME_PEER, &n, sizeof n) == 32 && n.port == 5001 && n.addr[0] == 127, "the peer", n.port);
    T(sys_write(c, "by write", 8) == 8 && sys_read(a, b, sizeof b) == 8 && !memcmp(b, "by write", 8),
      "write and read", 0);
    for (size_t len = 4095; len <= C2O_DGRAM_MAX; len = len == 4097 ? 20000 : len == 20000 ? C2O_DGRAM_MAX : len + 1) {
        /* one write is one datagram, whatever its size */
        fill(big, len, 3);
        memset(back, 0, len);
        T((r = sys_write(c, big, len)) == (long)len, "a big write", r);
        T((r = sys_read(a, back, sizeof back)) == (long)len && same(back, len, 3), "a big read", r);
    }
    T(sys_write(c, big, C2O_DGRAM_MAX + 1) == C2O_EMSGSIZE, "a write too big", 0);
    T(sendn(c, big, C2O_DGRAM_MAX + 1, &at) == C2O_EMSGSIZE, "a datagram too big", 0);
    T(sys_write(c, "abc", 3) == 3 && sys_read(a, b, 1) == 1 && sys_read(a, b, 0) == 0, "a short read", 0);
    T(recvn(a, b, 8, C2O_MSG_DONTWAIT) == C2O_EAGAIN, "drops the rest", 0);
    /* a connected socket hears only its peer */
    long d = udp();
    struct c2o_sockaddr cat = lo(port_of(c));
    T(sendn(d, "stranger", 8, &cat) == 8 && recvn(c, b, 8, C2O_MSG_DONTWAIT) == C2O_EAGAIN, "a stranger's", 0);
    /* nobody listens: ICMP says so, to the connected socket. (The stack sends
     * 20 tokens' worth of errors a second to one address, 1 to 3 each: a pause
     * fills the bucket, and the few below fit whatever they cost.) */
    sys_sleep_ms(1100);
    struct c2o_sockaddr none = lo(5999);
    struct c2o_sockerr e;
    T(!sys_connect(d, &none, sizeof none) && sys_write(d, "x", 1) == 1, "to nobody", 0);
    T(ready(d, C2O_WAIT_READ, now() + 2000 * MS) == C2O_WAIT_READ, "ready: an error", 0);
    T(sys_read(d, b, 1) == C2O_ECONNREFUSED, "refused", 0);
    T(sys_write(d, "x", 1) == 1 && sys_sock_opt(d, C2O_SO_ERROR, &e, sizeof e, 0) == 40 &&
      e.error == C2O_ECONNREFUSED &&
      e.icmp_type == 3 && e.icmp_code == 3 && e.dst.port == 5999, "the error's story", e.error);
    T(sys_sock_opt(d, C2O_SO_ERROR, &e, sizeof e, 0) == 40 && !e.error, "told once", e.error);
    T(sys_write(d, "x", 1) == 1 && sys_write(d, "x", 1) == C2O_ECONNREFUSED && sys_write(d, "x", 1) == 1,
      "a send tells it", 0);
    T(!sys_close(a) && !sys_close(c) && !sys_close(d) && sys_read(a, b, 1) == C2O_EBADF, "close", 0);
    at.port = 5001;
    a = udp();
    T(!sys_bind(a, &at, sizeof at) && !sys_close(a), "the port is free again", 0);
    OK("calls ok");
}

static void refusals(void) {
    long r, a = udp();
    struct c2o_sockaddr at = lo(5002), x;
    T(sys_socket(C2O_AF_INET6, C2O_SOCK_DGRAM, 0, 0) == C2O_EAFNOSUPPORT &&
      sys_socket(0, C2O_SOCK_DGRAM, 0, 0) == C2O_EAFNOSUPPORT, "family", 0);
    T(sys_socket(C2O_AF_INET, C2O_SOCK_STREAM, C2O_PROTO_UDP, 0) == C2O_EPROTONOSUPPORT &&
      sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_TCP, 0) == C2O_EPROTONOSUPPORT, "type and protocol", 0);
    T(sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, 0, 2) == C2O_EINVAL, "flags", 0);
    T(sys_bind(a, &at, 31) == C2O_EINVAL && sys_bind(a, &at, 64) == C2O_EINVAL &&
      sys_bind(a, (void *)8, 32) == C2O_EFAULT, "bind's address", 0);
    x = at, x.family = C2O_AF_INET6;
    T(sys_bind(a, &x, sizeof x) == C2O_EAFNOSUPPORT, "bind's family", 0);
    x = at, x.pad = 1;
    T(sys_bind(a, &x, sizeof x) == C2O_EINVAL, "bind's padding", 0);
    x = net_v4(10, 9, 8, 7, 5002);
    T(sys_bind(a, &x, sizeof x) == C2O_EADDRNOTAVAIL, "not our address", 0);
    x = lo(0);
    T(sys_connect(a, &x, sizeof x) == C2O_EINVAL && sys_connect(a, (void *)8, 32) == C2O_EFAULT, "connect to port 0",
      0);
    x = net_v4(224, 0, 0, 5, 9);
    T((r = sendn(a, "x", 1, &x)) == C2O_EINVAL, "multicast", r);
    x = net_v4(255, 255, 255, 255, 9);
    T((r = sendn(a, "x", 1, &x)) == C2O_EACCES, "broadcast unasked", r);
    int32_t p[2];
    T(!sys_pipe(p), "pipe", 0);
    struct c2o_sockmsg m = { .buf = U64(big), .len = 1, .addr = U64(&at), .addr_len = 32 };
    T(sys_bind(p[0], &at, 32) == C2O_ENOTSOCK && sys_connect(p[0], &at, 32) == C2O_ENOTSOCK &&
      sys_send_batch(p[1], &m, 1, 0) == C2O_ENOTSOCK && sys_recv_batch(p[0], &m, 1, 0) == C2O_ENOTSOCK &&
      sys_sock_name(p[0], 0, &x, 32) == C2O_ENOTSOCK && sys_sock_opt(p[0], 1, &x, 4, 0) == C2O_ENOTSOCK,
      "not a socket", 0);
    T(sys_bind(99, &at, 32) == C2O_EBADF && sys_recv_batch(-1, &m, 1, 0) == C2O_EBADF, "not an fd", 0);
    sys_close(p[0]);
    sys_close(p[1]);
    /* options */
    uint32_t v = 0;
    T(sys_sock_opt(a, C2O_SO_TTL, &v, 4, 0) == 4 && v == 64, "the TTL", v);
    v = 9;
    T(!sys_sock_opt(a, C2O_SO_TTL, &v, 4, 1) && (v = 0, sys_sock_opt(a, C2O_SO_TTL, &v, 4, 0)) == 4 && v == 9,
      "a new TTL", v);
    v = 0;
    T(sys_sock_opt(a, C2O_SO_TTL, &v, 4, 1) == C2O_EINVAL &&
      (v = 256, sys_sock_opt(a, C2O_SO_TTL, &v, 4, 1)) == C2O_EINVAL, "a bad TTL", 0);
    v = 2;
    T(sys_sock_opt(a, C2O_SO_BROADCAST, &v, 4, 1) == C2O_EINVAL &&
      sys_sock_opt(a, C2O_SO_NONBLOCK, &v, 4, 1) == C2O_EINVAL, "not 0 or 1", 0);
    v = 200;
    T(sys_sock_opt(a, C2O_SO_IFINDEX, &v, 4, 1) == C2O_ENODEV &&
      (v = 5000, sys_sock_opt(a, C2O_SO_IFINDEX, &v, 4, 1)) == C2O_ENODEV, "no such interface", 0);
    T(sys_sock_opt(a, 77, &v, 4, 0) == C2O_EINVAL && sys_sock_opt(a, C2O_SO_TTL, &v, 8, 0) == C2O_EINVAL &&
      sys_sock_opt(a, C2O_SO_ERROR, &v, 4, 1) == C2O_EINVAL && sys_sock_opt(a, C2O_SO_TTL, &v, 4, 2) == C2O_EINVAL &&
      sys_sock_opt(a, C2O_SO_TTL, (void *)8, 4, 0) == C2O_EFAULT, "option calls", 0);
    v = 1;
    T(!sys_sock_opt(a, C2O_SO_NONBLOCK, &v, 4, 1) && sys_read(a, big, 1) == C2O_EAGAIN &&
      recvn(a, big, 1, 0) == C2O_EAGAIN, "non-blocking", 0);
    T(sys_sock_name(a, 2, &x, 32) == C2O_EINVAL && sys_sock_name(a, 0, (void *)8, 32) == C2O_EFAULT, "name calls", 0);
    memset(&x, 0xee, sizeof x);
    T(sys_sock_name(a, 0, &x, 4) == 32 && x.family == C2O_AF_INET && x.scope == 0xeeeeeeeeu, "a short name", x.scope);
    /* batches: bad memory takes nothing */
    T(!(r = sys_bind(a, &at, sizeof at)), "bind", r);
    long c = udp();
    T(sys_send_batch(c, &m, 0, 0) == C2O_EINVAL && sys_send_batch(c, &m, 65, 0) == C2O_EINVAL &&
      sys_send_batch(c, (void *)8, 1, 0) == C2O_EFAULT && sys_send_batch(c, &m, 1, 8) == C2O_EINVAL,
      "batch arguments", 0);
    m.buf = 8;
    T(sys_send_batch(c, &m, 1, 0) == C2O_EFAULT, "a bad buffer to send", 0);
    m.buf = U64(big), m.flags = 1;
    T(sys_send_batch(c, &m, 1, 0) == C2O_EINVAL, "message flags", 0);
    m.flags = 0, m.ctl_len = 1;
    T(sys_send_batch(c, &m, 1, 0) == C2O_EINVAL, "ancillary data", 0);
    m.ctl_len = 0, m.addr = 8;
    T(sys_send_batch(c, &m, 1, 0) == C2O_EFAULT, "a bad address pointer", 0);
    T(sendn(c, "kept", 4, &at) == 4, "send", 0);
    m = (struct c2o_sockmsg){ .buf = 8, .len = 4 };
    T(sys_recv_batch(a, &m, 1, 0) == C2O_EFAULT, "a bad buffer to receive", 0);
    m = (struct c2o_sockmsg){ .buf = U64(big), .len = 4, .addr = 8, .addr_len = 32 };
    T(sys_recv_batch(a, &m, 1, 0) == C2O_EFAULT, "a bad address to fill", 0);
    T(sys_read(a, (void *)8, 4) == C2O_EFAULT, "a bad read", 0);
    T(sys_read(a, big, 8) == 4 && !memcmp(big, "kept", 4), "the datagram is still there", 0);
    sys_close(a);
    sys_close(c);
    OK("refusals ok");
}

static void batches(void) {
    long a = bound(5003), c = udp(), r;
    struct c2o_sockaddr at = lo(5003), who[8];
    struct c2o_sockmsg m[8];
    static char b[8][16];
    for (int i = 0; i < 8; i++) {
        b[i][0] = (char)('a' + i);
        m[i] = (struct c2o_sockmsg){ .buf = U64(b[i]), .len = (uint64_t)(i + 1), .addr = U64(&at), .addr_len = 32 };
    }
    T((r = sys_send_batch(c, m, 8, 0)) == 8 && m[7].done == 8, "send 8", r);
    for (int i = 0; i < 8; i++)
        m[i] = (struct c2o_sockmsg){ .buf = U64(b[i]), .len = 16, .addr = U64(&who[i]), .addr_len = 32, .flags = 7 };
    memset(b, 0, sizeof b);
    T((r = sys_recv_batch(a, m, 5, 0)) == 5, "receive 5", r);
    T((r = sys_recv_batch(a, m + 5, 3, 0)) == 3, "receive 3", r);
    for (int i = 0; i < 8; i++)
        T(b[i][0] == 'a' + i && m[i].done == (uint64_t)i + 1 && !m[i].flags && who[i].port == port_of(c), "in order",
          i);
    /* fewer than asked for: no waiting for the rest */
    T(sendn(c, "one", 3, &at) == 3 && (r = sys_recv_batch(a, m, 8, 0)) == 1, "one of 8", r);
    /* the third can't go: two did */
    for (int i = 0; i < 4; i++) m[i] = (struct c2o_sockmsg){ .buf = U64(b[i]), .len = 1, .addr = U64(&at),
        .addr_len = 32 };
    m[2].len = C2O_DGRAM_MAX + 1;
    T((r = sys_send_batch(c, m, 4, 0)) == 2 && sys_send_batch(c, m + 2, 2, 0) == C2O_EMSGSIZE, "stops at the bad one",
      r);
    T(recvn(a, big, 4, 0) == 1 && recvn(a, big, 4, 0) == 1 && recvn(a, big, 4, C2O_MSG_DONTWAIT) == C2O_EAGAIN,
      "two came", 0);
    /* an error behind datagrams waits for the next call: the peer answers and
     * then goes away (the pause: as in calls) */
    sys_sleep_ms(1100);
    T(!sys_connect(c, &at, 32) && sys_write(c, "1", 1) == 1 && recvn(a, big, 4, 0) == 1, "ask", 0);
    T(sendn(a, "2", 1, &from) == 1 && !sys_close(a) && sys_write(c, "3", 1) == 1, "answer and go", 0);
    for (int i = 0; i < 4; i++) m[i] = (struct c2o_sockmsg){ .buf = U64(b[i]), .len = 16 };
    r = sys_recv_batch(c, m, 4, 0);
    T(r == C2O_ECONNREFUSED && sys_recv_batch(c, m, 4, 0) == 1 && b[0][0] == '2', "the error first, then the answer",
      r);
    for (int i = 0; i < 4; i++) m[i] = (struct c2o_sockmsg){ .buf = U64(b[i]), .len = 1 };
    r = sys_send_batch(c, m, 4, 0);
    T(r == 1, "a batch stops when a datagram was refused", r);
    T(sys_send_batch(c, m + 1, 3, 0) == C2O_ECONNREFUSED, "and the next call says why", 0);
    sys_close(c);
    OK("batches ok");
}

static void echo(void) {
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, 0), r;
    struct c2o_sockaddr at = lo(77);
    T(fd >= 0, "an echo socket", fd);
    fill(big, 1000, 5);
    T((r = sendn(fd, big, 1000, &at)) == 1000, "ask", r);
    T((r = recvt(fd, back, sizeof back, 2000)) == 1000 && same(back, 1000, 5) && from.port == 77 && from.addr[0] == 127,
      "the answer", r);
    /* another's identifier is another's */
    struct c2o_sockaddr n;
    sys_sock_name(fd, C2O_NAME_LOCAL, &n, sizeof n);
    long g = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, C2O_SOCK_NONBLOCK);
    T(n.port && sys_bind(g, &n, sizeof n) == C2O_EADDRINUSE, "an identifier in use", n.port);
    n = net_v4(0, 0, 0, 0, 5);
    T(!sys_bind(g, &n, sizeof n), "a small identifier needs no privilege", 0);
    T(sendn(fd, "x", 1, &at) == 1 && sys_read(g, back, 9) == C2O_EAGAIN && recvt(fd, back, 9, 2000) == 1,
      "whose answer", 0);
    sys_close(fd);
    sys_close(g);
    OK("echo ok");
}

/* ---- waiting and closing ---- */
static uint8_t stacks[16][STK] __attribute__((aligned(16)));
static long start(int (*fn)(void *), void *arg, int slot) {
    long t = thread_start(fn, arg, stacks[slot], STK, 0, 0, 0);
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
static int batch_reader(void *fd) {
    char b[8];
    struct c2o_sockmsg m = { .buf = U64(b), .len = 8 };
    return (int)sys_recv_batch((long)fd, &m, 1, 0);
}
static void on_usr1(int sig, struct c2o_siginfo *i, struct c2o_ucontext *u) { (void)sig; (void)i; (void)u; }

static void waiting(void) {
    long c = udp(), r;
    struct c2o_sockaddr at = lo(5004);
    /* a blocked read gets its datagram */
    long a = bound(5004), t = start(reader, (void *)a, 0);
    sys_sleep_ms(30);
    T(sendn(c, "wake", 4, &at) == 4 && (r = join(t)) == 4, "a blocked read", r);
    /* closing the only fd ends every blocked call, however many */
    long ts[6];
    for (int i = 0; i < 6; i++) ts[i] = start(i % 2 ? batch_reader : reader, (void *)a, i);
    sys_sleep_ms(50);
    T(!sys_close(a), "close under them", 0);
    for (int i = 0; i < 6; i++) T((r = join(ts[i])) == C2O_EBADF, "a read ended by close", r);
    /* a second fd keeps them */
    a = bound(5004);
    long d = sys_dup2(a, -1);
    T(d >= 0 && d != a, "dup", d);
    t = start(reader, (void *)a, 0);
    sys_sleep_ms(30);
    T(!sys_close(a), "close one of two", 0);
    sys_sleep_ms(30);
    T(sendn(c, "still", 5, &at) == 5 && (r = join(t)) == 5, "still reading", r);
    /* so does a message on its way to someone, until it is thrown away */
    int32_t ch[2], fds[1] = { (int32_t)d };
    T(!sys_channel_create(ch), "channel", 0);
    struct c2o_msg m = { 0, 0, U64(fds), 1, 0, 0 };
    t = start(reader, (void *)d, 0);
    sys_sleep_ms(30);
    T(!(r = sys_channel_write(ch[0], &m, C2O_CHAN_MOVE)), "send the fd away", r);
    sys_sleep_ms(30);
    T(sendn(c, "third", 5, &at) == 5 && (r = join(t)) == 5, "reading while it travels", r);
    int32_t got[1];
    struct c2o_msg g = { 0, 0, U64(got), 1, 0, 0 };
    T(!(r = sys_channel_read(ch[1], &g, 0)) && port_of(got[0]) == 5004, "it arrived", r);
    t = start(reader, (void *)(long)got[0], 0);
    sys_sleep_ms(30);
    fds[0] = got[0];
    T(!sys_channel_write(ch[0], &m, C2O_CHAN_MOVE), "away again", 0);
    sys_sleep_ms(30);
    sys_close(ch[0]);
    sys_close(ch[1]);
    T((r = join(t)) == C2O_EBADF, "ended when the message was thrown away", r);
    /* a signal ends one */
    a = bound(5004);
    T(!set_handler(C2O_SIGUSR1, on_usr1, 0, 0), "handler", 0);
    t = start(reader, (void *)a, 0);
    sys_sleep_ms(30);
    T(!sys_tkill(t, C2O_SIGUSR1) && (r = join(t)) == C2O_EINTR, "a read ended by a signal", r);
    /* wait_many: a timer first, then the datagram; a closed fd stays waited on */
    T(!ready(a, C2O_WAIT_READ, now() + 20 * MS), "the deadline", 0);
    T(sendn(c, "x", 1, &at) == 1 && ready(a, C2O_WAIT_READ, ~0ull) == C2O_WAIT_READ && recvn(a, big, 1, 0) == 1,
      "ready", 0);
    sys_close(a);
    sys_close(c);
    OK("waiting and closing ok");
}

/* ---- limits, children, people ---- */
static long start_as(const char *mode, uint32_t uid, uint64_t privs, const int32_t *map, long nmap) {
    static char args[64];
    size_t a = sizeof N, b = strlen(mode) + 1;
    memcpy(args, N, a);
    memcpy(args + a, mode, b);
    struct c2o_cred c = { .uid = uid, .gid = 100, .privs = privs, .session = 7 };
    static const char path[] = "/bin/nettest";
    struct c2o_spawnx_cred q = { .f = { .x = { .path = U64(path), .path_len = sizeof path - 1, .args = U64(args),
        .args_len = a + b,
                                               .flags = C2O_SPAWNX_CRED | (map ? C2O_SPAWNX_FDMAP : 0) },
                                        .map = U64(map), .map_len = (uint64_t)nmap }, .cred = U64(&c) };
    return sys_spawnx(&q.f.x);
}
static void finish(long pid, const char *what) {
    int st = 0;
    T(pid > 0, what, pid);
    T(sys_wait(pid, &st, 0) == pid && !st, what, st);
}

static void people(void) {
    /* fd 3 is the socket: a child reads and answers on it */
    long a = bound(5005), c = udp();
    struct c2o_sockaddr at = lo(5005);
    int32_t map[4] = { 0, 1, 2, (int32_t)a };
    long pid = start_as("child", 1000, 0, map, 4);
    T(sendn(c, "to the child", 12, &at) == 12 && recvt(c, big, 64, 5000) == 12 && !memcmp(big, "TO THE CHILD", 12),
      "a child's socket", 0);
    finish(pid, "the child");
    /* Ann waits on 5005 meanwhile; Bob tries to get at it, and at the setup */
    finish(start_as("bob", 1001, 0, 0, 0), "somebody without privileges");
    T(sendn(c, "ann's", 5, &at) == 5 && recvn(a, big, 64, C2O_MSG_DONTWAIT) == 5, "only the owner's", 0);
    finish(start_as("netadmin", 1002, C2O_PRIV_NET_ADMIN, 0, 0), "a network administrator");
    /* Processes that take all the sockets they can get and keep them: 64
     * each, but 96 for all of one person's, so that two people leave a third
     * some. Everybody ends at 224 (two are ours): the last 32 are for
     * administrators. */
    static const struct { uint32_t uid; long gets; } takes[] = {
        { 1000, C2O_SOCK_PROC }, { 1000, C2O_SOCK_USER - C2O_SOCK_PROC }, { 1000, 0 },
        { 1001, C2O_SOCK_PROC }, { 1001, C2O_SOCK_USER - C2O_SOCK_PROC }, { 1001, 0 },
        { 1002, 224 - 2 - 2 * C2O_SOCK_USER }, { 1003, 0 },
    };
    enum { TAKES = sizeof takes / sizeof takes[0] };
    long holds[TAKES];
    struct c2o_sockaddr back_to[TAKES];
    for (int i = 0; i < TAKES; i++) {
        holds[i] = start_as(takes[i].gets ? "hold" : "nothing", takes[i].uid, 0, 0, 0);
        if (!takes[i].gets) {
            finish(holds[i], "somebody who gets no socket");
            continue;
        }
        T(holds[i] > 0 && recvt(a, big, 64, 15000) == 1 && big[0] == takes[i].gets, "a person's sockets", big[0]);
        back_to[i] = from;
    }
    long more[20];
    for (int i = 0; i < 20; i++) T((more[i] = udp()) >= 0, "a socket for the administrator", more[i]);
    for (int i = 0; i < 20; i++) sys_close(more[i]);
    for (int i = 0; i < TAKES; i++) {
        if (!takes[i].gets) continue;
        T(sendn(a, "ok", 2, &back_to[i]) == 2, "go on", 0);
        finish(holds[i], "people with sockets");
    }
    /* What somebody opened as an administrator is not in their own count. */
    pid = start_as("hold100", 1004, C2O_PRIV_NET_ADMIN, 0, 0);
    T(recvt(a, big, 64, 15000) == 1 && big[0] == 100, "an administrator's sockets", big[0]);
    struct c2o_sockaddr admin = from;
    finish(start_as("leave", 1004, 0, 0, 0), "the same person without the privilege");
    T(sendn(a, "ok", 2, &admin) == 2, "go on", 0);
    finish(pid, "an administrator with sockets");
    sys_close(a);
    sys_close(c);
    /* a process that just ends, with sockets open and a thread waiting */
    finish(start_as("leave", 1000, 0, 0, 0), "a process that leaves");
    a = bound(5006);
    sys_close(a);
    OK("people ok");
}

static int child(void) {
    long r = recvn(3, big, 64, 0);
    T(r == 12, "the child's read", r);
    for (long i = 0; i < r; i++)
        if (big[i] >= 'a' && big[i] <= 'z') big[i] = (uint8_t)(big[i] - 32);
    T(sendn(3, big, (size_t)r, &from) == r, "the child's answer", 0);
    return 0;
}

static int hold(long most) {
    long k = 0, fd = 0, one = -1;
    while (k < most && (fd = udp()) >= 0) {
        one = fd;
        k++;
    }
    T((k == most || fd == C2O_EAGAIN) && one >= 0, "until there are no more", fd);
    struct c2o_sockaddr at = lo(5005);
    char many = (char)k;
    T(sendn(one, &many, 1, &at) == 1 && recvt(one, big, 9, 15000) == 2, "holding them", k);
    return 0;
}
static int nothing(void) {
    long fd = udp();
    T(fd == C2O_EAGAIN, "not one socket", fd);
    return 0;
}

static int leave(void) {
    for (int i = 0; i < 10; i++) T(udp() >= 0, "socket", i);
    long a = bound(5006);
    start(reader, (void *)a, 0);
    sys_sleep_ms(20);
    return 0;
}

static int bob(void) {
    struct c2o_sockaddr at = lo(5005), any = net_v4(0, 0, 0, 0, 5005);
    long a = udp();
    T(sys_bind(a, &at, 32) == C2O_EADDRINUSE && sys_bind(a, &any, 32) == C2O_EADDRINUSE, "ann's port", 0);
    /* ports under 1024 */
    any.port = 1023;
    T(sys_bind(a, &any, 32) == C2O_EPRIV, "port 1023", 0);
    any.port = 1;
    T(sys_bind(a, &any, 32) == C2O_EPRIV, "port 1", 0);
    any.port = 1024;
    T(!sys_bind(a, &any, 32), "port 1024", 0);
    /* looking is allowed, nothing else is */
    struct c2o_netif i = { .ifindex = 1 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && i.flags == (C2O_IF_UP | C2O_IF_LINK | C2O_IF_LOOPBACK) &&
      is(i.name, "lo0"), "lo0", i.flags);
    i = (struct c2o_netif){ .ifindex = 2, .set = C2O_IF_SET_UP };
    struct c2o_netaddr n = { .ifindex = 2, .prefix = 24, .addr = net_v4(10, 0, 0, 1, 0) };
    struct c2o_netroute r = { .ifindex = 2, .dst = net_v4(0, 0, 0, 0, 0) };
    struct c2o_netcount c;
    T(sys_net_config(C2O_NET_IF_SET, &i, sizeof i) == C2O_EPRIV, "switch it", 0);
    T(sys_net_config(C2O_NET_ADDR_ADD, &n, sizeof n) == C2O_EPRIV &&
      sys_net_config(C2O_NET_ADDR_DEL, &n, sizeof n) == C2O_EPRIV, "addresses", 0);
    T(sys_net_config(C2O_NET_ROUTE_ADD, &r, sizeof r) == C2O_EPRIV &&
      sys_net_config(C2O_NET_ROUTE_DEL, &r, sizeof r) == C2O_EPRIV, "routes", 0);
    T(sys_net_config(C2O_NET_COUNTERS, &c, sizeof c) == C2O_EPRIV, "counters", 0);
    /* and only so many sockets */
    long k = 1, fd;
    while ((fd = udp()) >= 0) k++;
    T(fd == C2O_EAGAIN && k == C2O_SOCK_PROC, "how many sockets", k);
    T(!sys_close(a) && udp() >= 0, "one closed, one more", 0);
    return 0;
}

static int netadmin(void) {
    struct c2o_sockaddr any = net_v4(0, 0, 0, 0, 67);
    long a = udp();
    T(!sys_bind(a, &any, 32), "port 67", 0);
    struct c2o_netif i = { .ifindex = 1, .set = C2O_IF_SET_UP };
    T(sys_net_config(C2O_NET_IF_SET, &i, sizeof i) == C2O_EINVAL, "lo0 stays", 0);
    i.ifindex = 9;
    T(sys_net_config(C2O_NET_IF_SET, &i, sizeof i) == C2O_ENODEV &&
      sys_net_config(C2O_NET_IF_GET, &i, sizeof i) == C2O_ENOENT, "no such one", 0);
    i.ifindex = 0;
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && i.ifindex == 1, "from the start", i.ifindex);
    T(sys_net_config(C2O_NET_IF_GET, &i, 8) == C2O_EINVAL &&
      sys_net_config(C2O_NET_IF_GET, (void *)8, sizeof i) == C2O_EFAULT &&
      sys_net_config(0, &i, sizeof i) == C2O_EINVAL && sys_net_config(10, &i, sizeof i) == C2O_EINVAL,
      "config arguments", 0);
    struct c2o_netaddr n = { .ifindex = 1 };
    T(!sys_net_config(C2O_NET_ADDR_GET, &n, sizeof n) && n.addr.addr[0] == 127 && n.prefix == 8, "lo0's address",
      n.prefix);
    n.n = 1;
    T(sys_net_config(C2O_NET_ADDR_GET, &n, sizeof n) == C2O_ENOENT, "its last", 0);
    struct c2o_netroute r = { 0 };
    T(!sys_net_config(C2O_NET_ROUTE_GET, &r, sizeof r) && r.flags == C2O_ROUTE_CONNECTED && !r.gateway.family,
      "a route", r.flags);
    static struct c2o_netcount c[160];
    long k = sys_net_config(C2O_NET_COUNTERS, c, sizeof c), seen = 0;
    for (long j = 0; j < k; j++) seen += is(c[j].name, "udp_rx") && c[j].value;
    T(k > 70 && k < 160 && seen == 1 && is(c[0].name, "rx_frames"), "counters", k);
    c[1].name[0] = 0;
    T(sys_net_config(C2O_NET_COUNTERS, c, sizeof c[0]) == k && !c[1].name[0] &&
      sys_net_config(C2O_NET_COUNTERS, 0, 0) == k, "as many as fit", 0);
    /* the limit is not this one's: but there is an end */
    long m = 0, fd;
    while ((fd = udp()) >= 0) m++;
    T((fd == C2O_EAGAIN || fd == C2O_EMFILE) && m > 200, "more sockets", m);
    return 0;
}

static int local(void) {
    calls();
    refusals();
    batches();
    echo();
    waiting();
    people();
    return 0;
}

/* ---- stress: threads on shared sockets ---- */
#define SHARED 6
#define BEFORE (100 * 1000ull)       /* ns */
static long shared[SHARED];
static uint64_t closed_at[SHARED];       /* when its last socket was closed */
static volatile uint32_t moved, met, ended;
static volatile int stop;
static int worker(void *arg) {
    unsigned seed = (unsigned)(uintptr_t)arg * 7919 + 1;
    char b[300];
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        seed = seed * 1103515245u + 12345;
        unsigned k = seed >> 16;
        long fd = __atomic_load_n(&shared[k % SHARED], __ATOMIC_ACQUIRE);
        if (fd < 0) {                       /* between two sockets */
            sys_yield();
            continue;
        }
        struct c2o_sockaddr to = lo(6000 + k / 7 % SHARED);
        long r;
        switch (k / 64 % 6) {
        case 0:
        case 1: r = sendn(fd, b, k % 300, &to); break;
        case 2: {
            uint64_t t0 = now();
            r = sys_read((int)fd, b, sizeof b);
            /* In the call well before this socket was closed, and told so by
             * the close: it was blocked, not late. */
            if (r == C2O_EBADF && t0 + BEFORE < __atomic_load_n(&closed_at[k % SHARED], __ATOMIC_ACQUIRE))
                __atomic_fetch_add(&ended, 1, __ATOMIC_RELAXED);
            break;
        }
        case 3: {
            struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)fd, 0, 0, 0 };
            r = sys_wait_many(&w, 1, now() + 2 * MS, 0);
            break;
        }
        case 4: r = sys_send_batch(fd, &(struct c2o_sockmsg){ .buf = U64(b), .len = 9, .addr = U64(&to),
            .addr_len = 32 }, 1, 0); break;
        default: {
            struct c2o_sockmsg m = { .buf = U64(b), .len = sizeof b };
            r = sys_recv_batch(fd, &m, 1, C2O_MSG_DONTWAIT);
        }
        }
        if (r > 0) __atomic_fetch_add(&moved, 1, __ATOMIC_RELAXED);
        else if (r == C2O_EBADF) __atomic_fetch_add(&met, 1, __ATOMIC_RELAXED);
        else if (r && r != C2O_EAGAIN && r != C2O_ENOMEM && r != C2O_ENOTSOCK) return (int)r;
    }
    return 0;
}

static uint64_t counter(const char *name) {
    static struct c2o_netcount c[160];
    long k = sys_net_config(C2O_NET_COUNTERS, c, sizeof c);
    for (long i = 0; i < k && i < 160; i++)
        if (is(c[i].name, name)) return c[i].value;
    fail(N, name, k);
}

/* One byte at a time to n ports from first on, until no queue takes another:
 * what is left then is only what the queues have for themselves. */
static void stuff(long fd, unsigned first, long n) {
    for (uint64_t full = counter("rq_full"), was;; ) {
        for (long i = 0; i < n; i++) {
            struct c2o_sockaddr to = lo(first + (unsigned)i);
            long r = sendn(fd, "x", 1, &to);
            T(r == 1, "a small one", r);
        }
        was = full;
        if ((full = counter("rq_full")) - was == (uint64_t)n) return;
    }
}

static int stress(void) {
    long t[12];
    for (int i = 0; i < SHARED; i++) shared[i] = bound(6000 + (unsigned)i);
    for (int i = 0; i < 12; i++) t[i] = start(worker, (void *)(uintptr_t)(i + 1), i);
    /* the sockets go and come under them, blocked reads or not */
    int rounds = 0;
    /* Until enough has happened; how long that takes is up to the machine. */
    uint64_t t0 = now();
    for (; now() < t0 + 1500 * MS || ((moved < 1000 || ended < 10) && now() < t0 + 10000 * MS); rounds++) {
        int i = rounds % SHARED;
        long old = shared[i];
        __atomic_store_n(&shared[i], -1, __ATOMIC_RELEASE);
        __atomic_store_n(&closed_at[i], now(), __ATOMIC_RELEASE);
        T(!sys_close(old), "close", old);
        struct c2o_sockaddr a = net_v4(0, 0, 0, 0, 6000 + (unsigned)i);
        long fd = udp(), r;
        T(fd >= 0, "socket", fd);
        /* Calls that still hold the old socket keep its port a moment
         * longer; and a worker that read the old number may use it now that
         * it is this one's, which gives it a port (then: another try). */
        while ((r = sys_bind(fd, &a, sizeof a))) {
            T(r == C2O_EADDRINUSE || r == C2O_EINVAL, "bind again", r);
            if (r == C2O_EINVAL) {
                sys_close(fd);
                T((fd = udp()) >= 0, "socket", fd);
            }
            sys_yield();
        }
        __atomic_store_n(&shared[i], fd, __ATOMIC_RELEASE);
        if (rounds % 16 == 0) sys_sleep_ms(1);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < SHARED; i++) sys_close(shared[i]);      /* and those who wait are ended */
    for (int i = 0; i < 12; i++) {
        long r = join(t[i]);
        T(!r, "a worker", r);
    }
    print("c2o: user: nettest: stress: ");
    print_num(rounds);
    print(" sockets, ");
    print_num(moved);
    print(" calls moved data, ");
    print_num(met);
    print(" met a closed one, ");
    print_num(ended);
    print(" of them blocked when it closed\n");
    /* Every worker came back, so no close left a read waiting. */
    T(moved && ended, "nothing happened", moved);
    /* 200 sockets nobody reads, filled from one: the machine lives. The last
     * of them get no large datagrams: a queue that has some leaves the others
     * as much as it holds itself, and small ones in empty queues take that. */
    static long many[200];
    int n = 0;
    while (n < 200 && (many[n] = udp()) >= 0) n++;
    long c = many[0];
    for (int i = 1; i < n; i++) {
        struct c2o_sockaddr a = lo(9800 + (unsigned)i);
        long r = sys_bind(many[i], &a, 32);
        T(!r, "bind many", r);
    }
    for (int round = 0; round < 70; round++)
        for (int i = 1; i < n - 20; i++) {
            struct c2o_sockaddr to = lo(9800 + (unsigned)i);
            long r = sendn(c, big, 1400, &to);
            T(r == 1400, "fill", r);
        }
    long a = bound(0);
    stuff(c, 9801, n - 1);
    struct c2o_sockaddr to = lo(port_of(a));
    T(sendn(c, big, 1472, &to) == 1472 && recvn(a, back, sizeof back, C2O_MSG_DONTWAIT) == 1472, "room for one more",
      last.done);
    for (int i = 0; i < n; i++) sys_close(many[i]);
    sys_close(a);
    OK("stress ok");
    return 0;
}

/* ---- without a device ---- */
static int none(void) {
    struct c2o_netif i = { .ifindex = 2 };
    T(sys_net_config(C2O_NET_IF_GET, &i, sizeof i) == C2O_ENOENT, "no interface", 0);
    struct c2o_sockaddr far = net_v4(10, 0, 2, 2, 9);
    long a = udp(), r = sendn(a, "x", 1, &far);
    T(r == C2O_ENETUNREACH, "no way out", r);
    T(sys_connect(a, &far, sizeof far) == C2O_ENETUNREACH, "no way to connect", 0);
    OK("no device ok");
    return 0;
}

/* c2o.net= with a gateway nobody can reach: refused, and nothing of it done. */
static int refused(void) {
    struct c2o_netif i = { .ifindex = 2 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && is(i.name, "net0") && !(i.flags & C2O_IF_UP), "net0 is off",
      i.flags);
    struct c2o_netaddr n = { .ifindex = 2 };
    T(sys_net_config(C2O_NET_ADDR_GET, &n, sizeof n) == C2O_ENOENT, "no address", n.prefix);
    struct c2o_netroute r = { .n = 1 };
    T(sys_net_config(C2O_NET_ROUTE_GET, &r, sizeof r) == C2O_ENOENT, "only lo0's route", r.ifindex);
    OK("refused setup ok");
    return 0;
}

/* ---- a machine with 10 MiB ---- */
static int small(void) {
    static long s[C2O_SOCK_PROC * 4];
    long n = 0, r;
    while (n < C2O_SOCK_PROC * 4 && (s[n] = udp()) >= 0) n++;
    /* a pool of 1280 KiB, 5/16 of it for a page and a bit for each */
    T(n > 90 && n < 110 && s[n] == C2O_EAGAIN, "fewer sockets", n);
    /* Every queue but the last is flooded; it still gets a whole frame's. */
    for (long i = 1; i < n; i++) {
        struct c2o_sockaddr a = lo(9000 + (unsigned)i);
        T(!(r = sys_bind(s[i], &a, sizeof a)), "bind", r);
    }
    for (int round = 0; round < 10; round++)
        for (long i = 1; i < n - 11; i++) {      /* ten get only small ones, as in stress */
            struct c2o_sockaddr a = lo(9000 + (unsigned)i);
            T((r = sendn(s[0], big, 1000, &a)) == 1000, "fill", r);
        }
    stuff(s[0], 9001, n - 2);
    struct c2o_sockaddr a = lo(9000 + (unsigned)n - 1);
    T((r = sendn(s[0], big, 1472, &a)) == 1472 && (r = recvn(s[n - 1], back, sizeof back, C2O_MSG_DONTWAIT)) == 1472,
      "the last socket's", r);
    for (long i = 1; i < n - 1; i++) sys_close(s[i]);
    fill(big, C2O_DGRAM_MAX, 1);
    T((r = sendn(s[0], big, C2O_DGRAM_MAX, &a)) == C2O_DGRAM_MAX &&
      (r = recvn(s[n - 1], back, sizeof back, C2O_MSG_DONTWAIT)) == C2O_DGRAM_MAX && same(back, C2O_DGRAM_MAX, 1),
      "the largest datagram", r);
    print("c2o: user: nettest: small: ");
    print_num(n);
    print(" sockets\n");
    OK("small machine ok");
    return 0;
}

/* ---- QEMU's user network ---- */
static struct c2o_sockaddr gw(unsigned port) { return net_v4(10, 0, 2, 2, port); }

/* One datagram there and back; UDP may lose, so a few tries. */
static void there_and_back(long fd, const struct c2o_sockaddr *to, size_t len, unsigned seed) {
    fill(big, len, seed);
    for (int tries = 0; tries < 5; tries++) {
        long r = sendn(fd, big, len, to);
        T(r == (long)len, "send to the host", r);
        while ((r = recvt(fd, back, sizeof back, 1000)) >= 0)
            if (r == (long)len && same(back, len, seed)) return;
        T(r == C2O_ETIMEDOUT, "the echo", r);
    }
    fail(N, "no echo of a datagram of", (long)len);
}

static int gateway(unsigned port) {
    struct c2o_netif i = { .ifindex = 2 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && is(i.name, "net0") && is(i.driver, "virtio-net") &&
      (i.flags & C2O_IF_UP) && (i.flags & C2O_IF_LINK) && i.mtu == 1500, "net0", i.flags);
    T(i.mac[0] == 0x52 && i.mac[1] == 0x54, "its number", i.mac[0]);
    long fd = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, 0), r;
    struct c2o_sockaddr to = gw(1);
    uint64_t best = ~0ull;
    for (unsigned s = 1; s <= 20; s++) {
        to.port = (uint16_t)s;
        uint64_t t = now();
        T((r = sendn(fd, "ping the gateway", 16, &to)) == 16, "ping", r);
        T((r = recvt(fd, back, 64, 3000)) == 16 && from.port == s && from.addr[3] == 2, "pong", r);
        t = now() - t;
        if (t < best) best = t;
    }
    sys_close(fd);
    print("c2o: user: nettest: 20 pings of the gateway, fastest ");
    print_num((long)(best / 1000));
    print(" us\n");
    fd = udp();
    to = gw(port);
    static const uint16_t sizes[] = { 0, 1, 17, 18, 19, 511, 512, 1471, 1472 };
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) there_and_back(fd, &to, sizes[k], k);
    T(last.ifindex == 2 && from.port == port && from.addr[0] == 10 && from.addr[3] == 2, "who answered", from.port);
    struct c2o_sockaddr n;
    /* connected: our address is chosen, a refusal comes back */
    T(!sys_connect(fd, &to, sizeof to) && sys_sock_name(fd, C2O_NAME_LOCAL, &n, 32) == 32 && n.addr[0] == 10 &&
      n.addr[3] == 15, "our address", n.addr[3]);
    T(sys_write(fd, "by write", 8) == 8 && recvt(fd, back, 64, 3000) == 8, "connected", 0);
    sys_close(fd);
    /* nobody has this address: three questions a second apart, then an error */
    fd = udp();
    struct c2o_sockaddr nobody = net_v4(10, 0, 2, 77, 9);
    uint64_t t = now(), arps = counter("tx_frames");
    T(!sys_connect(fd, &nobody, sizeof nobody) && sys_write(fd, "x", 1) == 1, "to nobody", 0);
    r = recvt(fd, back, 64, 8000);
    t = (now() - t) / MS;
    T(r == C2O_EHOSTUNREACH && t >= 2500 && counter("tx_frames") == arps + 3, "nobody there", t);
    sys_close(fd);
    T(!counter("udp_bad_checksum") && !counter("ip_bad_checksum") && !counter("net0.rx_bad") &&
      !counter("rx_bad_frame"), "clean frames", 0);
    OK("gateway ok");
    return 0;
}

/* Datagrams per second through the driver, both ways: WINDOW of them on the
 * way at a time. */
#define WINDOW 16
static int rate(unsigned port) {
    static uint8_t in[WINDOW][1500];
    struct c2o_sockmsg m[WINDOW];
    long fd = udp(), r;
    struct c2o_sockaddr to = gw(port);
    T(!sys_connect(fd, &to, sizeof to), "connect", 0);
    there_and_back(fd, &to, 1, 1);
    for (unsigned size = 64; size <= 1472; size += 1408) {
        uint64_t t0 = now(), sent = 0, got = 0;
        while (now() - t0 < 2000 * MS) {
            for (int i = 0; i < WINDOW; i++) m[i] = (struct c2o_sockmsg){ .buf = U64(big), .len = size };
            T((r = sys_send_batch(fd, m, WINDOW, 0)) > 0, "send", r);
            sent += (uint64_t)r;
            for (long left = r; left > 0; left -= r) {
                if (!ready(fd, C2O_WAIT_READ, now() + 200 * MS)) break;
                for (int i = 0; i < WINDOW; i++) m[i] = (struct c2o_sockmsg){ .buf = U64(in[i]), .len = sizeof in[i] };
                T((r = sys_recv_batch(fd, m, WINDOW, C2O_MSG_DONTWAIT)) > 0, "receive", r);
                got += (uint64_t)r;
            }
        }
        uint64_t us = (now() - t0) / 1000;
        print("c2o: user: nettest: rate: ");
        print_num(size);
        print(" bytes: ");
        print_num((long)(got * 1000000 / us));
        print(" datagrams/s each way, ");
        print_num((long)(got * size * 8 / us));
        print(" Mbit/s, ");
        print_num((long)(sent - got));
        print(" of ");
        print_num((long)sent);
        print(" lost\n");
        T(got * 2 > sent, "too many lost", got);
    }
    return 0;
}

/* Somebody without privileges looks at a real card. */
static int snoop(void) {
    struct c2o_netif i = { .ifindex = 2 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && is(i.name, "net0"), "net0", 0);
    T(!(i.mac[0] | i.mac[1] | i.mac[2] | i.mac[3] | i.mac[4] | i.mac[5]), "the card's number", i.mac[0]);
    i.set = C2O_IF_SET_UP, i.flags = 0;
    T(sys_net_config(C2O_NET_IF_SET, &i, sizeof i) == C2O_EPRIV, "switch it off", 0);
    return 0;
}

/* The MTU the device gives, and a smaller one of ours: fragments. */
static int mtu(unsigned port, unsigned want) {
    struct c2o_netif i = { .ifindex = 2 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && i.mtu == want && i.max_mtu == want, "the MTU", i.mtu);
    finish(start_as("snoop", 1000, 0, 0, 0), "a snoop");
    long fd = udp();
    struct c2o_sockaddr to = gw(port);
    i.set = C2O_IF_SET_MTU, i.mtu = want + 1;
    T(sys_net_config(C2O_NET_IF_SET, &i, sizeof i) == C2O_EINVAL, "more than the device's", 0);
    there_and_back(fd, &to, want - 28, 4);
    i.mtu = 600;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "a smaller one", 0);
    uint64_t f = counter("tx_frames");
    there_and_back(fd, &to, 1000, 9);
    T(counter("tx_frames") >= f + 2, "in pieces", 0);
    i.mtu = want;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "as it was", 0);
    /* switched off and on, address and route taken and given back */
    i.set = C2O_IF_SET_UP, i.flags = 0;
    long r;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i) && (r = sendn(fd, "x", 1, &to)) == C2O_ENETUNREACH,
      "switched off", r);
    i.flags = C2O_IF_UP;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "switched on", 0);
    there_and_back(fd, &to, 100, 2);
    struct c2o_netaddr a = { .ifindex = 2, .prefix = 24, .addr = net_v4(10, 0, 2, 15, 0) };
    T(sys_net_config(C2O_NET_ADDR_ADD, &a, sizeof a) == C2O_EEXIST, "the address again", 0);
    T(!sys_net_config(C2O_NET_ADDR_DEL, &a, sizeof a) && (r = sendn(fd, "x", 1, &to)) == C2O_ENETUNREACH,
      "no address", r);
    T(!sys_net_config(C2O_NET_ADDR_ADD, &a, sizeof a), "the address back", 0);
    there_and_back(fd, &to, 100, 3);
    struct c2o_netroute t = { .ifindex = 2, .dst = net_v4(0, 0, 0, 0, 0), .gateway = net_v4(10, 0, 2, 2, 0) };
    struct c2o_sockaddr far = net_v4(192, 0, 2, 1, 9);
    T((r = sys_connect(fd, &far, sizeof far)) == C2O_ENETUNREACH, "no default route", r);
    T(!(r = sys_net_config(C2O_NET_ROUTE_ADD, &t, sizeof t)) &&
      sys_net_config(C2O_NET_ROUTE_ADD, &t, sizeof t) == C2O_EEXIST, "a default route", r);
    T(!sys_connect(fd, &far, sizeof far), "with one", 0);
    T(!sys_net_config(C2O_NET_ROUTE_DEL, &t, sizeof t) &&
      sys_net_config(C2O_NET_ROUTE_DEL, &t, sizeof t) == C2O_ENOENT, "taken away", 0);
    t.gateway.port = 1;
    T(sys_net_config(C2O_NET_ROUTE_ADD, &t, sizeof t) == C2O_EINVAL, "a route with a port", 0);
    t.gateway.port = 0, t.prefix = 33;
    T(sys_net_config(C2O_NET_ROUTE_ADD, &t, sizeof t) == C2O_EINVAL, "a prefix of 33", 0);
    OK("mtu and setup ok");
    return 0;
}

/* The cable. */
static void wait_link(uint32_t want) {
    struct c2o_netif i = { .ifindex = 2 };
    for (uint64_t end = now() + 15000 * MS;; sys_sleep_ms(10)) {
        T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && (i.flags & C2O_IF_UP), "net0", i.flags);
        if ((i.flags & C2O_IF_LINK) == want) return;
        T(now() < end, "the link never changed", i.flags);
    }
}
/* The kernel tells the news a second late when there was much of it (the end
 * of the run before). */
static void wait_frames(uint64_t was, const char *what) {
    for (uint64_t end = now() + 15000 * MS; counter("tx_frames") == was; sys_sleep_ms(10)) T(now() < end, what, 0);
}
static int cable(unsigned port) {
    long fd = udp();
    struct c2o_sockaddr to = gw(port);
    there_and_back(fd, &to, 100, 1);
    OK("cable out, please");
    wait_link(0);
    /* Its answer can't come. A late one to an earlier question (a slow host
     * was asked twice) may have been here already. */
    long r = sendn(fd, "cable out", 9, &to);
    T(r == 9, "a send into the dark", r);
    while ((r = recvt(fd, back, sizeof back, 300)) != C2O_ETIMEDOUT)
        T(r >= 0 && !(r == 9 && !memcmp(back, "cable out", 9)), "an answer without a cable", r);
    uint64_t arps = counter("tx_frames");
    OK("cable in, please");
    wait_link(C2O_IF_LINK);
    wait_frames(arps, "the cable's return goes unnoticed");
    there_and_back(fd, &to, 100, 2);
    /* the address said again, the gateway asked for again, the question */
    T(counter("tx_frames") >= arps + 3, "announced again", counter("tx_frames") - arps);
    /* Out and in while the machine stands still: only one look afterwards,
     * and the link is up as before. */
    arps = counter("tx_frames");
    OK("cable bounce, please");
    wait_frames(arps, "a bounce goes unnoticed");
    there_and_back(fd, &to, 100, 3);
    T(counter("tx_frames") >= arps + 3, "all of it again", counter("tx_frames") - arps);
    /* 200 bounces in about a second: noticed, but not each of them, and the
     * interface is never seen down (wait_link looks). An announcement a time,
     * and none when the cable happens to be out just then: four at once, then
     * one a second, and one at the end, when it is in. */
    arps = counter("tx_frames");
    OK("cable wild, please");
    uint64_t t0 = now();
    wait_frames(arps, "none of many bounces is noticed");
    for (uint64_t end = now() + 3000 * MS; now() < end; sys_sleep_ms(10)) wait_link(C2O_IF_LINK);
    uint64_t said = counter("tx_frames") - arps, most = 4 + (now() - t0) / (1000 * MS) + 1;
    T(said <= most, "news without end", said);
    there_and_back(fd, &to, 100, 4);
    OK("cable ok");
    return 0;
}

/* The interface off and on: what waits for an address or for its other
 * fragments (30 s) goes at once, so that the kernel's test can count. */
static void forget(void) {
    struct c2o_netif i = { .ifindex = 2, .set = C2O_IF_SET_UP };
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "off", 0);
    i.flags = C2O_IF_UP;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "on", 0);
}

/* ---- a scripted peer (tests/boot/net/peer.py) at 10.0.2.2 ---- */
static int peer(void) {
    long fd = bound(9700), r;
    struct c2o_sockaddr to = gw(9700);
    /* It sends its broken frames after "go", then "done". */
    int go = 0;
    for (int tries = 0; tries < 20 && !go; tries++) {
        T((r = sendn(fd, "go", 2, &to)) == 2 || r == C2O_EHOSTUNREACH, "go", r);
        r = recvt(fd, back, 64, 1000);
        go = r == 7 && !memcmp(back, "started", 7);
    }
    T(go, "the peer doesn't answer", r);
    unsigned good = 0;
    for (;;) {
        r = recvt(fd, back, sizeof back, 20000);
        T(r >= 0, "a datagram from the peer", r);
        if (r == 4 && !memcmp(back, "done", 4)) break;
        T(r >= 4 && !memcmp(back, "good", 4), "a broken frame got through", r);
        good++;
    }
    print("c2o: user: nettest: peer: ");
    print_num(good);
    print(" good datagrams among ");
    print_num((long)counter("rx_frames"));
    print(" frames\n");
    T(good >= 20, "good ones", good);
    T(counter("udp_bad_checksum") && counter("ip_bad_header") && counter("ip_bad_checksum") &&
      counter("rx_other_type") &&
      counter("rx_not_for_us") && counter("reass_done") && counter("reass_overlap") && counter("ip_martian"),
      "each kind was met", 0);
    /* and the machine still talks */
    there_and_back(fd, &to, 1472, 8);
    forget();
    OK("peer ok");
    return 0;
}

/* 48 sockets nobody reads get all the peer can send; a 49th still talks. */
static int flood(void) {
    long fd = udp(), r = 0;
    struct c2o_sockaddr to = gw(9700);
    for (unsigned i = 0; i < 48; i++) bound(9701 + i);
    there_and_back(fd, &to, 100, 1);
    T(sendn(fd, "flood", 5, &to) == 5, "flood", 0);
    uint64_t t0 = now(), rx = counter("rx_frames");
    unsigned asked = 0, answered = 0;
    while (now() - t0 < 4000 * MS) {
        fill(big, 700, asked);
        T(sendn(fd, big, 700, &to) == 700, "ask", 0);
        r = recvt(fd, back, sizeof back, 200);
        answered += r == 700 && same(back, 700, asked);
        asked++;
    }
    print("c2o: user: nettest: flood: ");
    print_num((long)(counter("rx_frames") - rx));
    print(" frames in, ");
    print_num((long)counter("rq_full"));
    print(" refused by full queues, ");
    print_num((long)counter("net0.rx_nobuf"));
    print(" for want of memory, ");
    print_num(answered);
    print(" of ");
    print_num(asked);
    print(" questions answered\n");
    /* All of 5,858 when it was measured. Two in a hundred may get lost on
     * the way between two programs of a busy Mac; each costs 200 ms here. */
    T(counter("rq_full") > 1000 && !counter("net0.rx_nobuf"), "a flood", counter("net0.rx_nobuf"));
    T(asked >= 200 && (asked - answered) * 50 <= asked, "the 49th socket", asked - answered);
    /* let it end: the kernel's test counts pages next */
    for (uint64_t was = 0; was != counter("rx_frames"); sys_sleep_ms(500)) was = counter("rx_frames");
    OK("flood ok");
    return 0;
}

/* ---- two C2Os ---- */
static int serve(void) {
    long fd = bound(9700);
    OK("serving");
    for (;;) {
        long r = recvn(fd, back, sizeof back, 0);
        T(r >= 0, "serve", r);
        if (r == 3 && !memcmp(back, "bye", 3)) break;
        T(sendn(fd, back, (size_t)r, &from) == r, "answer", r);
    }
    sys_sleep_ms(200);
    OK("served");
    return 0;
}

static int talk(const char *addr) {
    struct c2o_sockaddr to;
    T(!net_parse(addr, &to), "the address", 0);
    long e = sys_socket(C2O_AF_INET, C2O_SOCK_DGRAM, C2O_PROTO_ICMP, 0), fd = udp(), r = -1;
    for (unsigned s = 1; s <= 60 && r != 5; s++) {       /* the other one is still booting */
        to.port = (uint16_t)s;
        T((r = sendn(e, "hello", 5, &to)) == 5 || r == C2O_EHOSTUNREACH, "ping", r);
        r = recvt(e, back, 64, 500);
    }
    T(r == 5, "no answer from the other machine", r);
    to.port = 9700;
    for (int i = 0;; i++) {                              /* nettest serve may not be there yet */
        T(sendn(fd, "?", 1, &to) == 1, "ask", 0);
        if (recvt(fd, back, 64, 500) == 1) break;
        T(i < 60, "nobody serves", 0);
    }
    /* up to the largest datagram: 45 fragments */
    static const uint16_t sizes[] = { 0, 1, 1472, 1473, 2952, 9000, 40000, C2O_DGRAM_MAX };
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) there_and_back(fd, &to, sizes[k], k);
    T(counter("reass_done") >= 5, "put together", counter("reass_done"));
    for (int i = 0; i < 3; i++) sendn(fd, "bye", 3, &to);
    sys_sleep_ms(200);
    OK("talk ok");
    return 0;
}

/* ---- a device that dies (ktest_net.c does it) ---- */
static int dead(void) {
    long fd = udp(), r = 1;
    struct c2o_sockaddr to = gw(9);
    for (uint64_t end = now() + 15000 * MS; now() < end && r > 0; sys_sleep_ms(1)) r = sendn(fd, big, 1400, &to);
    T(r == C2O_ENETUNREACH, "sending to a dead device", r);
    struct c2o_netif i = { .ifindex = 2 };
    T(!sys_net_config(C2O_NET_IF_GET, &i, sizeof i) && !(i.flags & (C2O_IF_UP | C2O_IF_LINK)), "it is down", i.flags);
    /* switched on again it stays dead, and nothing hangs or falls over */
    i.set = C2O_IF_SET_UP, i.flags = C2O_IF_UP;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "switch it on", 0);
    uint64_t bad = counter("net0.tx_bad");
    T(sendn(fd, "x", 1, &to) == 1 && counter("net0.tx_bad") > bad, "frames for it are dropped", 0);
    i.flags = 0;
    T(!sys_net_config(C2O_NET_IF_SET, &i, sizeof i), "and off", 0);
    struct c2o_sockaddr me = lo(port_of(fd));
    T(sendn(fd, "me", 2, &me) == 2 && recvn(fd, back, 9, C2O_MSG_DONTWAIT) == 2, "the loopback still works", 0);
    OK("dead device ok");
    return 0;
}

int main(int argc, char **argv) {
    const char *w = argc > 1 ? argv[1] : "local";
    unsigned long n = 0;
    const char *s = argc > 2 ? argv[2] : "0";
    if (is(w, "talk")) return talk(s);
    if (net_number(&s, 65535, &n)) return 2;
    if (is(w, "local")) return local();
    if (is(w, "child")) return child();
    if (is(w, "bob")) return bob();
    if (is(w, "netadmin")) return netadmin();
    if (is(w, "snoop")) return snoop();
    if (is(w, "leave")) return leave();
    if (is(w, "hold")) return hold(127);
    if (is(w, "hold100")) return hold(100);
    if (is(w, "nothing")) return nothing();
    if (is(w, "stress")) return stress();
    if (is(w, "none")) return none();
    if (is(w, "refused")) return refused();
    if (is(w, "small")) return small();
    if (is(w, "gw")) return gateway((unsigned)n);
    if (is(w, "rate")) return rate((unsigned)n);
    if (is(w, "mtu")) return mtu((unsigned)n, argc > 3 ? (unsigned)arg_num(2, argv + 2) : 1500);
    if (is(w, "link")) return cable((unsigned)n);
    if (is(w, "peer")) return peer();
    if (is(w, "flood")) return flood();
    if (is(w, "serve")) return serve();
    if (is(w, "dead")) return dead();
    print("nettest: see user/nettest.c for its words\n");
    return 2;
}
