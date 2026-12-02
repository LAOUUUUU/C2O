/* libSystem v0 (Mac track M2): stdio. FILE streams on file descriptors,
 * buffering, the printf family on streams, perror, getline. Our own code.
 *
 * Where the knowledge comes from: the C standard and POSIX for what each
 * function does; the public macOS SDK headers for names, prototypes, the
 * FILE layout and the inline macros (see ls.h); and behaviour observed by
 * running small programs on macOS (puts returns 10, fputs returns the
 * length, EOF is sticky, "a" modes start at the end, two characters can be
 * pushed back, errno values of failed opens and seeks, perror's text).
 * No code from any other C library was read or copied.
 *
 * How the inline macros are kept out of the way: programs compile
 * getc/putc/feof/ferror/clearerr/fileno into direct field accesses. The
 * ones that touch the buffer decrement r (reads) or w (writes) first and
 * call __srget/__swbuf when the result is negative. We keep r = w = 0 and
 * lbfsize = 0 at all times, so those calls always arrive here; every entry
 * point also resets r and w to 0, because the macro leaves them at -1.
 * flags (EOF 0x20, error 0x40) and fd are kept exactly where the macros
 * look. All our own state lives in priv[] (struct fpriv).
 *
 * Buffering: stderr is unbuffered; stdout is line-buffered (we cannot ask
 * whether it is a terminal yet); everything else is fully buffered, 4096
 * bytes (a malloc'd block, or a static one for stdin and stdout). setvbuf
 * can change that. A stream that is read and written switches direction by
 * itself: pending output is written before a read, unread input is given
 * back to the file position before a write.
 *
 * One thread only until M5: there are no locks (flockfile and friends do
 * nothing). Not provided in v0: freopen, tmpfile, fgetpos/fsetpos, fpurge. */
#include "ls.h"

#define NFILES 64
#define BUFSZ 4096
#define UGMAX 4
#define EOF_ (-1)

enum { DIR_NONE, DIR_READ, DIR_WRITE };
enum { BM_AUTO, BM_FULL, BM_LINE, BM_NONE };   /* auto: decided on first use from which stream it is */

typedef struct __attribute__((may_alias)) fpriv {
    unsigned char open;                   /* must stay first: the static FILEs below set it */
    unsigned char dir;
    unsigned char bufmode;
    unsigned char ownbuf;                 /* buf came from malloc */
    unsigned char can_read, can_write, append;
    unsigned char ugn;                    /* pushed-back characters in ug (last pushed is read first) */
    unsigned char ug[UGMAX];
    unsigned char onebuf;                 /* the buffer of an unbuffered stream */
    int rd_pos, rd_len;                   /* unread input is buf[rd_pos .. rd_len) */
    int wr_len;                           /* pending output is buf[0 .. wr_len) */
    int bufsize;
    unsigned char *buf;
} fpriv;
_Static_assert(sizeof(fpriv) <= LS_FILE_SIZE - 48, "stdio state must fit in priv[]");
_Static_assert(__builtin_offsetof(fpriv, can_read) == 4 && __builtin_offsetof(fpriv, can_write) == 5,
               "the static FILE initialisers below rely on these offsets");

#define PR(f) ((fpriv *)(void *)(f)->priv)

static unsigned char stdin_buf[BUFSZ], stdout_buf[BUFSZ];

/* [0..2] are stdin, stdout, stderr; the rest is the pool fopen draws from. */
static LS_FILE files[3 + NFILES] = {
    [0] = { .fd = 0, .priv = { [0] = 1, [4] = 1 } },                /* open, can_read */
    [1] = { .fd = 1, .priv = { [0] = 1, [5] = 1 } },                /* open, can_write */
    [2] = { .fd = 2, .priv = { [0] = 1, [5] = 1 } },
};
#define FSTDIN (&files[0])
#define FSTDOUT (&files[1])
#define FSTDERR (&files[2])

LS_API LS_FILE *LS(__stdinp) = &files[0];
LS_API LS_FILE *LS(__stdoutp) = &files[1];
LS_API LS_FILE *LS(__stderrp) = &files[2];

/* ---- buffers and direction ---- */
static int bmode(LS_FILE *f) {
    fpriv *p = PR(f);
    if (p->bufmode == BM_AUTO) p->bufmode = f == FSTDERR ? BM_NONE : f == FSTDOUT ? BM_LINE : BM_FULL;
    return p->bufmode;
}

static void ensure_buf(LS_FILE *f) {
    fpriv *p = PR(f);
    if (p->buf) return;
    unsigned char *b = 0;
    if (bmode(f) == BM_NONE) {
        p->buf = &p->onebuf;
        p->bufsize = 1;
        p->ownbuf = 0;
        return;
    }
    if (f == FSTDIN) b = stdin_buf;
    else if (f == FSTDOUT) b = stdout_buf;
    else {
        b = LS(malloc)(BUFSZ);
        p->ownbuf = b != 0;
    }
    if (!b) {                             /* out of memory: work a byte at a time */
        p->buf = &p->onebuf;
        p->bufsize = 1;
        p->ownbuf = 0;
        return;
    }
    p->buf = b;
    p->bufsize = BUFSZ;
}

static int flush_wr(LS_FILE *f) {
    fpriv *p = PR(f);
    int off = 0, rc = 0;
    while (off < p->wr_len) {
        ls_ssize_t n = LS(write)(f->fd, p->buf + off, (size_t)(p->wr_len - off));
        if (n <= 0) {
            if (n == 0) LS_ERRNO = LS_ENOSPC;
            f->flags |= LS_F_ERR;
            rc = -1;
            break;
        }
        off += (int)n;
    }
    p->wr_len = 0;
    return rc;
}

/* Give unread buffered input back to the file position and forget it. */
static void drop_input(LS_FILE *f) {
    fpriv *p = PR(f);
    if (p->rd_len > p->rd_pos) LS(lseek)(f->fd, -(ls_off_t)(p->rd_len - p->rd_pos), LS_SEEK_CUR);
    p->rd_pos = p->rd_len = 0;
    p->ugn = 0;
}

static int to_read(LS_FILE *f) {
    fpriv *p = PR(f);
    if (!p->open || !p->can_read) {
        LS_ERRNO = LS_EBADF;
        f->flags |= LS_F_ERR;
        return -1;
    }
    if (p->dir == DIR_WRITE && flush_wr(f) < 0) return -1;
    p->dir = DIR_READ;
    return 0;
}

static int to_write(LS_FILE *f) {
    fpriv *p = PR(f);
    if (!p->open || !p->can_write) {
        LS_ERRNO = LS_EBADF;
        f->flags |= LS_F_ERR;
        return -1;
    }
    if (p->dir == DIR_READ) drop_input(f);
    p->dir = DIR_WRITE;
    return 0;
}

/* Before a read that may block, push out line-buffered or pending stdout. */
static void before_read(LS_FILE *f) {
    if (f == FSTDIN && PR(FSTDOUT)->open && PR(FSTDOUT)->dir == DIR_WRITE && PR(FSTDOUT)->wr_len) flush_wr(FSTDOUT);
}

/* ---- reading ---- */
static int refill(LS_FILE *f) {
    fpriv *p = PR(f);
    ensure_buf(f);
    before_read(f);
    ls_ssize_t n = LS(read)(f->fd, p->buf, (size_t)p->bufsize);
    if (n > 0) {
        p->rd_pos = 0;
        p->rd_len = (int)n;
        return 0;
    }
    p->rd_pos = p->rd_len = 0;
    f->flags |= n == 0 ? LS_F_EOF : LS_F_ERR;
    return -1;
}

static int get1(LS_FILE *f) {
    f->r = f->w = 0;
    fpriv *p = PR(f);
    if (p->ugn) return p->ug[--p->ugn];
    if (f->flags & LS_F_EOF) return EOF_;                 /* EOF is sticky until clearerr, fseek, ungetc */
    if (to_read(f) < 0) return EOF_;
    if (p->rd_pos >= p->rd_len && refill(f) < 0) return EOF_;
    return p->buf[p->rd_pos++];
}

static size_t get_bytes(LS_FILE *f, void *dst, size_t n) {
    f->r = f->w = 0;
    fpriv *p = PR(f);
    unsigned char *out = dst;
    size_t done = 0;
    while (p->ugn && done < n) out[done++] = p->ug[--p->ugn];
    if (done < n) {
        if (f->flags & LS_F_EOF) return done;
        if (to_read(f) < 0) return done;
    }
    while (done < n) {
        size_t avail = (size_t)(p->rd_len - p->rd_pos);
        if (avail > 0) {
            size_t k = avail < n - done ? avail : n - done;
            for (size_t i = 0; i < k; i++) out[done + i] = p->buf[p->rd_pos + (int)i];
            p->rd_pos += (int)k;
            done += k;
            continue;
        }
        ensure_buf(f);
        if (n - done >= (size_t)p->bufsize) {             /* big request, empty buffer: read straight in */
            before_read(f);
            ls_ssize_t r = LS(read)(f->fd, out + done, n - done);
            if (r <= 0) {
                f->flags |= r == 0 ? LS_F_EOF : LS_F_ERR;
                break;
            }
            done += (size_t)r;
            continue;
        }
        if (refill(f) < 0) break;
    }
    return done;
}

/* ---- writing ---- */
static int put1(LS_FILE *f, int c) {
    f->r = f->w = 0;
    unsigned char ch = (unsigned char)c;
    if (to_write(f) < 0) return EOF_;
    fpriv *p = PR(f);
    int mode = bmode(f);
    if (mode == BM_NONE) {
        if (LS(write)(f->fd, &ch, 1) != 1) {
            f->flags |= LS_F_ERR;
            return EOF_;
        }
        return ch;
    }
    ensure_buf(f);
    if (p->wr_len >= p->bufsize && flush_wr(f) < 0) return EOF_;
    p->buf[p->wr_len++] = ch;
    if ((p->wr_len == p->bufsize || (mode == BM_LINE && ch == '\n')) && flush_wr(f) < 0) return EOF_;
    return ch;
}

static size_t put_bytes(LS_FILE *f, const void *data, size_t n) {
    f->r = f->w = 0;
    if (n == 0) return 0;
    if (to_write(f) < 0) return 0;
    fpriv *p = PR(f);
    const unsigned char *s = data;
    int mode = bmode(f);
    size_t done = 0;
    if (mode == BM_NONE) {
        while (done < n) {
            ls_ssize_t w = LS(write)(f->fd, s + done, n - done);
            if (w <= 0) {
                f->flags |= LS_F_ERR;
                return done;
            }
            done += (size_t)w;
        }
        return done;
    }
    ensure_buf(f);
    while (done < n) {
        if (p->wr_len == 0 && n - done >= (size_t)p->bufsize) {   /* big write, empty buffer: straight out */
            ls_ssize_t w = LS(write)(f->fd, s + done, n - done);
            if (w <= 0) {
                f->flags |= LS_F_ERR;
                return done;
            }
            done += (size_t)w;
            continue;
        }
        size_t room = (size_t)(p->bufsize - p->wr_len), k = room < n - done ? room : n - done;
        for (size_t i = 0; i < k; i++) p->buf[p->wr_len + (int)i] = s[done + i];
        p->wr_len += (int)k;
        done += k;
        if (p->wr_len == p->bufsize && flush_wr(f) < 0) return done;
    }
    if (mode == BM_LINE) {
        for (size_t i = 0; i < n; i++)
            if (s[i] == '\n') {
                if (flush_wr(f) < 0) return done;
                break;
            }
    }
    return done;
}

/* ---- the functions the SDK's inline macros fall into ---- */
LS_API int LS(__srget)(LS_FILE *f) { return get1(f); }
LS_API int LS(__swbuf)(int c, LS_FILE *f) { return put1(f, c); }

/* ---- opening and closing ---- */
static LS_FILE *alloc_file(void) {
    for (int i = 3; i < 3 + NFILES; i++)
        if (!PR(&files[i])->open) {
            LS_FILE *f = &files[i];
            unsigned char *b = (unsigned char *)f;
            for (size_t k = 0; k < sizeof *f; k++) b[k] = 0;
            return f;
        }
    LS_ERRNO = LS_EMFILE;
    return 0;
}

/* Mode string to open flags; the rest is returned through the pointers. */
static int parse_mode(const char *m, int *oflags, int *rd, int *wr, int *app) {
    int plus = 0, excl = 0, cloexec = 0;
    char c = m ? m[0] : 0;
    if (c != 'r' && c != 'w' && c != 'a') {
        LS_ERRNO = LS_EINVAL;
        return -1;
    }
    for (int i = 1; m[i]; i++) {
        if (m[i] == '+') plus = 1;
        else if (m[i] == 'x') excl = 1;
        else if (m[i] == 'e') cloexec = 1;
    }
    int fl = plus ? LS_O_RDWR : (c == 'r' ? LS_O_RDONLY : LS_O_WRONLY);
    if (c == 'w') fl |= LS_O_CREAT | LS_O_TRUNC | (excl ? LS_O_EXCL : 0);
    if (c == 'a') fl |= LS_O_CREAT | LS_O_APPEND;
    if (cloexec) fl |= LS_O_CLOEXEC;
    *oflags = fl;
    *rd = c == 'r' || plus;
    *wr = c != 'r' || plus;
    *app = c == 'a';
    return 0;
}

static LS_FILE *setup(LS_FILE *f, int fd, int rd, int wr, int app) {
    fpriv *p = PR(f);
    f->fd = (short)fd;
    p->open = 1;
    p->can_read = (unsigned char)rd;
    p->can_write = (unsigned char)wr;
    p->append = (unsigned char)app;
    if (app) LS(lseek)(fd, 0, LS_SEEK_END);               /* an "a" stream starts at the end */
    return f;
}

LS_API LS_FILE *LS(fopen)(const char *path, const char *mode) {
    int fl, rd, wr, app;
    if (parse_mode(mode, &fl, &rd, &wr, &app) < 0) return 0;
    LS_FILE *f = alloc_file();
    if (!f) return 0;
    int fd = LS(open)(path, fl, 0666);
    if (fd < 0) return 0;
    if (fd > 32767) {
        LS(close)(fd);
        LS_ERRNO = LS_EMFILE;
        return 0;
    }
    return setup(f, fd, rd, wr, app);
}

/* There is no fcntl yet, so fdopen cannot check that the mode matches the
 * descriptor; a wrong mode shows up as EBADF on the first read or write. */
LS_API LS_FILE *LS(fdopen)(int fd, const char *mode) {
    int fl, rd, wr, app;
    if (parse_mode(mode, &fl, &rd, &wr, &app) < 0) return 0;
    if (fd < 0 || fd > 32767) {
        LS_ERRNO = LS_EBADF;
        return 0;
    }
    LS_FILE *f = alloc_file();
    if (!f) return 0;
    return setup(f, fd, rd, wr, app);
}

LS_API int LS(fclose)(LS_FILE *f) {
    if (!f || !PR(f)->open) {
        LS_ERRNO = LS_EBADF;
        return EOF_;
    }
    fpriv *p = PR(f);
    int rc = 0;
    f->r = f->w = 0;
    if (p->dir == DIR_WRITE) {
        if (flush_wr(f) < 0) rc = EOF_;
    } else if (p->dir == DIR_READ) {
        drop_input(f);
    }
    int err = LS_ERRNO;
    if (LS(close)(f->fd) < 0) rc = EOF_;
    else if (rc) LS_ERRNO = err;
    if (p->ownbuf) LS(free)(p->buf);
    p->buf = 0;
    p->ownbuf = 0;
    p->open = 0;
    p->dir = DIR_NONE;
    f->fd = -1;
    f->flags = 0;
    return rc;
}

LS_API int LS(fflush)(LS_FILE *f) {
    if (!f) {
        int rc = 0;
        for (int i = 0; i < 3 + NFILES; i++)
            if (PR(&files[i])->open && PR(&files[i])->dir == DIR_WRITE && flush_wr(&files[i]) < 0) rc = EOF_;
        return rc;
    }
    f->r = f->w = 0;
    fpriv *p = PR(f);
    if (!p->open) {
        LS_ERRNO = LS_EBADF;
        return EOF_;
    }
    if (p->dir == DIR_WRITE) return flush_wr(f) < 0 ? EOF_ : 0;
    if (p->dir == DIR_READ) drop_input(f);
    return 0;
}

void __ls_stdio_flushall(void) {
    for (int i = 0; i < 3 + NFILES; i++)
        if (PR(&files[i])->open && PR(&files[i])->dir == DIR_WRITE) flush_wr(&files[i]);
}

/* ---- reading and writing ---- */
LS_API int LS(fgetc)(LS_FILE *f) { return get1(f); }
LS_API int LS(getc)(LS_FILE *f) { return get1(f); }
LS_API int LS(getchar)(void) { return get1(LS(__stdinp)); }
LS_API int LS(getc_unlocked)(LS_FILE *f) { return get1(f); }
LS_API int LS(getchar_unlocked)(void) { return get1(LS(__stdinp)); }
LS_API int LS(fputc)(int c, LS_FILE *f) { return put1(f, c); }
LS_API int LS(putc)(int c, LS_FILE *f) { return put1(f, c); }
LS_API int LS(putchar)(int c) { return put1(LS(__stdoutp), c); }
LS_API int LS(putc_unlocked)(int c, LS_FILE *f) { return put1(f, c); }
LS_API int LS(putchar_unlocked)(int c) { return put1(LS(__stdoutp), c); }
LS_API void LS(flockfile)(LS_FILE *f) { (void)f; }
LS_API void LS(funlockfile)(LS_FILE *f) { (void)f; }
LS_API int LS(ftrylockfile)(LS_FILE *f) { (void)f; return 0; }

LS_API size_t LS(fread)(void *ptr, size_t size, size_t nmemb, LS_FILE *f) {
    if (size == 0 || nmemb == 0) return 0;
    if (nmemb > (size_t)-1 / size) {
        LS_ERRNO = LS_EOVERFLOW;
        f->flags |= LS_F_ERR;
        return 0;
    }
    return get_bytes(f, ptr, size * nmemb) / size;
}

LS_API size_t LS(fwrite)(const void *ptr, size_t size, size_t nmemb, LS_FILE *f) {
    if (size == 0 || nmemb == 0) return 0;
    if (nmemb > (size_t)-1 / size) {
        LS_ERRNO = LS_EOVERFLOW;
        f->flags |= LS_F_ERR;
        return 0;
    }
    return put_bytes(f, ptr, size * nmemb) / size;
}

LS_API char *LS(fgets)(char *s, int n, LS_FILE *f) {
    if (n <= 0) {
        LS_ERRNO = LS_EINVAL;
        return 0;
    }
    int i = 0, had_err = f->flags & LS_F_ERR;
    while (i < n - 1) {
        int c = get1(f);
        if (c == EOF_) {
            /* NULL for nothing read, or a read error in this call (an error
             * flag left over from before doesn't lose the line: macOS). */
            if (i == 0 || (!had_err && (f->flags & LS_F_ERR))) return 0;
            break;
        }
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    s[i] = 0;
    return s;
}

LS_API int LS(fputs)(const char *s, LS_FILE *f) {
    size_t n = LS(strlen)(s);
    if (put_bytes(f, s, n) != n) return EOF_;
    return (int)n;                                        /* macOS returns the length */
}

LS_API int LS(puts)(const char *s) {
    LS_FILE *f = LS(__stdoutp);
    size_t n = LS(strlen)(s);
    if (put_bytes(f, s, n) != n || put1(f, '\n') == EOF_) return EOF_;
    return '\n';                                          /* macOS returns 10 */
}

LS_API int LS(ungetc)(int c, LS_FILE *f) {
    f->r = f->w = 0;
    if (c == EOF_) return EOF_;
    fpriv *p = PR(f);
    if (to_read(f) < 0) return EOF_;
    if (p->rd_pos > 0) p->buf[--p->rd_pos] = (unsigned char)c;
    else if (p->ugn < UGMAX) p->ug[p->ugn++] = (unsigned char)c;
    else return EOF_;
    f->flags &= (short)~LS_F_EOF;
    return (unsigned char)c;
}

/* ---- positions ---- */
static int do_seek(LS_FILE *f, ls_off_t off, int whence) {
    f->r = f->w = 0;
    fpriv *p = PR(f);
    if (!p->open) {
        LS_ERRNO = LS_EBADF;
        return -1;
    }
    if (whence != LS_SEEK_SET && whence != LS_SEEK_CUR && whence != LS_SEEK_END) {
        LS_ERRNO = LS_EINVAL;
        return -1;
    }
    if (p->dir == DIR_WRITE && flush_wr(f) < 0) return -1;
    if (whence == LS_SEEK_CUR) off -= (ls_off_t)(p->rd_len - p->rd_pos) + p->ugn;
    if (LS(lseek)(f->fd, off, whence) < 0) return -1;
    p->rd_pos = p->rd_len = 0;
    p->ugn = 0;
    p->dir = DIR_NONE;
    f->flags &= (short)~LS_F_EOF;
    return 0;
}

static ls_off_t do_tell(LS_FILE *f) {
    f->r = f->w = 0;
    fpriv *p = PR(f);
    if (!p->open) {
        LS_ERRNO = LS_EBADF;
        return -1;
    }
    ls_off_t pos = LS(lseek)(f->fd, 0, LS_SEEK_CUR);
    if (pos < 0) return -1;
    if (p->dir == DIR_WRITE) pos += p->wr_len;
    else if (p->dir == DIR_READ) pos -= (ls_off_t)(p->rd_len - p->rd_pos) + p->ugn;
    if (pos < 0) {                        /* pushed back before the start: macOS says -1 */
        LS_ERRNO = LS_EINVAL;
        return -1;
    }
    return pos;
}

LS_API int LS(fseek)(LS_FILE *f, long off, int whence) { return do_seek(f, off, whence); }
LS_API int LS(fseeko)(LS_FILE *f, ls_off_t off, int whence) { return do_seek(f, off, whence); }
LS_API long LS(ftell)(LS_FILE *f) { return (long)do_tell(f); }
LS_API ls_off_t LS(ftello)(LS_FILE *f) { return do_tell(f); }

LS_API void LS(rewind)(LS_FILE *f) {
    do_seek(f, 0, LS_SEEK_SET);
    f->flags &= (short)~(LS_F_EOF | LS_F_ERR);
}

LS_API int LS(feof)(LS_FILE *f) { return (f->flags & LS_F_EOF) != 0; }
LS_API int LS(ferror)(LS_FILE *f) { return (f->flags & LS_F_ERR) != 0; }
LS_API void LS(clearerr)(LS_FILE *f) { f->flags &= (short)~(LS_F_EOF | LS_F_ERR); }

LS_API int LS(fileno)(LS_FILE *f) {
    if (!f || !PR(f)->open) {
        LS_ERRNO = LS_EBADF;
        return -1;
    }
    return f->fd;
}

/* ---- buffering ---- */
LS_API int LS(setvbuf)(LS_FILE *f, char *buf, int mode, size_t size) {
    fpriv *p = PR(f);
    if (!p->open || mode < 0 || mode > 2) {
        LS_ERRNO = LS_EINVAL;
        return -1;
    }
    f->r = f->w = 0;
    if (p->dir == DIR_WRITE) flush_wr(f);
    else if (p->dir == DIR_READ) drop_input(f);
    if (p->ownbuf) LS(free)(p->buf);
    p->buf = 0;
    p->ownbuf = 0;
    p->bufsize = 0;
    p->dir = DIR_NONE;
    p->bufmode = mode == 0 ? BM_FULL : mode == 1 ? BM_LINE : BM_NONE;
    if (mode != 2 && buf && size > 0) {
        p->buf = (unsigned char *)buf;
        p->bufsize = size > 0x7fffffff ? 0x7fffffff : (int)size;
    }
    return 0;
}

LS_API void LS(setbuf)(LS_FILE *f, char *buf) { LS(setvbuf)(f, buf, buf ? 0 : 2, 1024); }
LS_API int LS(setlinebuf)(LS_FILE *f) { return LS(setvbuf)(f, 0, 1, 0); }

/* ---- the printf family on streams ---- */
struct fctx {
    LS_FILE *f;
    int failed;
};

static int file_sink(void *ctx, const char *s, size_t n) {
    struct fctx *c = ctx;
    if (put_bytes(c->f, s, n) != n) {
        c->failed = 1;
        return -1;
    }
    return 0;
}

LS_API int LS(vfprintf)(LS_FILE *f, const char *fmt, va_list ap) {
    struct fctx c = { f, 0 };
    int r = __ls_vformat(file_sink, &c, fmt, ap);
    return c.failed ? -1 : r;
}

LS_API int LS(fprintf)(LS_FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(vfprintf)(f, fmt, ap);
    va_end(ap);
    return r;
}

LS_API int LS(vprintf)(const char *fmt, va_list ap) { return LS(vfprintf)(LS(__stdoutp), fmt, ap); }

LS_API int LS(printf)(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(vfprintf)(LS(__stdoutp), fmt, ap);
    va_end(ap);
    return r;
}

struct dctx {
    int fd;
    int failed;
};

static int fd_sink(void *ctx, const char *s, size_t n) {
    struct dctx *c = ctx;
    while (n) {
        ls_ssize_t w = LS(write)(c->fd, s, n);
        if (w <= 0) {
            c->failed = 1;
            return -1;
        }
        s += w;
        n -= (size_t)w;
    }
    return 0;
}

LS_API int LS(vdprintf)(int fd, const char *fmt, va_list ap) {
    struct dctx c = { fd, 0 };
    int r = __ls_vformat(fd_sink, &c, fmt, ap);
    return c.failed ? -1 : r;
}

LS_API int LS(dprintf)(int fd, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(vdprintf)(fd, fmt, ap);
    va_end(ap);
    return r;
}

/* "prefix: message\n" on stderr, in one write when it fits in 512 bytes. */
LS_API void LS(perror)(const char *s) {
    const char *msg = LS(strerror)(LS_ERRNO);
    size_t pl = s ? LS(strlen)(s) : 0, ml = LS(strlen)(msg);
    char buf[512];
    LS_FILE *f = LS(__stderrp);
    if (pl + ml + 3 <= sizeof buf) {
        size_t n = 0;
        if (pl) {
            for (size_t i = 0; i < pl; i++) buf[n++] = s[i];
            buf[n++] = ':';
            buf[n++] = ' ';
        }
        for (size_t i = 0; i < ml; i++) buf[n++] = msg[i];
        buf[n++] = '\n';
        put_bytes(f, buf, n);
        return;
    }
    if (pl) {
        put_bytes(f, s, pl);
        put_bytes(f, ": ", 2);
    }
    put_bytes(f, msg, ml);
    put_bytes(f, "\n", 1);
}

/* ---- getline ---- */
LS_API ls_ssize_t LS(getdelim)(char **lp, size_t *np, int delim, LS_FILE *f) {
    if (!lp || !np || !f) {
        LS_ERRNO = LS_EINVAL;
        return -1;
    }
    if (!*lp || *np == 0) {
        char *b = LS(realloc)(*lp, 128);
        if (!b) {
            LS_ERRNO = LS_ENOMEM;
            return -1;
        }
        *lp = b;
        *np = 128;
    }
    size_t len = 0;
    int c;
    while ((c = get1(f)) != EOF_) {
        if (len + 2 > *np) {
            size_t nn = *np * 2;
            char *b = LS(realloc)(*lp, nn);
            if (!b) {
                LS_ERRNO = LS_ENOMEM;
                return -1;
            }
            *lp = b;
            *np = nn;
        }
        (*lp)[len++] = (char)c;
        if (c == delim) break;
    }
    (*lp)[len] = 0;
    if (c == EOF_ && (len == 0 || (f->flags & LS_F_ERR))) return -1;
    return (ls_ssize_t)len;
}

LS_API ls_ssize_t LS(getline)(char **lp, size_t *np, LS_FILE *f) { return LS(getdelim)(lp, np, '\n', f); }
