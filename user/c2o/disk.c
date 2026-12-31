/* c2o disk: what is mounted and what is free, mount, unmount, sync (disk
 * lane D6), and their short names df, mount, umount, sync. The mount table
 * is /dev/mounts, one line per mount: "PATH KIND SOURCE rw|ro", with a
 * space, tab, newline or backslash in PATH or SOURCE written \ooo (octal).
 * Our own code. */
#include "c2o.h"
#include "run.h"

#define MOUNTS 32
struct mount {
    char path[256], kind[16], source[64], opts[8];
};
static struct mount tab[MOUNTS];
static char table_text[8192];

/* Undo the \ooo escapes in place. */
static void unescape(char *s) {
    char *w = s;
    for (char *r = s; *r;) {
        if (r[0] == '\\' && r[1] >= '0' && r[1] <= '3' && r[2] >= '0' && r[2] <= '7' && r[3] >= '0' && r[3] <= '7') {
            *w++ = (char)((r[1] - '0') * 64 + (r[2] - '0') * 8 + (r[3] - '0'));
            r += 4;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

/* One field; 0 if it didn't fit in out (cut short). */
static int field(char **at, char *out, size_t cap) {
    char *p = *at;
    size_t n = 0;
    int fit = 1;
    while (*p == ' ') p++;
    while (*p && *p != ' ' && *p != '\n') {
        if (n + 1 < cap) out[n++] = *p;
        else fit = 0;
        p++;
    }
    out[n] = 0;
    *at = p;
    return fit;
}

/* Read the table: how many entries, or a negative error. */
static long read_mounts(void) {
    long fd = sys_open(P("/dev/mounts"), C2O_O_READ);
    if (fd < 0) return fd;
    long got = 0, n = 0;
    while (got < (long)sizeof table_text - 1 &&
           (n = sys_read((int)fd, table_text + got, sizeof table_text - 1 - (size_t)got)) > 0)
        got += n;
    sys_close(fd);
    if (n < 0 && !got) return n;
    table_text[got] = 0;
    int k = 0;
    for (char *p = table_text; *p && k < MOUNTS;) {
        struct mount *m = &tab[k];
        int fit = field(&p, m->path, sizeof m->path);
        field(&p, m->kind, sizeof m->kind);
        field(&p, m->source, sizeof m->source);
        field(&p, m->opts, sizeof m->opts);
        while (*p && *p != '\n') p++;
        int whole = *p == '\n';                            /* the table outgrew table_text: the last line is cut */
        if (*p) p++;
        if (!m->path[0] || !fit || !whole) continue;       /* a path too long for us, or a cut line */
        unescape(m->path);
        unescape(m->source);
        k++;
    }
    return k;
}

static const char *kind_of(const struct c2o_statfs *st) {
    static const char *const kinds[] = { "?", "ram", "dev", "c2fs", "9p", "exfat" };
    return st->kind < sizeof kinds / sizeof kinds[0] ? kinds[st->kind] : "?";
}
static uint64_t used_of(const struct c2o_statfs *st) {
    return st->total_bytes >= st->free_bytes ? st->total_bytes - st->free_bytes : 0;
}
static const char *percent(char out[CMD_NUM], const struct c2o_statfs *st) {
    if (!st->total_bytes) return "-";
    size_t l = strlen(cmd_dec(out, (used_of(st) * 100 + st->total_bytes - 1) / st->total_bytes));
    out[l] = '%', out[l + 1] = 0;
    return out;
}

/* ---- c2o disk ---- */

enum { WHERE, KIND, DEVICE, SIZE, USED, FREE, USE, NOTE, COLUMNS };

/* The table's entry for the file system a path is on, or 0. */
static const struct mount *on(const struct c2o_statfs *st, long mounts) {
    struct c2o_statfs s;
    for (long i = 0; i < mounts; i++)
        if (!sys_statfs(tab[i].path, strlen(tab[i].path), &s) && s.dev == st->dev) return &tab[i];
    return 0;
}

int run_disk(struct cmd_run *r) {
    struct cmd_col col[COLUMNS] = { { "Where", 0, 0 }, { "Kind", 0, 0 }, { "Device", 0, 0 }, { "Size", 1, 0 },
                                    { "Used", 1, 0 }, { "Free", 1, 0 }, { "Use", 1, 0 }, { "", 0, 0 } };
    long mounts = read_mounts();
    if (mounts < 0) return trouble(r, CMD_DISK, "/dev/mounts", mounts);
    char *(*size)(char *, uint64_t) = r->given & 1 ? cmd_dec : cmd_size;
    struct cmd_json j;
    if (r->json) {
        cmd_json_start(&j, r->o, "c2o.disk/1");
        cmd_json_list(&j, "volumes");
    }
    int bad = 0;
    long rows = r->argc ? r->argc : mounts;
    /* Twice: columns are measured, then printed; JSON is printed, and what
     * went wrong is said behind it, not in the middle of its line. */
    for (int second = 0; second < 2; second++) {
        if (second && r->json) cmd_json_end(&j);
        else if (second) cmd_heads(r->o, col, COLUMNS);
        for (long i = 0; i < rows; i++) {
            const char *path = r->argc ? r->argv[i] : tab[i].path;
            struct c2o_statfs st;
            long e = sys_statfs(path, strlen(path), &st);
            if (e) {
                int x = second ? trouble(r, CMD_DISK, path, e) : 0;
                if (!bad) bad = x;
                continue;
            }
            if (second && r->json) continue;
            const struct mount *m = r->argc ? on(&st, mounts) : &tab[i];
            const char *source = m ? m->source : "?";
            if (r->json) {
                cmd_json_object(&j, 0);
                cmd_json_str(&j, "path", path);
                cmd_json_str(&j, "kind", kind_of(&st));
                cmd_json_str(&j, "device", source);
                cmd_json_bool(&j, "read_only", (st.flags & C2O_FS_RDONLY) != 0);
                cmd_json_num(&j, "total_bytes", st.total_bytes);
                cmd_json_num(&j, "used_bytes", used_of(&st));
                cmd_json_num(&j, "free_bytes", st.avail_bytes);
                cmd_json_close(&j);
                continue;
            }
            char n[4][CMD_NUM];
            const char *const cell[COLUMNS] = {
                [WHERE] = path, [KIND] = kind_of(&st), [DEVICE] = source, [SIZE] = size(n[0], st.total_bytes),
                [USED] = size(n[1], used_of(&st)), [FREE] = size(n[2], st.avail_bytes), [USE] = percent(n[3], &st),
                [NOTE] = st.flags & C2O_FS_RDONLY ? "read-only" : "",
            };
            cmd_row(second ? r->o : 0, col, COLUMNS, cell);
        }
    }
    return bad;
}

/* ---- df: KiB in columns of fixed width ---- */

static void pad(struct cmd_out *o, const char *s, size_t width, int right) {
    size_t l = cmd_width(s);
    for (size_t i = l; right && i < width; i++) cmd_put(o, " ");
    cmd_text(o, s);
    for (size_t i = l; !right && i < width; i++) cmd_put(o, " ");
}
static void df_row(struct cmd_out *o, const char *const cell[7]) {
    static const int width[6] = { 16, 5, 12, 12, 12, 5 };
    for (int i = 0; i < 6; i++) {
        pad(o, cell[i], (size_t)width[i], i > 1);
        if (!i) cmd_put(o, " ");
    }
    if (*cell[6]) cmd_put(o, "  ");
    cmd_put(o, cell[6]);
    cmd_put(o, "\n");
}
static int df_show(struct cmd_run *r, const char *path, const char *kind) {
    struct c2o_statfs st;
    long e = sys_statfs(path, strlen(path), &st);
    if (e) return trouble(r, CMD_DISK, path, e);
    char n[4][CMD_NUM];
    const char *const cell[7] = { path, kind ? kind : kind_of(&st), cmd_dec(n[0], st.total_bytes / 1024),
                                  cmd_dec(n[1], used_of(&st) / 1024), cmd_dec(n[2], st.avail_bytes / 1024),
                                  percent(n[3], &st), st.flags & C2O_FS_RDONLY ? "read-only" : "" };
    df_row(r->o, cell);
    return 0;
}
int old_df(struct cmd_run *r, int argc, char **argv) {
    static const char *const heads[7] = { "Mounted on", "Kind", "KiB", "Used", "Free", "Use", "" };
    df_row(r->o, heads);
    int bad = 0;
    for (int i = 1; i < argc; i++) bad |= df_show(r, argv[i], 0);
    if (argc > 1) return bad;
    long n = read_mounts();
    if (n < 0) return trouble(r, CMD_DISK, "/dev/mounts", n);
    for (long i = 0; i < n; i++) bad |= df_show(r, tab[i].path, tab[i].kind);
    return bad;
}

/* ---- mount, unmount, sync ---- */

static int mount(struct cmd_run *r, const char *dev, const char *dir, int ro) {
    struct cmd_out *o = r->o;
    long e = sys_mount(dev, strlen(dev), dir, strlen(dir), C2O_FSK_C2FS, ro ? C2O_MOUNT_RDONLY : 0);
    if (e && !r->old) return cmd_fail_sys(r, CMD_DISK, e, dev, " on ", dir, CMD_END);
    cmd_put(o, r->old ? "mount: " : "mounted ");
    cmd_text(o, dev);
    cmd_put(o, " on ");
    cmd_text(o, dir);
    if (e) {
        const struct cmd_sys *s = cmd_sys_find(CMD_DISK, e, 1);
        cmd_put(o, ": ");
        cmd_put(o, s ? s->text : "error");
        cmd_put(o, "\n");
        return 1;
    }
    cmd_put(o, ro ? " (read-only)\n" : "\n");
    return 0;
}
int run_mount(struct cmd_run *r) { return mount(r, r->argv[0], r->argv[1], r->given & 1); }
int old_mount(struct cmd_run *r, int argc, char **argv) {
    struct cmd_out *o = r->o;
    int ro = argc == 4 && !strcmp(argv[1], "-r");
    if (argc != 1) {
        if (argc == 3 + ro && argv[1 + ro][0] != '-') return mount(r, argv[1 + ro], argv[2 + ro], ro);
        cmd_put(o, "usage: mount | mount [-r] DEVICE DIR\n");
        return 1;
    }
    long n = read_mounts();
    if (n < 0) return trouble(r, CMD_DISK, "/dev/mounts", n);
    for (long i = 0; i < n; i++) {
        cmd_text(o, tab[i].source);
        cmd_put(o, " on ");
        cmd_text(o, tab[i].path);
        cmd_put(o, " (");
        cmd_put(o, tab[i].kind);
        cmd_put(o, ", ");
        cmd_put(o, tab[i].opts);
        cmd_put(o, ")\n");
    }
    return 0;
}

int run_unmount(struct cmd_run *r) {
    int bad = 0;
    for (int i = 0; i < r->argc; i++) {
        const char *dir = r->argv[i];
        long e = sys_umount(dir, strlen(dir), 0);
        if (e) {
            int x = trouble(r, CMD_DISK, dir, e);
            if (!bad) bad = x;
            continue;
        }
        cmd_put(r->o, r->old ? "umount: " : "unmounted ");
        cmd_text(r->o, dir);
        cmd_put(r->o, "\n");
    }
    return bad;
}
int old_umount(struct cmd_run *r, int argc, char **argv) {
    if (argc < 2) {
        cmd_put(r->o, "usage: umount DIR...\n");
        return 1;
    }
    r->argc = argc - 1;
    r->argv = argv + 1;
    return run_unmount(r);
}

int run_sync(struct cmd_run *r) {
    long e = sys_sync();
    if (e) return trouble(r, CMD_DISK, "the disks", e);
    cmd_put(r->o, "everything is saved\n");
    return 0;
}
int old_sync(struct cmd_run *r, int argc, char **argv) {
    (void)argc, (void)argv;
    long e = sys_sync();
    if (!e) return 0;
    cmd_put(r->o, "sync: error -");
    cmd_num(r->o, 0 - (uint64_t)e);
    cmd_put(r->o, "\n");
    return 1;
}
