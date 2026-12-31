/* Users and permissions on the running system (U1). Our own code.
 *   permtest           as the system user: starts itself as two people and
 *                      checks what each may do (c2o.test=permissions)
 *   permtest ann|bob   one person's part
 *   permtest wait      sleeps until it is ended */
#include "c2o.h"

#define N "permtest"
#define T(ok, what, v) do { if (!(ok)) fail(N, what, (long)(v)); } while (0)
#define ANN 1000
#define BOB 1001

static int is(const char *a, const char *b) { return !strcmp(a, b); }

/* Start permtest mode as uid with these privileges: its pid or an error. */
static long start_as(const char *mode, uint32_t uid, uint64_t privs) {
    static char args[64];
    size_t a = sizeof N, b = strlen(mode) + 1;
    memcpy(args, N, a);
    memcpy(args + a, mode, b);
    struct c2o_cred c = { .uid = uid, .gid = 100, .privs = privs, .session = 7, .ngroups = 1, .groups = { 200 } };
    static const char path[] = "/bin/permtest";
    struct c2o_spawnx_cred q = { .f.x = { .path = (uint64_t)path, .path_len = sizeof path - 1, .args = (uint64_t)args,
                                          .args_len = a + b, .flags = C2O_SPAWNX_CRED }, .cred = (uint64_t)&c };
    return sys_spawnx(&q.f.x);
}
static void finish(long pid, int want, const char *what) {
    int st = 0;
    T(pid > 0, what, pid);
    T(sys_wait(pid, &st, 0) == pid && st == want, what, st);
}
static long put(const char *p, uint32_t mode) {
    long fd = sys_open_mode(p, strlen(p), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, mode);
    if (fd < 0) return fd;
    long r = sys_write(fd, "text\n", 5);
    sys_close(fd);
    return r == 5 ? 0 : r;
}
static long op(const char *p, long flags) {
    long fd = sys_open(p, strlen(p), flags);
    if (fd >= 0) sys_close(fd);
    return fd < 0 ? fd : 0;
}

/* An administrator who may install packs, and nothing else: the pack's
 * files are the system's, not theirs. */
static int admin(void) {
    struct c2o_statx x;
    long r = sys_pack_install(P("/share/packs/pktest-2.c2pack"));
    T(!r, "PACKS installs a pack", r);
    T(!(r = sys_statx(P("/packs/pktest"), 0, &x)) && !x.uid, "whose files it has", r ? r : (long)x.uid);
    T(put("/packs/pktest/mine", 0644) == C2O_EACCES, "write into it", 0);
    T(!(r = sys_pack_remove(P("pktest"))) && sys_statx(P("/packs/pktest"), 0, &x) == C2O_ENOENT, "remove it", r);
    /* SETCRED isn't there, so nobody else's name either */
    T(start_as("wait", ANN, C2O_PRIV_PACKS) == C2O_EPRIV, "SETCRED", 0);
    return 0;
}

static int ann(void) {
    struct c2o_cred c;
    T(!sys_getcred(&c) && c.uid == ANN && c.gid == 100 && !c.privs && c.session == 7 && c.ngroups == 1 && c.groups[0] == 200,
      "who I am", c.uid);
    T(sys_getcred((void *)8) == C2O_EFAULT, "getcred, bad pointer", 0);
    /* a message says who sent it, and the sender can't choose */
    int32_t ch[2];
    char hi[4] = "hi";
    struct c2o_sender from = { 0 };
    struct c2o_msg m = { (uint64_t)hi, 3, 0, 0, (uint64_t)&from, sizeof from };
    T(!sys_channel_create(ch) && !sys_channel_write(ch[0], &(struct c2o_msg){ (uint64_t)hi, 3, 0, 0, 0, 0 }, 0) &&
      !sys_channel_read(ch[1], &m, 0), "a message", 0);
    T(from.uid == ANN && from.gid == 100 && from.session == 7 && !from.privs && from.pid == sys_getpid(), "who sent it", from.uid);
    T(!put("/tmp/ann", 0600) && !sys_mkdir(P("/tmp/annd")), "my own files", 0);
    T(!put("/tmp/annd/open", 0644), "a file for all", 0);
    T(put("/bin/evil", 0755) == C2O_EACCES && put("/etc/x", 0644) == C2O_EACCES, "the system's directories", 0);
    T(sys_unlink(P("/bin/sh")) == C2O_EACCES, "remove the shell", 0);
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0777 };
    T(sys_setattr(P("/bin/sh"), 0, &a) == C2O_EPRIV, "chmod the shell", 0);
    return 0;
}
static int bob(void) {
    T(op("/tmp/ann", C2O_O_READ) == C2O_EACCES && op("/tmp/ann", C2O_O_WRITE) == C2O_EACCES, "ann's private file", 0);
    T(!op("/tmp/annd/open", C2O_O_READ) && op("/tmp/annd/open", C2O_O_WRITE) == C2O_EACCES, "ann's public file", 0);
    T(sys_unlink(P("/tmp/ann")) == C2O_EPRIV && put("/tmp/annd/mine", 0644) == C2O_EACCES, "ann's names", 0);
    /* what only a privilege opens */
    T(sys_pack_install(P("/share/none.c2pack")) == C2O_EPRIV, "install a pack", 0);
    T(sys_mount(P("/dev/vd0"), P("/tmp/annd"), C2O_FSK_C2FS, 0) == C2O_EPRIV && sys_umount(P("/dev"), 0) == C2O_EPRIV, "mount", 0);
    long r = op("/dev/vd0", C2O_O_READ);
    T(r == C2O_EPRIV || r == C2O_ENOENT, "the raw disk", r);
    r = op("/dev/display0", C2O_O_READ | C2O_O_WRITE);
    T(r == C2O_EPRIV || r == C2O_ENOENT, "the screen", r);
    T(op("/dev/console", C2O_O_READ) == C2O_EPRIV && op("/dev/console", C2O_O_WRITE) == C2O_EPRIV, "the console", 0);
    T(sys_thread_class(0, C2O_CLASS_URGENT) == C2O_EPRIV, "urgent threads", 0);
    T(start_as("wait", 0, 0) == C2O_EPRIV && start_as("wait", BOB, 0) == C2O_EPRIV, "become someone", 0);
    /* processes: pid 1's privileges, and ann's (its pid in a file) */
    char num[8] = { 0 };
    long fd = sys_open(P("/tmp/pid"), C2O_O_READ), pid = 0;
    T(fd >= 0 && sys_read(fd, num, 7) > 0, "the pid file", fd);
    for (int i = 0; num[i] >= '0' && num[i] <= '9'; i++) pid = pid * 10 + num[i] - '0';
    struct c2o_vmstats vs;
    T(sys_tkill(1, 0) == C2O_EPRIV || sys_tkill(1, 0) == C2O_ESRCH, "a system thread", 0);
    T(sys_kill(pid, C2O_SIGKILL) == C2O_EPRIV && sys_kill(pid, 0) == C2O_EPRIV, "ann's program", pid);
    T(sys_vm_stats(pid, &vs) == C2O_EPRIV && !sys_vm_stats(0, &vs), "ann's memory figures", 0);
    T(sys_kill(sys_getpid(), 0) == 0, "myself", 0);
    /* a file without x doesn't run; a copy with it does, as me */
    static const char *const args[] = { "/tmp/annd/open", 0 };
    T(spawnv("/tmp/annd/open", args) == C2O_EACCES, "run a text", 0);
    static const char *const hello[] = { "hello", 0 };
    pid = spawnv("/bin/hello", hello);
    int st;
    T(pid > 0 && sys_wait(pid, &st, 0) == pid && !st, "run a program", pid);
    /* /bin/c2o is one file for looking and for changing: it has my rights only */
    static const struct { const char *argv[6]; int ends; } c2o[] = {
        { { "c2o", "disk", "/tmp" }, 0 }, { { "c2o", "net", "--json" }, 0 }, { { "c2o", "packs" }, 0 },
        { { "c2o", "packs", "remove", "--yes", "pktest" }, 3 }, { { "c2o", "packs", "install", "/share/none.c2pack" }, 3 },
        { { "c2o", "disk", "mount", "/dev/vd0", "/tmp" }, 3 }, { { "c2o", "disk", "unmount", "--", "/dev" }, 3 },
        { { "umount", "/dev" }, 1 },
    };
    for (size_t i = 0; i < sizeof c2o / sizeof c2o[0]; i++) {
        pid = spawnv(i == 7 ? "/bin/umount" : "/bin/c2o", c2o[i].argv);
        T(pid > 0 && sys_wait(pid, &st, 0) == pid && st == c2o[i].ends, c2o[i].argv[1], pid > 0 ? st : pid);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && is(argv[1], "ann")) return ann();
    if (argc > 1 && is(argv[1], "bob")) return bob();
    if (argc > 1 && is(argv[1], "admin")) return admin();
    if (argc > 1) for (;;) sys_sleep_ms(1000);
    struct c2o_cred c;
    T(!sys_getcred(&c) && !c.uid && c.privs == C2O_PRIV_ALL && !c.session, "the system user", c.uid);
    finish(start_as("ann", ANN, 0), 0, "ann");
    long w = start_as("wait", ANN, 0);
    T(w > 0, "ann's program", w);
    char num[8];
    int k = 8;
    num[--k] = 0;
    for (long v = w; v; v /= 10) num[--k] = (char)('0' + v % 10);
    long fd = sys_open(P("/tmp/pid"), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC);
    T(fd >= 0 && sys_write(fd, num + k, strlen(num + k)) > 0 && !sys_close(fd), "the pid file", fd);
    finish(start_as("bob", BOB, 0), 0, "bob");
    finish(start_as("admin", ANN, C2O_PRIV_PACKS), 0, "admin");
    /* A program is opened as who will run it, not as who starts it: the
     * system's private one not for bob, bob's private one for bob. */
    char self[] = "/bin/permtest";
    struct c2o_setattr priv = { .mask = C2O_SET_MODE, .mode = 0700 }, all = { .mask = C2O_SET_MODE, .mode = 0755 };
    struct c2o_setattr his = { .mask = C2O_SET_UID, .uid = BOB }, back = { .mask = C2O_SET_UID, .uid = 0 };
    T(!sys_setattr(self, sizeof self - 1, 0, &priv), "make it private", 0);
    long s = start_as("wait", BOB, 0);
    T(s == C2O_EACCES, "a private program for bob", s);
    T(!sys_setattr(self, sizeof self - 1, 0, &his), "give it to bob", 0);
    T(start_as("wait", ANN, 0) == C2O_EACCES, "bob's program for ann", 0);
    s = start_as("wait", BOB, 0);
    T(s > 0 && !sys_kill(s, C2O_SIGTERM), "bob's program for bob", s);
    finish(s, C2O_STATUS_SIGNAL(C2O_SIGTERM), "bob's program ended");
    T(!sys_setattr(self, sizeof self - 1, 0, &back) && !sys_setattr(self, sizeof self - 1, 0, &all), "give it back", 0);
    T(start_as("wait", ANN, 1ull << 40) == C2O_EINVAL, "an unknown privilege", 0);
    T(!sys_kill(w, C2O_SIGTERM), "end ann's program", 0);
    finish(w, C2O_STATUS_SIGNAL(C2O_SIGTERM), "ann's program ended");
    /* execx can't change who one is */
    struct c2o_spawnx_cred q = { .f.x = { .path = (uint64_t)"/bin/hello", .path_len = 10, .flags = C2O_SPAWNX_CRED }, .cred = (uint64_t)&c };
    T(sys_execx(&q.f.x) == C2O_EINVAL, "execx as someone else", 0);
    T(!sys_unlink(P("/tmp/annd/open")) && !sys_unlink(P("/tmp/annd")) && !sys_unlink(P("/tmp/ann")) && !sys_unlink(P("/tmp/pid")),
      "clean up", 0);
    print("c2o: user: permtest: two people kept apart: files, programs, devices, packs, mounts ok\n");
    return 0;
}
