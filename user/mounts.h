/* What mount and df share (disk lane D6): the mount table from
 * /dev/mounts, one line per mount: "PATH KIND SOURCE rw|ro", with a
 * space, tab, newline or backslash in PATH or SOURCE written \ooo (octal).
 * Our own code. */
#ifndef C2O_USER_MOUNTS_H
#define C2O_USER_MOUNTS_H
#include "c2o.h"

#define MT_MAX 32
struct mt_entry {
    char path[256], kind[16], source[64], opts[8];
};
static char mt_text[8192];

/* Undo the \ooo escapes in place. */
static inline void mt_unescape(char *s) {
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
static inline int mt_field(char **at, char *out, size_t cap) {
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

/* Read the table: how many entries (at most max), or a negative error. */
static inline long mt_read(struct mt_entry *e, int max) {
    long fd = sys_open(P("/dev/mounts"), C2O_O_READ);
    if (fd < 0) return fd;
    long got = 0, n = 0;
    while (got < (long)sizeof mt_text - 1 && (n = sys_read(fd, mt_text + got, sizeof mt_text - 1 - (size_t)got)) > 0)
        got += n;
    sys_close(fd);
    if (n < 0 && !got) return n;
    mt_text[got] = 0;
    int k = 0;
    for (char *p = mt_text; *p && k < max;) {
        int fit = mt_field(&p, e[k].path, sizeof e[k].path);
        mt_field(&p, e[k].kind, sizeof e[k].kind);
        mt_field(&p, e[k].source, sizeof e[k].source);
        mt_field(&p, e[k].opts, sizeof e[k].opts);
        while (*p && *p != '\n') p++;
        int whole = *p == '\n';                       /* the table outgrew mt_text: the last line is cut */
        if (*p) p++;
        if (!e[k].path[0] || !fit || !whole) continue;  /* a path too long for us, or a cut line */
        mt_unescape(e[k].path);
        mt_unescape(e[k].source);
        k++;
    }
    return k;
}

static inline void mt_pad(const char *s, size_t width, int right) {
    size_t l = strlen(s);
    if (right)
        for (size_t i = l; i < width; i++) print(" ");
    print(s);
    if (!right)
        for (size_t i = l; i < width; i++) print(" ");
}

static inline void mt_num(char *out, uint64_t v) {
    char t[24];
    int n = 0;
    do t[n++] = (char)('0' + v % 10); while ((v /= 10));
    for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0;
}

static inline const char *mt_err(long e) {
    switch (e) {
    case C2O_ENOENT: return "no such file or directory";
    case C2O_ENOTDIR: return "not a directory";
    case C2O_EBUSY: return "in use";
    case C2O_EINVAL: return "not a mount point, or not something that can be mounted";
    case C2O_EROFS: return "read-only";
    case C2O_EACCES: return "permission denied";
    case C2O_EPRIV: return "only an administrator may";
    case C2O_EIO: return "I/O error, or not a valid file system";
    case C2O_ENOMEM: return "out of memory";
    case C2O_ENOSPC: return "no room for another mount";
    default: return "error";
    }
}
#endif
