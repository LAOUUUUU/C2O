/* df [DIR...]: each mount's size, use and space left in KiB (disk lane
 * D6); with DIRs, the file systems those are on. Our own code. */
#include "mounts.h"

static struct mt_entry tab[MT_MAX];

static void row(const char *a, const char *b, const char *c, const char *d, const char *e, const char *f,
                const char *g) {
    mt_pad(a, 16, 0);
    print(" ");
    mt_pad(b, 5, 0);
    mt_pad(c, 12, 1);
    mt_pad(d, 12, 1);
    mt_pad(e, 12, 1);
    mt_pad(f, 5, 1);
    if (*g) {
        print("  ");
        print(g);
    }
    print("\n");
}

static int show(const char *path, const char *kind) {
    struct c2o_statfs st;
    long r = sys_statfs(path, strlen(path), &st);
    if (r) {
        print("df: ");
        print(path);
        print(": ");
        print(mt_err(r));
        print("\n");
        return 1;
    }
    static const char *const kinds[] = { "?", "ram", "dev", "c2fs", "9p", "exfat" };
    if (!kind) kind = st.kind < sizeof kinds / sizeof kinds[0] ? kinds[st.kind] : "?";
    char size[24], used[24], avail[24], pct[8];
    uint64_t usedb = st.total_bytes >= st.free_bytes ? st.total_bytes - st.free_bytes : 0;
    mt_num(size, st.total_bytes / 1024);
    mt_num(used, usedb / 1024);
    mt_num(avail, st.avail_bytes / 1024);
    if (st.total_bytes) {
        mt_num(pct, (usedb * 100 + st.total_bytes - 1) / st.total_bytes);
        size_t l = strlen(pct);
        pct[l] = '%', pct[l + 1] = 0;
    } else {
        pct[0] = '-', pct[1] = 0;
    }
    row(path, kind, size, used, avail, pct, st.flags & C2O_FS_RDONLY ? "read-only" : "");
    return 0;
}

int main(int argc, char **argv) {
    row("Mounted on", "Kind", "KiB", "Used", "Free", "Use", "");
    int bad = 0;
    if (argc > 1) {
        for (int i = 1; i < argc; i++) bad |= show(argv[i], 0);
        return bad;
    }
    long n = mt_read(tab, MT_MAX);
    if (n < 0) {
        print("df: /dev/mounts: ");
        print(mt_err(n));
        print("\n");
        return 1;
    }
    for (long i = 0; i < n; i++) bad |= show(tab[i].path, tab[i].kind);
    return bad;
}
