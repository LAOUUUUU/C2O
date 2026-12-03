/* K11b: channels. Our own code.
 *   chantest          every check below
 *   chantest child    fd 3 = a channel end: answer each message (echo its
 *                     bytes and fds) until the other end closes
 *   chantest say      fd 3 = a channel end: write one message and end */
#include "c2o.h"

#define N "chantest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)
#define NEVER (~0ull)
#define OK(s) print("c2o: user: chantest: " s "\n")

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static long send(long fd, const void *buf, size_t len, const int32_t *fds, int nfds, long flags) {
    struct c2o_msg m = { (uint64_t)(uintptr_t)buf, len, (uint64_t)(uintptr_t)fds, (uint64_t)nfds, 0, 0 };
    return sys_channel_write(fd, &m, flags);
}

static struct c2o_sender from;
static uint64_t got_len, got_fds;
static long recv(long fd, void *buf, size_t cap, int32_t *fds, int nfds) {
    struct c2o_msg m = { (uint64_t)(uintptr_t)buf, cap, (uint64_t)(uintptr_t)fds, (uint64_t)nfds,
                         (uint64_t)(uintptr_t)&from, sizeof from };
    long r = sys_channel_read(fd, &m, 0);
    got_len = m.len;
    got_fds = m.nfds;
    return r;
}

static uint32_t ready(long fd, uint32_t want, uint64_t deadline) {
    struct c2o_wait w = { C2O_WAIT_FD, want, (uint64_t)fd, 0, 0, 0 };
    long r = sys_wait_many(&w, 1, deadline, 0);
    if (r < 0) fail(N, "wait_many", r);
    return w.got;
}

static void chan(int32_t c[2]) {
    long r = sys_channel_create(c);
    if (r) fail(N, "create", r);
}

static void basics(void) {
    int32_t c[2];
    long r;
    char b[64];
    chan(c);
    struct c2o_stat st;
    if (sys_fstat(c[0], &st) || st.type != C2O_T_CHANNEL || !st.ino) fail(N, "fstat", st.type);
    if ((r = recv(c[0], b, sizeof b, 0, 0)) != C2O_EAGAIN) fail(N, "empty", r);
    if (ready(c[0], C2O_WAIT_READ | C2O_WAIT_WRITE, 0) != C2O_WAIT_WRITE) fail(N, "ready: empty", 0);
    if ((r = send(c[0], "hello", 5, 0, 0, 0)) || (r = send(c[0], "", 0, 0, 0, 0)) || (r = send(c[0], "bye", 3, 0, 0, 0)))
        fail(N, "send", r);
    if (ready(c[1], C2O_WAIT_READ, NEVER) != C2O_WAIT_READ) fail(N, "ready: a message", 0);
    if ((r = recv(c[1], b, 4, 0, 0)) != C2O_EMSGSIZE || got_len != 5 || got_fds) fail(N, "too small", r);
    if ((r = recv(c[1], b, sizeof b, 0, 0)) || got_len != 5 || memcmp(b, "hello", 5)) fail(N, "first", r);
    if (from.pid != sys_getpid() || from.tid != sys_gettid() || from.uid || from.session) fail(N, "sender", from.pid);
    if ((r = recv(c[1], b, 0, 0, 0)) || got_len) fail(N, "an empty message", r);
    if ((r = recv(c[1], b, sizeof b, 0, 0)) || got_len != 3 || memcmp(b, "bye", 3)) fail(N, "third", r);
    if ((r = send(c[1], "back", 4, 0, 0, 0)) || (r = recv(c[0], b, 64, 0, 0)) || got_len != 4) fail(N, "both ways", r);
    /* refusals */
    static char big[C2O_CHAN_BYTES + 1];
    if ((r = send(c[0], big, C2O_CHAN_BYTES + 1, 0, 0, 0)) != C2O_EMSGSIZE) fail(N, "too long", r);
    if ((r = send(c[0], big, 1, (int32_t *)big, C2O_CHAN_FDS + 1, 0)) != C2O_EMSGSIZE) fail(N, "too many fds", r);
    if ((r = send(c[0], (void *)8, 4, 0, 0, 0)) != C2O_EFAULT) fail(N, "bad bytes", r);
    if ((r = send(c[0], "x", 1, (int32_t *)8, 1, 0)) != C2O_EFAULT) fail(N, "bad fds", r);
    if ((r = send(c[0], "x", 1, 0, 0, 2)) != C2O_EINVAL) fail(N, "unknown flag", r);
    if ((r = send(1, "x", 1, 0, 0, 0)) != C2O_EINVAL) fail(N, "not a channel", r);
    if ((r = send(250, "x", 1, 0, 0, 0)) != C2O_EBADF) fail(N, "a closed fd", r);
    int32_t bad[2] = { c[0], 250 };
    if ((r = send(c[1], "x", 1, bad + 1, 1, 0)) != C2O_EBADF) fail(N, "carrying a closed fd", r);
    if ((r = send(c[1], "x", 1, bad, 1, 0)) != C2O_EINVAL) fail(N, "carrying its own end", r);
    if ((r = sys_channel_create((int32_t *)8)) != C2O_EFAULT) fail(N, "create: bad pointer", r);
    if ((r = sys_read(c[0], b, 1)) >= 0 || (r = sys_write(c[0], b, 1)) >= 0) fail(N, "read and write aren't for channels", r);
    /* a bad buffer leaves the message */
    if ((r = send(c[0], "stay", 4, 0, 0, 0))) fail(N, "send", r);
    if ((r = recv(c[1], (void *)8, 64, 0, 0)) != C2O_EFAULT) fail(N, "bad read buffer", r);
    if ((r = recv(c[1], b, 64, 0, 0)) || got_len != 4) fail(N, "the message stayed", r);
    /* full, then room */
    int n = 0;
    while (!(r = send(c[0], big, C2O_CHAN_BYTES, 0, 0, 0))) n++;
    if (r != C2O_EAGAIN || n != C2O_CHAN_QUEUE_BYTES / C2O_CHAN_BYTES) fail(N, "full", n);
    if (ready(c[0], C2O_WAIT_WRITE, 0)) fail(N, "ready: full", 0);
    if ((r = recv(c[1], big, sizeof big, 0, 0)) || got_len != C2O_CHAN_BYTES) fail(N, "the biggest message", r);
    if (ready(c[0], C2O_WAIT_WRITE, 0) != C2O_WAIT_WRITE) fail(N, "ready: room", 0);
    /* the other end closes: what was sent is still read, then EPIPE */
    sys_close(c[0]);
    while (n-- > 1)
        if ((r = recv(c[1], big, sizeof big, 0, 0))) fail(N, "sent before the close", r);
    if ((r = recv(c[1], b, sizeof b, 0, 0)) != C2O_EPIPE) fail(N, "closed: read", r);
    if ((r = send(c[1], "x", 1, 0, 0, 0)) != C2O_EPIPE) fail(N, "closed: write", r);
    if (ready(c[1], 0, NEVER) != C2O_WAIT_HUP) fail(N, "ready: closed", 0);
    sys_close(c[1]);
    OK("messages, refusals, limits, close ok");
}

static void handles(void) {
    int32_t c[2], p[2], in[4];
    long r;
    char b[16];
    chan(c);
    if (sys_pipe(p)) fail(N, "pipe", 0);
    if ((r = send(c[0], "w", 1, &p[1], 1, 0))) fail(N, "send a pipe", r);
    if ((r = recv(c[1], b, 16, in, 0)) != C2O_EMSGSIZE || got_fds != 1) fail(N, "no room for the fd", r);
    if ((r = recv(c[1], b, 16, in, 4)) || got_fds != 1 || in[0] == p[1]) fail(N, "a pipe's end", r);
    if (sys_write(in[0], "q", 1) != 1 || sys_read(p[0], b, 1) != 1 || b[0] != 'q') fail(N, "through the received end", 0);
    /* moved: the sender's is closed, so closing the last copy ends the pipe */
    sys_close(in[0]);
    if ((r = send(c[0], "m", 1, &p[1], 1, C2O_CHAN_MOVE))) fail(N, "move", r);
    if (sys_write(p[1], "x", 1) != C2O_EBADF) fail(N, "moved: still open here", 0);
    if (ready(p[0], 0, 0)) fail(N, "the queue holds the end", 0);
    /* a full table leaves the message */
    int32_t d[C2O_FD_MAX];
    int nd = 0;
    while ((r = sys_dup2(0, -1)) >= 0) d[nd++] = (int32_t)r;
    if (r != C2O_EMFILE) fail(N, "fill the table", r);
    if ((r = recv(c[1], b, 16, in, 4)) != C2O_EMFILE) fail(N, "no fds free", r);
    while (nd) sys_close(d[--nd]);
    /* a move that fails keeps the sender's fds */
    if ((r = send(c[0], "x", 1, (int32_t[]){ p[0], 250 }, 2, C2O_CHAN_MOVE)) != C2O_EBADF) fail(N, "bad move", r);
    if (ready(p[0], 0, 0)) fail(N, "kept after a failed move", 0);
    /* a move refused by the queue (the other end closed) keeps them too */
    int32_t z[2];
    chan(z);
    sys_close(z[1]);
    if ((r = send(z[0], "x", 1, &p[0], 1, C2O_CHAN_MOVE)) != C2O_EPIPE) fail(N, "move to a closed end", r);
    if (ready(p[0], 0, 0)) fail(N, "kept after a refused move", 0);
    sys_close(z[0]);
    /* closing the channel closes what it carried */
    sys_close(c[1]);
    if (ready(p[0], 0, NEVER) != C2O_WAIT_HUP) fail(N, "carried fds closed with the queue", 0);
    sys_close(c[0]);
    sys_close(p[0]);
    OK("descriptors ok");
}

/* The rules that stop cycles, seen from user space. */
static void rules(void) {
    int32_t a[2], b[2], c[2], in[4];
    long r;
    char buf[8];
    chan(a);
    chan(b);
    chan(c);
    if ((r = send(a[0], "", 0, &b[1], 1, 0))) fail(N, "send an end", r);
    if ((r = send(b[0], "", 0, &c[1], 1, 0)) != C2O_EAGAIN) fail(N, "ends to an end in flight", r);
    if ((r = send(b[0], "data", 4, 0, 0, 0))) fail(N, "data to an end in flight", r);
    if ((r = recv(a[1], buf, 8, in, 4)) || got_fds != 1) fail(N, "receive it", r);
    if ((r = send(b[0], "", 0, &c[1], 1, 0))) fail(N, "received: now ends may go", r);
    if ((r = send(a[0], "", 0, &b[1], 1, 0)) != C2O_EBUSY) fail(N, "an end whose queue holds ends", r);
    if ((r = recv(in[0], buf, 8, 0, 0)) || got_len != 4) fail(N, "the data came first", r);
    sys_close(in[0]);
    /* b[1]'s queue holds c[1]; every fd goes at exit: "all pages back" */
    /* a long chain thrown away at once: ends carried by queues carried by ... */
    for (int i = 0; i < 100; i++) {
        int32_t x[2], y[2];
        chan(x);
        chan(y);
        if ((r = send(x[0], "", 0, y, 2, C2O_CHAN_MOVE))) fail(N, "chain", r);
        sys_close(x[0]);
        sys_close(x[1]);
    }
    for (int i = 0; i < 2; i++) {
        sys_close(a[i]);
        sys_close(b[i]);
        sys_close(c[i]);
    }
    OK("no cycles ok");
}

static long spawn(const char *args, size_t len, long fd);

/* Quotas: what a process makes is charged to it even when nothing holds an
 * fd on it any more (the ends sit in a queue). */
static void quotas(void) {
    int32_t s[2], x[2];
    long r = 0;
    int n = 1;                                            /* s itself */
    chan(s);
    while (n < 4 * C2O_CHAN_PROC && !(r = sys_channel_create(x))) {
        n++;
        if ((r = send(s[0], "", 0, x, 2, C2O_CHAN_MOVE))) fail(N, "stash a channel", r);
    }
    if (r != C2O_EAGAIN || n != C2O_CHAN_PROC) fail(N, "channels per process", n);
    int32_t in[2];
    char b[4];
    if ((r = recv(s[1], b, 4, in, 2)) || got_fds != 2) fail(N, "take one back", r);
    sys_close(in[0]);
    sys_close(in[1]);
    if ((r = sys_channel_create(x))) fail(N, "room for one again", r);
    sys_close(x[0]);
    sys_close(x[1]);
    sys_close(s[0]);
    sys_close(s[1]);                                      /* and all the stashed ones go */
    if ((r = sys_channel_create(x))) fail(N, "everything given back", r);
    sys_close(x[0]);
    sys_close(x[1]);
    /* bytes: a process can't fill the machine's share: C2O_ENOMEM, not
     * "try again", and closing gives it all back */
    static char big[C2O_CHAN_BYTES];
    int32_t c[100][2];
    int chans = 0;
    for (r = 0; chans < 100 && r != C2O_ENOMEM; chans++) {
        chan(c[chans]);
        while (!(r = send(c[chans][0], big, sizeof big, 0, 0, 0))) {}
        if (r != C2O_EAGAIN && r != C2O_ENOMEM) fail(N, "fill", r);
    }
    if (r != C2O_ENOMEM) fail(N, "bytes per process", r);
    /* it is this process's share that is full, not the machine's */
    long pid = spawn("chantest\0big", sizeof "chantest\0big", -1);
    int st = 9;
    if (sys_wait(pid, &st, 0) != pid || st) fail(N, "another process can still send", st);
    /* reading gives the share back, without closing anything */
    int last = chans - 1;
    if ((r = recv(c[last][1], big, sizeof big, 0, 0)) || (r = recv(c[last][1], big, sizeof big, 0, 0))) fail(N, "read two", r);
    if ((r = send(c[last][0], big, sizeof big, 0, 0, 0))) fail(N, "the share came back on read", r);
    while (chans--) {
        sys_close(c[chans][0]);
        sys_close(c[chans][1]);
    }
    chan(x);
    if ((r = send(x[0], big, sizeof big, 0, 0, 0))) fail(N, "bytes given back", r);
    sys_close(x[0]);
    sys_close(x[1]);
    OK("quotas ok");
}

static long spawn(const char *args, size_t len, long fd) {
    static const char path[] = "/bin/chantest";
    int32_t map[4] = { 0, 1, 2, (int32_t)fd };   /* fd -1: none */
    struct c2o_spawnx_fds rq;
    memset(&rq, 0, sizeof rq);
    rq.x.path = (uint64_t)(uintptr_t)path;
    rq.x.path_len = sizeof path - 1;
    rq.x.args = (uint64_t)(uintptr_t)args;
    rq.x.args_len = len;
    rq.x.flags = C2O_SPAWNX_FDMAP;
    rq.map = (uint64_t)(uintptr_t)map;
    rq.map_len = 4;
    long pid = sys_spawnx(&rq.x);
    if (pid <= 0) fail(N, "spawn", pid);
    return pid;
}


static int child(void) {
    static char b[C2O_CHAN_BYTES];
    int32_t in[C2O_CHAN_FDS];
    for (;;) {
        long r = recv(3, b, sizeof b, in, C2O_CHAN_FDS);
        if (r == C2O_EPIPE) return 0;
        if (r == C2O_EAGAIN) {
            ready(3, C2O_WAIT_READ, NEVER);
            continue;
        }
        if (r) return 4;
        if ((r = send(3, b, got_len, in, (int)got_fds, C2O_CHAN_MOVE))) return 5;
    }
}

static void processes(void) {
    int32_t c[2], in[4];
    char b[64];
    long r, pid, me = sys_getpid();
    chan(c);
    pid = spawn("chantest\0child", sizeof "chantest\0child", c[1]);
    sys_close(c[1]);
    /* shared memory through a message and back */
    long s = sys_shm_create(4096, 0);
    int32_t sfd = (int32_t)s;
    volatile uint64_t *m = (volatile uint64_t *)sys_mmap(0, 4096, RW, C2O_MAP_SHARED, s, 0);
    m[0] = 0x5c20;
    if ((r = send(c[0], "shm", 3, &sfd, 1, 0))) fail(N, "send shm", r);
    if (ready(c[0], C2O_WAIT_READ, NEVER) != C2O_WAIT_READ) fail(N, "the answer", 0);
    if ((r = recv(c[0], b, 64, in, 4)) || got_fds != 1 || got_len != 3) fail(N, "the answer", r);
    if (from.pid != pid || from.pid == me) fail(N, "the sender is the child", from.pid);
    volatile uint64_t *m2 = (volatile uint64_t *)sys_mmap(0, 4096, RW, C2O_MAP_SHARED, in[0], 0);
    if ((long)m2 <= 0 || m2[0] != 0x5c20) fail(N, "the same pages came back", (long)m2);
    for (int i = 0; i < 2000; i++) {
        if ((r = send(c[0], &i, sizeof i, 0, 0, 0))) fail(N, "send", r);
        int back = -1;
        if (ready(c[0], C2O_WAIT_READ, (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC) + 10000000000ull) != C2O_WAIT_READ)
            fail(N, "a wakeup was lost", i);
        if ((r = recv(c[0], &back, sizeof back, 0, 0)) || back != i || from.pid != pid) fail(N, "echo", r);
    }
    sys_close(c[0]);
    int st = 9;
    if (sys_wait(pid, &st, 0) != pid || st) fail(N, "the child saw the close", st);
    /* a dead writer: what it wrote is still there, and says who */
    chan(c);
    pid = spawn("chantest\0say", sizeof "chantest\0say", c[1]);
    sys_close(c[1]);
    if (sys_wait(pid, &st, 0) != pid || st) fail(N, "say", st);
    if ((r = recv(c[0], b, 64, 0, 0)) || got_len != 2 || from.pid != pid) fail(N, "from a dead process", r);
    if ((r = recv(c[0], b, 64, 0, 0)) != C2O_EPIPE) fail(N, "then closed", r);
    sys_close(c[0]);
    /* killed while it waits: the other end hangs up */
    chan(c);
    pid = spawn("chantest\0child", sizeof "chantest\0child", c[1]);
    sys_close(c[1]);
    sys_sleep_ms(10);
    sys_kill(pid, C2O_SIGKILL);
    if (ready(c[0], 0, NEVER) != C2O_WAIT_HUP) fail(N, "killed peer", 0);
    sys_wait(pid, &st, 0);
    sys_close(c[0]);
    OK("processes, credentials, shared memory, 2000 echoes ok");
}

/* Threads on one set of channels: write (data, pipes, ends), read and close
 * at random. Nothing to check but that it ends and everything comes back. */
static int32_t ends[8];
static uint32_t stop;

static int rand_worker(void *arg) {
    uint64_t s = 0x9e3779b97f4a7c15ull * ((uint64_t)arg + 1);
    char b[256];
    int32_t in[C2O_CHAN_FDS];
    for (int i = 0; i < 1500; i++) {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        int32_t e = ends[s % 8];
        switch ((s >> 8) % 4) {
        case 0: {
            int32_t f[2] = { ends[(s >> 16) % 8], ends[(s >> 24) % 8] };
            send(e, b, (s >> 32) % 200, f, (int)((s >> 40) % 3), 0);
            break;
        }
        case 1: {
            int32_t c[2];
            if (sys_channel_create(c) == 0) {
                send(e, "n", 1, c, 2, (s >> 16) & 1 ? C2O_CHAN_MOVE : 0);
                if (!((s >> 16) & 1)) {
                    sys_close(c[0]);
                    sys_close(c[1]);
                }
            }
            break;
        }
        default:
            if (recv(e, b, sizeof b, in, C2O_CHAN_FDS) == 0) {
                /* got_fds is shared between threads: ask the table instead */
                for (int32_t k = 16; k < C2O_FD_MAX; k++)
                    if ((s >> 20) % 8 == 0) sys_close(k);
            }
        }
    }
    __atomic_add_fetch(&stop, 1, __ATOMIC_SEQ_CST);
    return 0;
}

static void stress(void) {
    for (int i = 0; i < 8; i += 2) chan(ends + i);
    long a = sys_mmap(0, 4 * STK, RW, C2O_MAP_ANON, -1, 0), t[4];
    if (a <= 0) fail(N, "stacks", a);
    for (long i = 0; i < 4; i++)
        if ((t[i] = thread_start(rand_worker, (void *)i, (char *)a + i * STK, STK, 0, 0, 0)) <= 0) fail(N, "thread", t[i]);
    for (int i = 0; i < 4; i++) {
        uint32_t v;
        if (sys_thread_join(t[i], &v, 0) != t[i] || v) fail(N, "join", v);
    }
    OK("stress ok");   /* every fd and message goes at exit */
}

int main(int argc, char **argv) {
    if (argc > 1 && is(argv[1], "child")) return child();
    if (argc > 1 && is(argv[1], "say")) return send(3, "hi", 2, 0, 0, 0) ? 1 : 0;
    if (argc > 1 && is(argv[1], "big")) {
        static char b[C2O_CHAN_BYTES];
        int32_t x[2];
        return sys_channel_create(x) || send(x[0], b, sizeof b, 0, 0, 0) ? 1 : 0;
    }
    basics();
    handles();
    rules();
    quotas();
    processes();
    stress();
    return 0;
}
