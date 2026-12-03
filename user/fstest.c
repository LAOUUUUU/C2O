/* Every file system call with good and bad arguments, from user space.
 * Works in /tmp/fstest and removes it at the end. Our own code. */
#include "c2o.h"

#define N "fstest"
#define T(cond, what, got) do { if (!(cond)) fail(N, what, (long)(got)); } while (0)

static long open_(const char *p, long fl) { return sys_open(p, strlen(p), fl); }
static long stat_(const char *p, struct c2o_stat *st) { return sys_stat(p, strlen(p), st); }
static long unlink_(const char *p) { return sys_unlink(p, strlen(p)); }
static long mkdir_(const char *p) { return sys_mkdir(p, strlen(p)); }
static long chdir_(const char *p) { return sys_chdir(p, strlen(p)); }

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static uint8_t big[200000];
static uint8_t back[70000];

static long run(const char *path, const char *const *argv) {
    long pid = spawnv(path, argv);
    if (pid <= 0) return pid;
    int st = -1;
    long r = sys_wait(pid, &st, 0);
    return r == pid ? st : r;
}

int main(void) {
    char cwd[C2O_PATH_MAX], buf[600];
    struct c2o_stat st;
    struct c2o_dirent e;
    long r, fd, fd2;

    /* working directory */
    T(sys_getcwd(cwd, sizeof cwd) == 1 && is(cwd, "/"), "getcwd /", 0);
    T(sys_getcwd(cwd, 1) == C2O_E2BIG, "getcwd small", 0);
    T((r = mkdir_("/tmp/fstest")) == 0, "mkdir", r);
    T((r = mkdir_("/tmp/fstest")) == C2O_EEXIST, "mkdir twice", r);
    T((r = chdir_("/tmp/fstest")) == 0, "chdir", r);
    T(sys_getcwd(cwd, sizeof cwd) == 11 && is(cwd, "/tmp/fstest"), "getcwd", 0);

    /* a small file, by relative path */
    fd = open_("a.txt", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE);
    T(fd == 3, "first free fd is 3", fd);
    T((r = sys_write(fd, "hello", 5)) == 5, "write", r);
    T((r = sys_fstat(fd, &st)) == 0 && st.size == 5 && st.type == C2O_T_FILE && st.nlink == 1, "fstat", st.size);
    T((r = sys_seek(fd, 0, C2O_SEEK_SET)) == 0, "seek", r);
    T((r = sys_read(fd, buf, sizeof buf)) == 5 && !memcmp(buf, "hello", 5), "read", r);
    T((r = sys_read(fd, buf, sizeof buf)) == 0, "read at the end", r);
    T((r = sys_seek(fd, 1, 7)) == C2O_EINVAL, "seek whence", r);
    T((r = sys_seek(fd, -6, C2O_SEEK_END)) == C2O_EINVAL, "seek before start", r);
    T((r = sys_readdir(fd, &e)) == C2O_ENOTDIR, "readdir a file", r);
    T((r = sys_close(fd)) == 0, "close", r);
    T((r = sys_close(fd)) == C2O_EBADF, "close twice", r);
    T((r = stat_("a.txt", &st)) == 0 && st.size == 5, "stat relative", r);
    T((r = stat_("/tmp/fstest/./a.txt", &st)) == 0, "stat absolute", r);
    T((r = stat_("../fstest/a.txt", &st)) == 0, "stat via ..", r);

    /* errors */
    T((r = open_("nope", C2O_O_READ)) == C2O_ENOENT, "open missing", r);
    T((r = open_("a.txt", C2O_O_READ | C2O_O_CREATE | C2O_O_EXCL)) == C2O_EEXIST, "open excl", r);
    T((r = open_(".", C2O_O_WRITE)) == C2O_EISDIR, "open dir for writing", r);
    T((r = open_("a.txt/x", C2O_O_READ)) == C2O_ENOTDIR, "path through a file", r);
    T((r = open_("a.txt", 0)) == C2O_EINVAL, "open without read or write", r);
    T((r = open_("a.txt", C2O_O_READ | 0x1000)) == C2O_EINVAL, "open bad flag", r);
    T((r = sys_open("a.txt", 0, C2O_O_READ)) == C2O_EINVAL, "open empty path", r);
    T((r = sys_open("a\0b", 3, C2O_O_READ)) == C2O_EINVAL, "open with a NUL", r);
    /* K10: names up to 255 bytes, paths under 4,096 */
    static char lng[C2O_PATH_MAX + 8];
    memset(lng, 'n', sizeof lng);
    T((r = sys_open(lng, C2O_NAME_MAX + 1, C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE)) == C2O_ENAMETOOLONG, "long name", r);
    T((r = sys_open(lng, C2O_PATH_MAX, C2O_O_READ)) == C2O_ENAMETOOLONG, "long path", r);
    T((r = sys_read(99, buf, 1)) == C2O_EBADF, "read fd 99", r);
    T((r = sys_read(-1, buf, 1)) == C2O_EBADF, "read fd -1", r);
    T((r = sys_write(40, buf, 1)) == C2O_EBADF, "write fd 40", r);
    fd = open_("a.txt", C2O_O_READ);
    T((r = sys_write(fd, "x", 1)) == C2O_EBADF, "write a read-only fd", r);
    sys_close(fd);
    fd = open_("a.txt", C2O_O_WRITE);
    T((r = sys_read(fd, buf, 1)) == C2O_EBADF, "read a write-only fd", r);
    sys_close(fd);
    fd = open_(".", C2O_O_READ);
    T((r = sys_read(fd, buf, 1)) == C2O_EISDIR, "read a directory", r);
    sys_close(fd);

    /* the descriptor table fills up */
    long fds[C2O_FD_MAX];
    int n = 0;
    while ((r = open_("/etc/motd", C2O_O_READ)) >= 0) fds[n++] = r;
    T(r == C2O_EMFILE && n == C2O_FD_MAX - 3, "EMFILE", n);
    for (int i = 0; i < n; i++) sys_close(fds[i]);

    /* a big file in pieces, a hole, truncation */
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 13 + 5);
    fd = open_("big", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE);
    for (size_t done = 0; done < sizeof big;) {
        r = sys_write(fd, big + done, sizeof big - done);
        T(r > 0 && r <= C2O_IO_MAX, "write big", r);
        done += (size_t)r;
    }
    T(sys_seek(fd, 0, C2O_SEEK_SET) == 0, "rewind", 0);
    for (size_t done = 0; done < sizeof big;) {
        r = sys_read(fd, back, sizeof back);
        T(r > 0 && !memcmp(back, big + done, (size_t)r), "read big", done);
        done += (size_t)r;
    }
    T(sys_seek(fd, 1 << 20, C2O_SEEK_SET) == 1 << 20 && sys_write(fd, "!", 1) == 1, "write after a hole", 0);
    T(sys_seek(fd, (1 << 20) - 10, C2O_SEEK_SET) == (1 << 20) - 10, "seek into the hole", 0);
    T(sys_read(fd, buf, 20) == 11 && buf[0] == 0 && buf[9] == 0 && buf[10] == '!', "the hole reads zeros", 0);
    sys_close(fd);
    fd = open_("big", C2O_O_WRITE | C2O_O_TRUNC);
    T(sys_fstat(fd, &st) == 0 && st.size == 0, "truncated", st.size);
    sys_close(fd);
    /* append */
    fd = open_("log", C2O_O_WRITE | C2O_O_CREATE | C2O_O_APPEND);
    fd2 = open_("log", C2O_O_WRITE | C2O_O_APPEND);
    T(sys_write(fd, "one ", 4) == 4 && sys_write(fd2, "two ", 4) == 4 && sys_write(fd, "three", 5) == 5, "append", 0);
    sys_close(fd);
    sys_close(fd2);
    fd = open_("log", C2O_O_READ);
    T(sys_read(fd, buf, sizeof buf) == 13 && !memcmp(buf, "one two three", 13), "appended in order", 0);
    sys_close(fd);

    /* unlinked while open */
    fd = open_("a.txt", C2O_O_READ);
    T((r = unlink_("a.txt")) == 0, "unlink open file", r);
    T((r = stat_("a.txt", &st)) == C2O_ENOENT, "gone from the directory", r);
    T(sys_fstat(fd, &st) == 0 && st.nlink == 0, "nlink 0", st.nlink);
    T(sys_read(fd, buf, 10) == 5 && !memcmp(buf, "hello", 5), "still readable", 0);
    sys_close(fd);
    T((r = unlink_("a.txt")) == C2O_ENOENT, "unlink twice", r);

    /* directories */
    T(mkdir_("sub") == 0 && mkdir_("sub/deeper") == 0, "mkdir sub", 0);
    T((r = mkdir_("nope/x")) == C2O_ENOENT, "mkdir under missing", r);
    T((r = unlink_("sub")) == C2O_ENOTEMPTY, "unlink non-empty", r);
    T((r = chdir_("log")) == C2O_ENOTDIR, "chdir a file", r);
    T((r = chdir_("nope")) == C2O_ENOENT, "chdir missing", r);
    fd = open_(".", C2O_O_READ);
    const char *names[] = { "big", "log", "sub" };
    for (int i = 0; i < 3; i++) {
        T((r = sys_readdir(fd, &e)) == 1 && is(e.name, names[i]) && e.name_len == strlen(names[i]), "readdir", i);
        T(e.type == (uint32_t)(i == 2 ? C2O_T_DIR : C2O_T_FILE), "readdir type", i);
    }
    T(sys_readdir(fd, &e) == 0, "readdir end", 0);
    sys_close(fd);
    T(unlink_("/dev") == C2O_EBUSY, "unlink a mount point", 0);
    T(unlink_("/dev/console") == C2O_EROFS, "unlink a device", 0);

    /* the console through open(), and children: path, directory, fds */
    fd = open_("/dev/console", C2O_O_WRITE);
    T(fd >= 3, "open console", fd);
    static const char hi[] = "c2o: user: fstest: console through open()\n";
    T(sys_write(fd, hi, sizeof hi - 1) == sizeof hi - 1, "write console", 0);
    T(sys_seek(fd, 0, C2O_SEEK_SET) == C2O_EINVAL, "seek console", 0);
    T(sys_fstat(fd, &st) == 0 && st.type == C2O_T_DEV, "fstat console", st.type);
    const char *cwd_args[] = { "args", "cwd", "/tmp/fstest", 0 };
    T((r = run("../../bin/args", cwd_args)) == 7, "child: relative path, inherited cwd", r);
    const char *fd_args[] = { "args", "fds", 0 };
    T((r = run("/bin/args", fd_args)) == 7, "child: only fd 0-2", r);
    sys_close(fd);

    /* clean up */
    T(unlink_("sub/deeper") == 0 && unlink_("sub") == 0 && unlink_("big") == 0 && unlink_("log") == 0, "rm", 0);
    T(chdir_("..") == 0 && sys_getcwd(cwd, sizeof cwd) == 4 && is(cwd, "/tmp"), "chdir ..", 0);
    T((r = unlink_("fstest")) == 0, "rmdir", r);
    T(chdir_("/../..") == 0 && sys_getcwd(cwd, sizeof cwd) == 1, "chdir /", 0);
    print("c2o: user: fstest ok\n");
    return 0;
}
