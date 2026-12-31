/* Host tests of /bin/c2o as a whole: its own files (user/c2o) over calls
 * answered here, for what is hard to bring about on a machine: a disk that is
 * full, a kernel that has no memory, every kind of file on fd 1. Our own code. */
#include "check.h"
#define main c2o_main
#include "../../../user/c2o/main.c"
#undef main
#include "nets.h"

/* What the calls answer. */
static struct {
    long write_error;                          /* fd 1: after room bytes */
    size_t room;
    int once;                                  /* ... and after that there is room again */
    int nif;                                   /* interfaces; then if_error */
    long if_error, addr_error, route_error, counters;
    int out;                                   /* fd 1: CONSOLE... */
    int terminal;                              /* fd 0 */
    const char *peer;                          /* what the other end sends, once */
    size_t peer_n;
    const char *typed;
    long removed;
} k;
enum { CONSOLE, CONSOLE_WRITE_ONLY, DISK, PIPE, FILE_, TERMINAL };

static char got[3][1 << 16];
static size_t got_n[3];
long sys_write(int fd, const void *b, size_t n) {
    if (fd == 1 && k.write_error) {
        if (!k.room) {
            long e = k.write_error;
            if (k.once) k.write_error = 0;
            return e;
        }
        if (n > k.room) n = k.room;             /* a short write first */
        k.room -= n;
    }
    memcpy(got[fd] + got_n[fd], b, n);
    got[fd][got_n[fd] += n] = 0;
    return (long)n;
}
long sys_read(int fd, void *b, size_t n) {
    if (fd == 0) {
        size_t l = k.typed ? strlen(k.typed) : 0;
        CHECK(l <= n);
        if (l) memcpy(b, k.typed, l);
        k.typed = 0;
        return (long)l;
    }
    if (fd == 9) return 0;                      /* /dev/mounts: empty */
    CHECK(fd == 5 && k.peer_n <= n);
    size_t l = k.peer_n;
    memcpy(b, k.peer, l);
    k.peer_n = 0;
    return (long)l;
}
/* The console is number 2 of file system 7, the disk another device in it. */
long sys_fstatx(long fd, struct c2o_statx *st) {
    CHECK(fd == 1);
    memset(st, 0, sizeof *st);
    st->type = k.out == PIPE ? C2O_T_PIPE : k.out == FILE_ ? C2O_T_FILE : C2O_T_DEV;
    st->dev = k.out == FILE_ ? 3 : 7;           /* the file has the console's number, elsewhere */
    st->ino = k.out == DISK ? 40 : k.out == TERMINAL ? 41 : 2;
    return 0;
}
long sys_statx(const char *path, size_t len, long flags, struct c2o_statx *st) {
    CHECK(len == 12 && !memcmp(path, "/dev/console", 12) && !flags);
    memset(st, 0, sizeof *st);
    st->type = C2O_T_DEV;
    st->dev = 7;
    st->ino = 2;
    return 0;
}
long sys_devctl(long fd, uint32_t op, void *arg, size_t len) {
    CHECK(op == C2O_DEVCTL_TTY_FOREGROUND && len == 4 && *(int32_t *)arg == -1);     /* changes nobody's place */
    if (fd == 0) return k.terminal ? C2O_ESRCH : C2O_EINVAL;
    return k.out == CONSOLE || k.out == TERMINAL ? C2O_ESRCH : k.out == CONSOLE_WRITE_ONLY ? C2O_EBADF
         : k.out == DISK ? C2O_ENOSYS : C2O_EINVAL;
}
long sys_net_config(long op, void *arg, size_t len) {
    (void)len;
    if (op == C2O_NET_IF_GET) {
        struct c2o_netif *i = arg;
        if ((int)i->ifindex > k.nif) return k.if_error;
        snprintf(i->name, sizeof i->name, "net%u", i->ifindex);
        return 0;
    }
    if (op == C2O_NET_ADDR_GET) return k.addr_error;
    if (op == C2O_NET_ROUTE_GET) return k.route_error;
    if (k.counters > 0) {
        struct c2o_netcount *c = arg;
        strcpy(c->name, "rx");
        c->value = 3;
    }
    return k.counters;
}
static uint64_t clock_now;
long sys_clock_ns(long c) { (void)c; return (long)(clock_now += 1000); }
long sys_socket(long a, long b, long c, long d) { (void)a, (void)b, (void)c, (void)d; return 5; }
long sys_connect(long f, const struct c2o_sockaddr *a, size_t l) { (void)f, (void)a, (void)l; return 0; }
long sys_connect_until(long f, const struct c2o_sockaddr *a, size_t l, long g, uint64_t d) { (void)f, (void)a, (void)l, (void)g, (void)d; return 0; }
long sys_bind(long f, const struct c2o_sockaddr *a, size_t l) { (void)f, (void)a, (void)l; return 0; }
long sys_listen(long f, long b) { (void)f, (void)b; return 0; }
long sys_accept(long f, struct c2o_sockaddr *p, size_t l, long g, uint64_t d) { (void)f, (void)p, (void)l, (void)g, (void)d; return 5; }
long sys_shutdown(long f, long h) { (void)f, (void)h; return 0; }
long sys_close(long f) { (void)f; return 0; }
long sys_wait_many(const struct c2o_wait *w, long n, uint64_t d, long f) {
    (void)n, (void)d, (void)f;
    ((struct c2o_wait *)(uintptr_t)w)[0].got = C2O_WAIT_READ;
    return 1;
}
long sys_send_batch(long f, struct c2o_sockmsg *m, long n, long g) { (void)f, (void)m, (void)n, (void)g; return C2O_EHOSTUNREACH; }
long sys_recv_batch(long f, struct c2o_sockmsg *m, long n, long g) { (void)f, (void)m, (void)n, (void)g; return C2O_EHOSTUNREACH; }
long sys_open(const char *p, size_t l, long f) { (void)p, (void)l, (void)f; return 9; }
long sys_statfs(const char *p, size_t l, struct c2o_statfs *st) {
    (void)p;
    memset(st, 0, sizeof *st);
    st->total_bytes = 1000;
    return l == 5 ? C2O_ENOENT : 0;             /* "/nope" */
}
long sys_mount(const char *s, size_t sl, const char *p, size_t pl, long kind, long f) { (void)s, (void)sl, (void)p, (void)pl, (void)kind, (void)f; return 0; }
long sys_umount(const char *p, size_t l, long f) { (void)p, (void)l, (void)f; return 0; }
long sys_sync(void) { return 0; }
long sys_pack_list(struct c2o_packinfo *p, long max) { (void)p, (void)max; return 0; }
long sys_pack_install(const char *p, size_t l) { (void)p, (void)l; return 0; }
long sys_pack_remove(const char *p, size_t l) { (void)p, (void)l; k.removed++; return 0; }

static void quiet(void) {                      /* a machine where all is well */
    memset(&k, 0, sizeof k);
    k.nif = 2;
    k.if_error = k.addr_error = k.route_error = C2O_ENOENT;
    k.counters = 1;
}
static int go(const char *line) {
    static char buf[300];
    char *argv[20];
    int argc = 0;
    snprintf(buf, sizeof buf, "%s", line);
    for (char *t = strtok(buf, " "); t; t = strtok(0, " ")) argv[argc++] = t;
    argv[argc] = 0;
    for (int i = 0; i < 3; i++) got_n[i] = 0, got[i][0] = 0;
    return c2o_main(argc, argv);
}

/* What can't be written isn't done. */
static void full(void) {
    static const char *const line[] = { "c2o", "c2o version --json", "c2o net --json", "c2o disk /", "c2o packs", "c2o disk sync",
                                        "c2o help net ping", "netinfo", "df /", "hub list", "umount /x" };
    for (size_t i = 0; i < sizeof line / sizeof line[0]; i++) {
        quiet();
        CHECK(go(line[i]) == 0 && !got[2][0]);
        for (size_t room = 0; room < 6; room += 5) {
            quiet();
            k.write_error = C2O_ENOSPC;
            k.room = room;
            CHECK(go(line[i]) == 1);
            CHECK(got_n[1] == room);            /* and nothing behind the gap */
            if (line[i][1] == '2') CHECK(strstr(got[2], "couldn't be written") != 0);
            else CHECK(!got[2][0]);
        }
    }
    quiet();                                    /* room again later: still nothing behind the gap */
    k.nif = 60;
    CHECK(go("c2o net --json") == 0 && got_n[1] > 4000);
    k.write_error = C2O_ENOSPC;
    k.once = 1;
    CHECK(go("c2o net --json") == 1 && !got[1][0] && got[2][0]);
    quiet();
    k.write_error = C2O_ENOSPC;                 /* another error stays what it was */
    CHECK(go("c2o disk / /nope") == 4);
}

static void net(void) {
    quiet();
    CHECK(go("c2o net --json") == 0 && strstr(got[1], "\"counters\":{\"rx\":3}}\n"));
    k.counters = C2O_EPRIV;
    CHECK(go("c2o net --json") == 0 && strstr(got[1], "\"counters\":null}\n") && !got[2][0]);
    CHECK(go("c2o net") == 0 && !got[2][0]);
    /* Anything else is an error: the object is whole, and holds no word about
     * what isn't known. */
    k.counters = C2O_ENOMEM;
    CHECK(go("c2o net --json") == 1 && !strstr(got[1], "counters"));
    CHECK(got[1][got_n[1] - 2] == '}' && got[1][got_n[1] - 1] == '\n');
    CHECK(!strcmp(got[2], "{\"error\":{\"code\":\"failed\",\"message\":\"counters: out of memory\",\"hint\":\"End some programs, then try again.\"}}\n"));
    CHECK(go("c2o net") == 1 && strstr(got[2], "c2o net: counters: out of memory"));
    CHECK(go("netinfo") == 1 && strstr(got[1], "netinfo: counters: out of memory\n") && !got[2][0]);
    long *const e[] = { &k.if_error, &k.addr_error, &k.route_error };
    static const char *const part[] = { "interfaces", "addresses", "routes" };
    for (int i = 0; i < 3; i++) {
        quiet();
        *e[i] = C2O_ENOMEM;
        CHECK(go("c2o net --json") == 1 && strstr(got[2], part[i]) && got[1][got_n[1] - 2] == '}');
        CHECK(strstr(got[1], "\"name\":\"net2\"") && strstr(got[1], "\"counters\""));       /* what is known is there */
        CHECK(go("c2o net") == 1 && strstr(got[2], part[i]) && strstr(got[2], "out of memory"));
    }
    quiet();
    k.nif = 0;
    k.if_error = C2O_ENOSYS;
    CHECK(go("c2o net --json") == 1 && got[2][0]);
    /* netinfo said this, and nothing about the rest */
    quiet();
    k.if_error = C2O_ENOMEM;
    CHECK(go("netinfo") == 1 && strstr(got[1], "netinfo: out of memory\n"));
}

static void streams(void) {
    static const char sent[] = "\x89PNG\r\n\x1a\n\0\0\x1b[2J";
    static const char shown[] = "\\x89PNG\n\\x1a\n\\x00\\x00\\x1b[2J";
    static const char *const line[] = { "nc 1.2.3.4 5", "nc -l 5", "c2o net connect 1.2.3.4 5", "c2o net listen 5" };
    for (int out = CONSOLE; out <= TERMINAL; out++)
        for (int i = 0; i < 4; i++) {
            quiet();
            k.out = out;
            k.peer = sent;
            k.peer_n = sizeof sent - 1;
            CHECK(go(line[i]) == 0);
            if (out == DISK || out == PIPE || out == FILE_) CHECK(got_n[1] == sizeof sent - 1 && !memcmp(got[1], sent, got_n[1]));
            else CHECK(!strcmp(got[1], shown));
            k.peer_n = sizeof sent - 1;
            k.write_error = C2O_ENOSPC;
            CHECK(go(line[i]) == 1);
        }
}

static void question(void) {
    quiet();
    k.terminal = 1;
    k.typed = "y\n";
    CHECK(go("c2o packs remove a") == 0 && k.removed == 1);
    CHECK(!strcmp(got[1], "removed a\n"));      /* what a program would read */
    CHECK(!strcmp(got[2], "Remove the pack 'a'? This can't be undone. [y/N] "));
    k.typed = "n\n";
    CHECK(go("c2o packs remove a") == 1 && k.removed == 1 && !got[1][0]);
    CHECK(strstr(got[2], "[y/N] Nothing was changed.\n"));
}

int main(void) {
    full();
    net();
    streams();
    question();
    CHECK_DONE("c2o run");
}
