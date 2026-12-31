/* sh: the first program (init) and the console's shell. Our own code.
 *
 * Reads a line from fd 0, splits it into words (spaces and tabs separate
 * words, double quotes group them), and runs a builtin or a program:
 * a word with a '/' is a path, any other is looked up in /bin. While a
 * program runs, the shell waits for any child, so orphans handed to it
 * (it is init) are reaped as they end; it also reaps before each prompt.
 *
 * Builtins: cd, pwd, ls, cat, echo (with > and >> FILE), mkdir, rm,
 * exec, exit, help. */
#include "c2o.h"

#define MAXARGS 16

static char cwd[C2O_PATH_MAX];

static void say(const char *a, const char *b, const char *c) {
    print("sh: ");
    print(a);
    if (b) { print(": "); print(b); }
    if (c) { print(": "); print(c); }
    print("\n");
}

static const char *errstr(long e) {
    switch (e) {
    case C2O_ENOENT: return "no such file or directory";
    case C2O_ENOTDIR: return "not a directory";
    case C2O_EISDIR: return "is a directory";
    case C2O_EEXIST: return "already exists";
    case C2O_ENOTEMPTY: return "directory not empty";
    case C2O_ENAMETOOLONG: return "name too long";
    case C2O_EMFILE: return "too many open files";
    case C2O_EBUSY: return "in use (a mount point)";
    case C2O_E2BIG: return "too big";
    case C2O_ENOSPC: return "no space";
    case C2O_EROFS: return "read-only file system";
    case C2O_EACCES: return "permission denied";
    case C2O_EPRIV: return "only its owner or an administrator may";
    case C2O_ENOEXEC: return "not a program C2O can run";
    case C2O_ENOMEM: return "out of memory";
    case C2O_EFAULT: return "bad address";
    case C2O_EINVAL: return "invalid argument";
    case C2O_EBADF: return "bad file descriptor";
    default: return "error";
    }
}

static int words(char *line, char **argv) {
    int argc = 0;
    char *r = line, *w = line;
    while (*r) {
        while (*r == ' ' || *r == '\t') r++;
        if (!*r) break;
        if (argc == MAXARGS) return -1;
        argv[argc++] = w;
        int quoted = 0;
        while (*r && (quoted || (*r != ' ' && *r != '\t'))) {
            if (*r == '"') { quoted = !quoted; r++; continue; }
            *w++ = *r++;
        }
        if (quoted) return -2;
        if (*r) r++;
        *w++ = 0;
    }
    argv[argc] = 0;
    return argc;
}

static void num(long v) { print_num(v); }

/* Tell the console which program Ctrl-C is for (0: none). Not a console
 * (a pipe): nothing to tell. */
static void in_front(long pid) {
    int32_t p = (int32_t)pid;
    sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &p, sizeof p);
}

/* The shell itself never ends by Ctrl-C (a shell started by a shell is in
 * front until it says otherwise). */
static void ignore_int(int on) {
    struct c2o_sigaction a = { on ? C2O_SIG_IGN : C2O_SIG_DFL, 0, 0, 0 };
    sys_sigaction(C2O_SIGINT, &a, 0);
}

static void report_orphan(long pid, int st) {
    print("sh: reaped orphan pid ");
    num(pid);
    print(" (status ");
    num(st);
    print(")\n");
}

static void reap(void) {
    long pid;
    int st;
    while ((pid = sys_wait(-1, &st, C2O_WNOHANG)) > 0) report_orphan(pid, st);
}

static void run(char **argv) {
    char path[C2O_PATH_MAX];
    const char *name = argv[0];
    size_t l = strlen(name);
    int slash = 0;
    for (size_t i = 0; i < l; i++) slash |= name[i] == '/';
    if (slash) {
        if (l >= sizeof path) { say(name, errstr(C2O_ENAMETOOLONG), 0); return; }
        memcpy(path, name, l + 1);
    } else {
        if (l + 6 > sizeof path) { say(name, "not found", 0); return; }
        memcpy(path, "/bin/", 5);
        memcpy(path + 5, name, l + 1);
    }
    long pid = spawnv(path, (const char *const *)argv);
    if (pid == C2O_ENOENT && !slash) { say(name, "not found", 0); return; }
    if (pid < 0) { say(name, errstr(pid), 0); return; }
    in_front(pid);
    int st = 0;
    for (;;) {
        int s;
        long r = sys_wait(-1, &s, 0);
        if (r == pid) { st = s; break; }
        if (r <= 0) { say(name, "lost track of it", 0); break; }
        report_orphan(r, s);
    }
    in_front(0);
    if (st == C2O_STATUS_SIGNAL(C2O_SIGINT)) return;   /* Ctrl-C: "^C" is on the screen already */
    if (st == C2O_STATUS_FAULT) say(name, "killed (fault)", 0);
    else if (st == C2O_STATUS_GATE) say(name, "killed (wrong system call gate)", 0);
    else if (st <= C2O_STATUS_SIGNAL(1) && st >= C2O_STATUS_SIGNAL(C2O_NSIG - 1)) {   /* K9 */
        print("sh: ");
        print(name);
        print(": killed by signal ");
        num(C2O_STATUS_SIGNAL(0) - st);
        print("\n");
    } else if (st) {
        print("sh: ");
        print(name);
        print(": exited with ");
        num(st);
        print("\n");
    }
}

static void update_cwd(void) {
    if (sys_getcwd(cwd, sizeof cwd) < 0) memcpy(cwd, "?", 2);
}

static void cmd_cd(int argc, char **argv) {
    const char *d = argc > 1 ? argv[1] : "/";
    long r = sys_chdir(d, strlen(d));
    if (r) say("cd", d, errstr(r));
    update_cwd();
}

static void out_raw(const void *b, size_t n) {
    print_flush();
    sys_write(1, b, n);
}

static void cmd_cat(int argc, char **argv) {
    if (argc < 2) { say("cat", "which file?", 0); return; }
    static char buf[1024];
    for (int i = 1; i < argc; i++) {
        long fd = sys_open(argv[i], strlen(argv[i]), C2O_O_READ);
        if (fd < 0) { say("cat", argv[i], errstr(fd)); continue; }
        long n;
        while ((n = sys_read(fd, buf, sizeof buf)) > 0) out_raw(buf, (size_t)n);
        if (n < 0) say("cat", argv[i], errstr(n));
        sys_close(fd);
    }
}

static void pad_num(unsigned long v, int width) {
    char b[24];
    int i = sizeof b;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int k = (int)sizeof b - i; k < width; k++) print(" ");
    while (i < (int)sizeof b) { char c[2] = { b[i++], 0 }; print(c); }
}

static void ls_line(uint32_t type, uint64_t size, const char *name) {
    print(type == C2O_T_DIR ? "d " : type == C2O_T_DEV ? "c " : type == C2O_T_LINK ? "l " : "- ");
    pad_num(size, 8);
    print(" ");
    print(name);
    print(type == C2O_T_DIR ? "/\n" : "\n");
}

static void cmd_ls(int argc, char **argv) {
    const char *dot[] = { "ls", ".", 0 };
    if (argc < 2) { argv = (char **)dot; argc = 2; }
    for (int i = 1; i < argc; i++) {
        struct c2o_stat st;
        long r = sys_stat(argv[i], strlen(argv[i]), &st);
        if (r) { say("ls", argv[i], errstr(r)); continue; }
        if (st.type != C2O_T_DIR) { ls_line(st.type, st.size, argv[i]); continue; }
        if (argc > 2) { print(argv[i]); print(":\n"); }
        long fd = sys_open(argv[i], strlen(argv[i]), C2O_O_READ);
        if (fd < 0) { say("ls", argv[i], errstr(fd)); continue; }
        struct c2o_dirent e;
        while (sys_readdir(fd, &e) == 1) ls_line(e.type, e.size, e.name);
        sys_close(fd);
    }
}

static void cmd_echo(int argc, char **argv) {
    static char line[1100];
    size_t n = 0;
    const char *file = 0;
    long flags = C2O_O_WRITE | C2O_O_CREATE;
    for (int i = 1; i < argc; i++) {
        if ((!strcmp(argv[i], ">") || !strcmp(argv[i], ">>")) && i + 1 < argc) {
            flags |= argv[i][1] ? C2O_O_APPEND : C2O_O_TRUNC;
            file = argv[++i];
            continue;
        }
        size_t l = strlen(argv[i]);
        if (n + l + 2 > sizeof line) break;
        if (n) line[n++] = ' ';
        memcpy(line + n, argv[i], l);
        n += l;
    }
    line[n++] = '\n';
    if (!file) { out_raw(line, n); return; }
    long fd = sys_open(file, strlen(file), flags);
    if (fd < 0) { say("echo", file, errstr(fd)); return; }
    long w = sys_write(fd, line, n);
    if (w != (long)n) say("echo", file, errstr(w < 0 ? w : C2O_ENOSPC));
    sys_close(fd);
}

static void cmd_each(int argc, char **argv, long (*fn)(const char *, size_t)) {
    if (argc < 2) { say(argv[0], "which one?", 0); return; }
    for (int i = 1; i < argc; i++) {
        long r = fn(argv[i], strlen(argv[i]));
        if (r) say(argv[0], argv[i], errstr(r));
    }
}

static void help(void) {
    print("builtins: cd [dir], pwd, ls [path...], cat file..., echo words... [> file | >> file],\n");
    print("          mkdir dir..., rm path..., exec program [args...], exit [code], help\n");
    print("programs: anything in /bin (ls /bin), or a path with a '/'\n");
    print("c2o:      looks at this machine and changes it: the network, disks, packs\n");
}

int main(void) {
    static char line[300];
    char *argv[MAXARGS + 1];
    ignore_int(1);
    in_front(0);
    update_cwd();
    print("C2O shell. Type help for the commands.\n");
    for (;;) {
        reap();
        print("c2o:");
        print(cwd);
        print("$ ");
        print_flush();
        long n = sys_read(0, line, sizeof line - 1);
        if (n == 0) { print("\n"); return 0; }   /* end of input */
        if (n < 0) { say("read", errstr(n), 0); return 1; }
        line[n] = 0;
        if (line[n - 1] == '\n') line[n - 1] = 0;
        int argc = words(line, argv);
        if (argc == -1) { say("too many words", 0, 0); continue; }
        if (argc == -2) { say("a quote isn't closed", 0, 0); continue; }
        if (argc == 0) continue;
        const char *c = argv[0];
        if (!strcmp(c, "exit")) return (int)arg_num(argc, argv);
        else if (!strcmp(c, "cd")) cmd_cd(argc, argv);
        else if (!strcmp(c, "pwd")) { print(cwd); print("\n"); }
        else if (!strcmp(c, "ls")) cmd_ls(argc, argv);
        else if (!strcmp(c, "cat")) cmd_cat(argc, argv);
        else if (!strcmp(c, "echo")) cmd_echo(argc, argv);
        else if (!strcmp(c, "mkdir")) cmd_each(argc, argv, sys_mkdir);
        else if (!strcmp(c, "rm")) cmd_each(argc, argv, sys_unlink);
        else if (!strcmp(c, "help")) help();
        else if (!strcmp(c, "exec")) {
            if (argc < 2) { say("exec", "which program?", 0); continue; }
            char path[C2O_PATH_MAX] = "/bin/";
            const char *p = argv[1];
            size_t l = strlen(p);
            int slash = 0;
            for (size_t i = 0; i < l; i++) slash |= p[i] == '/';
            if (l + 6 > sizeof path) { say("exec", p, errstr(C2O_ENAMETOOLONG)); continue; }
            memcpy(slash ? path : path + 5, p, l + 1);
            print_flush();
            ignore_int(0);                       /* the new program's business */
            in_front(sys_getpid());
            long r = execv(path, (const char *const *)argv + 1);
            in_front(0);
            ignore_int(1);
            say("exec", p, errstr(r));
        } else run(argv);
    }
}
