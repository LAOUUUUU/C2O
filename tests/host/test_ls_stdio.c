/* libSystem v0 host tests: stdio.c. Our own code.
 *
 * Files live in a temporary directory (mkdtemp). The main check is a
 * model test: random fwrite/fread/fgetc/fputc/fseek/ftell/fflush calls on
 * a "w+" stream against an in-memory copy of the file, across buffer
 * boundaries. Around it: modes, error and EOF flags, ungetc, line reading,
 * setvbuf, the SDK macros' entry points (__srget/__swbuf), and forked
 * children whose stdout/stderr are pipes (line buffering, printf, perror,
 * exit() flushing). */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "ls.h"

typedef LS_FILE F;

F *c2o_fopen(const char *, const char *);
F *c2o_fdopen(int, const char *);
int c2o_fclose(F *);
int c2o_fflush(F *);
size_t c2o_fread(void *, size_t, size_t, F *);
size_t c2o_fwrite(const void *, size_t, size_t, F *);
int c2o_fgetc(F *);
int c2o_getc(F *);
int c2o_getchar(void);
char *c2o_fgets(char *, int, F *);
int c2o_fputc(int, F *);
int c2o_putc(int, F *);
int c2o_putchar(int);
int c2o_fputs(const char *, F *);
int c2o_puts(const char *);
int c2o_ungetc(int, F *);
int c2o_fseek(F *, long, int);
int c2o_fseeko(F *, long long, int);
long c2o_ftell(F *);
long long c2o_ftello(F *);
void c2o_rewind(F *);
int c2o_feof(F *);
int c2o_ferror(F *);
void c2o_clearerr(F *);
int c2o_fileno(F *);
int c2o_setvbuf(F *, char *, int, size_t);
void c2o_setbuf(F *, char *);
int c2o_setlinebuf(F *);
int c2o_printf(const char *, ...);
int c2o_fprintf(F *, const char *, ...);
int c2o_vprintf(const char *, va_list);
int c2o_vfprintf(F *, const char *, va_list);
int c2o_dprintf(int, const char *, ...);
int c2o_vdprintf(int, const char *, va_list);
void c2o_perror(const char *);
long c2o_getline(char **, size_t *, F *);
long c2o_getdelim(char **, size_t *, int, F *);
int c2o___srget(F *);
int c2o___swbuf(int, F *);

#define SEEK_S 0
#define SEEK_C 1
#define SEEK_E 2
#define EOF_ (-1)

static uint64_t rs = 0x2545f4914f6cdd1dull;
static uint64_t rnd(void) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return rs;
}
static unsigned rn(unsigned n) { return (unsigned)(rnd() % n); }

static char dir[64];
static char *path(const char *name) {
    static char p[8][160];
    static int k;
    char *r = p[k++ & 7];
    snprintf(r, 160, "%s/%s", dir, name);
    return r;
}

static size_t slurp(const char *p, unsigned char *buf, size_t cap) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) return (size_t)-1;
    size_t n = 0;
    ssize_t k;
    while (n < cap && (k = read(fd, buf + n, cap - n)) > 0) n += (size_t)k;
    close(fd);
    return n;
}

static void put_file(const char *p, const void *data, size_t n) {
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)!write(fd, data, n);
        close(fd);
    }
}

/* ---- the model test ---- */
static unsigned char model[1 << 18];
static size_t msize, mpos;

static void m_write(const unsigned char *d, size_t n) {
    if (mpos > msize) memset(model + msize, 0, mpos - msize);
    memcpy(model + mpos, d, n);
    mpos += n;
    if (mpos > msize) msize = mpos;
}

static void model_test(long iters, unsigned bufmode) {
    const char *p = path("model.bin");
    F *f = c2o_fopen(p, "w+");
    CHECK(f != 0);
    if (!f) return;
    if (bufmode == 1) CHECK(c2o_setvbuf(f, 0, 1, 0) == 0);
    if (bufmode == 2) CHECK(c2o_setvbuf(f, 0, 2, 0) == 0);
    if (bufmode == 3) {
        static char ub[7];
        CHECK(c2o_setvbuf(f, ub, 0, sizeof ub) == 0);
    }
    msize = mpos = 0;
    unsigned char tmp[9000], got[9000];
    int bad = 0;
    for (long it = 0; it < iters && !bad; it++) {
        switch (rn(9)) {
        case 0: case 1: {
            size_t n = rn(4) == 0 ? rn(9000) : rn(60);
            for (size_t i = 0; i < n; i++) tmp[i] = (unsigned char)rnd();
            if (c2o_fwrite(tmp, 1, n, f) != n) bad = 1;
            m_write(tmp, n);
            break;
        }
        case 2: case 3: {
            size_t n = rn(4) == 0 ? rn(9000) : rn(60);
            size_t want = msize > mpos ? (msize - mpos < n ? msize - mpos : n) : 0;
            size_t k = c2o_fread(got, 1, n, f);
            if (k != want || memcmp(got, model + mpos, want)) bad = 1;
            mpos += want;
            break;
        }
        case 4: {
            long off = (long)rn((unsigned)msize + 40);
            if (c2o_fseek(f, off, SEEK_S)) bad = 1;
            mpos = (size_t)off;
            break;
        }
        case 5: {
            long lo = -(long)(mpos < 3000 ? mpos : 3000);
            long d = lo + (long)rn((unsigned)(-lo + 60));
            if (c2o_fseek(f, d, SEEK_C)) bad = 1;
            mpos = (size_t)((long)mpos + d);
            break;
        }
        case 6: {
            long lo = -(long)(msize < 3000 ? msize : 3000);
            long d = lo + (long)rn((unsigned)(-lo + 30));
            if (c2o_fseek(f, d, SEEK_E)) bad = 1;
            mpos = (size_t)((long)msize + d);
            break;
        }
        case 7:
            if (c2o_ftell(f) != (long)mpos || c2o_ftello(f) != (long long)mpos) bad = 1;
            if (rn(3) == 0 && c2o_fflush(f)) bad = 1;
            break;
        default:
            if (rn(2)) {
                unsigned char c = (unsigned char)rnd();
                if (c2o_fputc(c, f) != c) bad = 1;
                m_write(&c, 1);
            } else {
                int c = c2o_fgetc(f);
                if (mpos < msize) {
                    if (c != model[mpos]) bad = 1;
                    mpos++;
                    if (rn(3) == 0) {                     /* push it back and read it again */
                        if (c2o_ungetc(c, f) != c) bad = 1;
                        mpos--;
                        if (c2o_ftell(f) != (long)mpos) bad = 1;
                        if (c2o_fgetc(f) != c) bad = 1;
                        mpos++;
                    }
                } else if (c != EOF_) {
                    bad = 1;
                }
            }
            break;
        }
        if (msize > sizeof model - 20000) {              /* keep the model bounded */
            if (c2o_fseek(f, 0, SEEK_S)) bad = 1;
            c2o_fflush(f);
            if (truncate(p, 0)) bad = 1;
            msize = mpos = 0;
        }
    }
    CHECK(!bad);
    if (bad) fprintf(stderr, "model test mode %u failed (size %zu pos %zu)\n", bufmode, msize, mpos);
    CHECK(c2o_fclose(f) == 0);
    static unsigned char all[sizeof model];
    size_t n = slurp(p, all, sizeof all);
    CHECK(n == msize && !memcmp(all, model, msize));
}

/* ---- ordinary round trips ---- */
static void roundtrip(void) {
    enum { N = 300000 };
    static unsigned char data[N], back[N];
    for (size_t i = 0; i < N; i++) data[i] = (unsigned char)rnd();
    const char *p = path("rt.bin");
    F *f = c2o_fopen(p, "w");
    CHECK(f && c2o_fileno(f) >= 3);
    size_t pos = 0;
    while (pos < N) {
        size_t n = rn(3) == 0 ? rn(20000) + 1 : rn(300) + 1;
        if (n > N - pos) n = N - pos;
        CHECK(c2o_fwrite(data + pos, 1, n, f) == n);
        pos += n;
    }
    CHECK(c2o_ftell(f) == N);
    CHECK(c2o_fclose(f) == 0);
    static unsigned char disk[N];
    CHECK(slurp(p, disk, N) == N && !memcmp(disk, data, N));
    f = c2o_fopen(p, "rb");
    pos = 0;
    while (pos < N) {
        size_t n = rn(3) == 0 ? rn(20000) + 1 : rn(300) + 1;
        if (n > N - pos) n = N - pos;
        if (rn(2)) {
            CHECK(c2o_fread(back + pos, 1, n, f) == n);
            pos += n;
        } else {
            for (size_t i = 0; i < n; i++) back[pos + i] = (unsigned char)c2o_fgetc(f);
            pos += n;
        }
    }
    CHECK(!memcmp(back, data, N));
    CHECK(c2o_fgetc(f) == EOF_ && c2o_feof(f) && !c2o_ferror(f));
    CHECK((f->flags & 0x20) != 0 && (f->flags & 0x40) == 0);
    CHECK(c2o_fread(back, 1, 10, f) == 0);
    c2o_clearerr(f);
    CHECK(!c2o_feof(f) && (f->flags & 0x20) == 0);
    /* item counts: whole items only */
    c2o_rewind(f);
    CHECK(c2o_fread(back, 7, 100000, f) == N / 7);
    c2o_rewind(f);
    CHECK(c2o_fread(back, 3, 0, f) == 0 && c2o_fread(back, 0, 3, f) == 0);
    CHECK(c2o_ftell(f) == 0);
    *c2o___error() = 0;
    CHECK(c2o_fread(back, (size_t)1 << 40, (size_t)1 << 40, f) == 0 && *c2o___error() == LS_EOVERFLOW);
    c2o_fclose(f);
    /* fwrite items */
    f = c2o_fopen(p, "w");
    CHECK(c2o_fwrite("abcdefghij", 3, 3, f) == 3 && c2o_ftell(f) == 9);
    CHECK(c2o_fwrite("x", 1, 0, f) == 0);
    c2o_fclose(f);
}

static void text_lines(void) {
    const char *p = path("lines.txt");
    const char *txt = "first\nsecond line\n\nlast without newline";
    put_file(p, txt, strlen(txt));
    F *f = c2o_fopen(p, "r");
    char b[64];
    CHECK_STR(c2o_fgets(b, sizeof b, f), "first\n");
    CHECK_STR(c2o_fgets(b, 4, f), "sec");
    CHECK_STR(c2o_fgets(b, sizeof b, f), "ond line\n");
    CHECK_STR(c2o_fgets(b, sizeof b, f), "\n");
    CHECK(c2o_fgets(b, 1, f) == b && b[0] == 0);
    CHECK(c2o_fgets(b, 0, f) == 0);
    CHECK_STR(c2o_fgets(b, sizeof b, f), "last without newline");
    CHECK(c2o_fgets(b, sizeof b, f) == 0 && c2o_feof(f));
    c2o_fclose(f);
    /* getline and getdelim */
    static char big[1000];
    memset(big, 'z', sizeof big - 1);
    big[sizeof big - 1] = 0;
    FILE *h = fopen(p, "w");
    fprintf(h, "short\n%s\n\nx;y;z", big);
    fclose(h);
    f = c2o_fopen(p, "r");
    char *line = 0;
    size_t cap = 0;
    CHECK(c2o_getline(&line, &cap, f) == 6 && !strcmp(line, "short\n") && cap >= 7);
    CHECK(c2o_getline(&line, &cap, f) == 1000 && line[999] == '\n' && line[998] == 'z' && line[1000] == 0 && cap >= 1001);
    CHECK(c2o_getline(&line, &cap, f) == 1 && !strcmp(line, "\n"));
    CHECK(c2o_getdelim(&line, &cap, ';', f) == 2 && !strcmp(line, "x;"));
    CHECK(c2o_getdelim(&line, &cap, ';', f) == 2 && !strcmp(line, "y;"));
    CHECK(c2o_getline(&line, &cap, f) == 1 && !strcmp(line, "z"));
    CHECK(c2o_getline(&line, &cap, f) == -1 && c2o_feof(f));
    c2o_fclose(f);
    c2o_free(line);
    CHECK(c2o_getline(0, &cap, f) == -1);
    /* a caller-supplied small buffer is grown */
    f = c2o_fopen(p, "r");
    line = c2o_malloc(2);
    cap = 2;
    CHECK(c2o_getline(&line, &cap, f) == 6 && !strcmp(line, "short\n"));
    c2o_free(line);
    c2o_fclose(f);
}

/* An error flag left from before doesn't lose fgets' last line (macOS). */
static void fgets_old_error(void) {
    const char *p = path("olderr.txt");
    put_file(p, "first\nlast", 10);
    F *f = c2o_fopen(p, "r");
    char line[32];
    CHECK(c2o_fputc('x', f) == EOF_ && c2o_ferror(f));   /* a write on a read-only stream sets the error */
    CHECK(c2o_fgets(line, sizeof line, f) && !strcmp(line, "first\n"));
    CHECK(c2o_fgets(line, sizeof line, f) && !strcmp(line, "last"));
    CHECK(!c2o_fgets(line, sizeof line, f));
    c2o_fclose(f);
#ifdef __APPLE__
    FILE *h = fopen(p, "r");
    CHECK(fputc('x', h) == EOF && ferror(h));
    CHECK(fgets(line, sizeof line, h) && fgets(line, sizeof line, h) && !strcmp(line, "last"));
    fclose(h);
#endif
}

static void ungetc_tests(void) {
    const char *p = path("ung.txt");
    put_file(p, "abc", 3);
    F *f = c2o_fopen(p, "r");
    CHECK(c2o_ungetc(EOF_, f) == EOF_);
    CHECK(c2o_ungetc('Q', f) == 'Q');
    CHECK(c2o_ungetc('R', f) == 'R');
    CHECK(c2o_ftell(f) == -1);                       /* pushed back before the start: -1 on macOS too */
    CHECK(c2o_fgetc(f) == 'R' && c2o_fgetc(f) == 'Q' && c2o_fgetc(f) == 'a');
    CHECK(c2o_ftell(f) == 1);
    CHECK(c2o_ungetc('a', f) == 'a' && c2o_ftell(f) == 0 && c2o_fgetc(f) == 'a');
    CHECK(c2o_fgetc(f) == 'b' && c2o_fgetc(f) == 'c' && c2o_fgetc(f) == EOF_ && c2o_feof(f));
    CHECK(c2o_ungetc('Z', f) == 'Z' && !c2o_feof(f));       /* clears EOF */
    CHECK(c2o_fgetc(f) == 'Z' && c2o_fgetc(f) == EOF_);
    c2o_rewind(f);
    char b[8];
    CHECK(c2o_ungetc('1', f) == '1' && c2o_ungetc('2', f) == '2' && c2o_ungetc('3', f) == '3' && c2o_ungetc('4', f) == '4');
    CHECK(c2o_fread(b, 1, 7, f) == 7 && !memcmp(b, "4321abc", 7));
    c2o_fclose(f);
    /* not on a write-only stream */
    f = c2o_fopen(p, "w");
    *c2o___error() = 0;
    CHECK(c2o_ungetc('x', f) == EOF_ && *c2o___error() == LS_EBADF);
    c2o_fclose(f);
}

static void modes(void) {
    const char *p = path("modes.txt");
    unsigned char b[64];
    F *f;
    put_file(p, "hello", 5);
    /* a: appends whatever the position */
    f = c2o_fopen(p, "a");
    CHECK(f && c2o_ftell(f) == 5);
    CHECK(c2o_fseek(f, 0, SEEK_S) == 0);
    CHECK(c2o_fputs("++", f) == 2 && c2o_fflush(f) == 0);
    CHECK(c2o_fclose(f) == 0 && slurp(p, b, sizeof b) == 7 && !memcmp(b, "hello++", 7));
    /* a+: reads from the start after rewind, writes at the end */
    f = c2o_fopen(p, "a+");
    CHECK(f && c2o_ftell(f) == 7);
    c2o_rewind(f);
    CHECK(c2o_fgetc(f) == 'h');
    CHECK(c2o_fputc('!', f) == '!');
    c2o_fclose(f);
    CHECK(slurp(p, b, sizeof b) == 8 && !memcmp(b, "hello++!", 8));
    /* r+: read then write at the right place */
    f = c2o_fopen(p, "r+");
    CHECK(c2o_fgetc(f) == 'h' && c2o_fgetc(f) == 'e');
    CHECK(c2o_fputc('L', f) == 'L');                      /* lands at offset 2 */
    CHECK(c2o_fgetc(f) == 'l' && c2o_ftell(f) == 4);
    c2o_fclose(f);
    CHECK(slurp(p, b, sizeof b) == 8 && !memcmp(b, "heLlo++!", 8));
    /* w+ truncates, then read back */
    f = c2o_fopen(p, "w+b");
    CHECK(c2o_fputs("xyz", f) == 3);
    c2o_rewind(f);
    CHECK(c2o_fgetc(f) == 'x' && c2o_fgetc(f) == 'y' && c2o_fgetc(f) == 'z' && c2o_fgetc(f) == EOF_);
    c2o_fclose(f);
    /* r on a missing file, bad modes, wx on an existing file */
    *c2o___error() = 0;
    CHECK(c2o_fopen(path("missing"), "r") == 0 && *c2o___error() == LS_ENOENT);
    *c2o___error() = 0;
    CHECK(c2o_fopen(p, "q") == 0 && *c2o___error() == LS_EINVAL);
    *c2o___error() = 0;
    CHECK(c2o_fopen(p, "") == 0 && *c2o___error() == LS_EINVAL);
    *c2o___error() = 0;
    CHECK(c2o_fopen(p, "wx") == 0 && *c2o___error() == LS_EEXIST);
    f = c2o_fopen(path("newx"), "wxe");
    CHECK(f != 0);
    if (f) c2o_fclose(f);
    /* wrong direction: error flag and EBADF */
    f = c2o_fopen(p, "r");
    *c2o___error() = 0;
    CHECK(c2o_fputc('a', f) == EOF_ && *c2o___error() == LS_EBADF && c2o_ferror(f) && (f->flags & 0x40));
    CHECK(c2o_fwrite("a", 1, 1, f) == 0);
    c2o_clearerr(f);
    CHECK(!c2o_ferror(f));
    c2o_fclose(f);
    f = c2o_fopen(p, "w");
    *c2o___error() = 0;
    CHECK(c2o_fgetc(f) == EOF_ && *c2o___error() == LS_EBADF && c2o_ferror(f));
    CHECK(c2o_fread(b, 1, 1, f) == 0);
    c2o_fclose(f);
    /* seek errors */
    f = c2o_fopen(p, "w+");
    *c2o___error() = 0;
    CHECK(c2o_fseek(f, 0, 7) == -1 && *c2o___error() == LS_EINVAL);
    CHECK(c2o_fseek(f, -5, SEEK_S) == -1);
    CHECK(c2o_fseeko(f, 10, SEEK_S) == 0 && c2o_ftello(f) == 10);
    c2o_fclose(f);
    /* fdopen */
    int fd = open(p, O_WRONLY | O_TRUNC);
    f = c2o_fdopen(fd, "w");
    CHECK(f && c2o_fileno(f) == fd);
    CHECK(c2o_fputs("fd", f) == 2 && c2o_fclose(f) == 0);
    CHECK(slurp(p, b, sizeof b) == 2 && !memcmp(b, "fd", 2));
    *c2o___error() = 0;
    CHECK(c2o_fdopen(-1, "r") == 0 && *c2o___error() == LS_EBADF);
    CHECK(c2o_fdopen(0, "z") == 0);
    CHECK(close(fd) == -1);                               /* fclose closed it */
    /* fileno of a closed stream, fclose twice */
    f = c2o_fopen(p, "r");
    c2o_fclose(f);
    CHECK(c2o_fileno(f) == -1);
    CHECK(c2o_fclose(f) == EOF_);
    CHECK(c2o_fclose(0) == EOF_);
    CHECK(c2o_fileno(c2o___stdoutp) == 1 && c2o_fileno(c2o___stdinp) == 0 && c2o_fileno(c2o___stderrp) == 2);
}

static void emfile(void) {
    F *fs[80];
    int n = 0;
    const char *p = path("many.txt");
    put_file(p, "x", 1);
    for (; n < 80; n++) {
        *c2o___error() = 0;
        fs[n] = c2o_fopen(p, "r");
        if (!fs[n]) break;
    }
    CHECK(n == 64 && *c2o___error() == LS_EMFILE);
    for (int i = 0; i < n; i++) c2o_fclose(fs[i]);
    F *f = c2o_fopen(p, "r");                              /* slots come back */
    CHECK(f != 0);
    if (f) c2o_fclose(f);
}

static void buffering(void) {
    const char *p = path("buf.txt");
    unsigned char b[64];
    F *f = c2o_fopen(p, "w");
    c2o_fputs("pending", f);
    CHECK(slurp(p, b, sizeof b) == 0);                     /* fully buffered: nothing on disk yet */
    F *g = c2o_fopen(path("buf2.txt"), "w");
    c2o_fputs("other", g);
    CHECK(c2o_fflush(0) == 0);                             /* fflush(NULL) flushes every stream */
    CHECK(slurp(p, b, sizeof b) == 7 && slurp(path("buf2.txt"), b, sizeof b) == 5);
    c2o_fputs("more", f);
    CHECK(slurp(p, b, sizeof b) == 7);
    CHECK(c2o_fclose(f) == 0 && slurp(p, b, sizeof b) == 11);   /* fclose flushes */
    c2o_fclose(g);
    /* unbuffered */
    f = c2o_fopen(p, "w");
    CHECK(c2o_setvbuf(f, 0, 2, 0) == 0);
    c2o_fputc('u', f);
    CHECK(slurp(p, b, sizeof b) == 1);
    c2o_fputs("nbuf", f);
    CHECK(slurp(p, b, sizeof b) == 5);
    c2o_fclose(f);
    /* line buffered */
    f = c2o_fopen(p, "w");
    CHECK(c2o_setlinebuf(f) == 0);
    c2o_fputs("no newline", f);
    CHECK(slurp(p, b, sizeof b) == 0);
    c2o_fputs(" yet\nrest", f);
    CHECK(slurp(p, b, sizeof b) >= 14);                    /* up to and including the newline */
    c2o_fclose(f);
    CHECK(slurp(p, b, sizeof b) == 19);
    /* a small user buffer: output is correct whatever its size */
    char ub[5];
    f = c2o_fopen(p, "w");
    CHECK(c2o_setvbuf(f, ub, 0, sizeof ub) == 0);
    c2o_fputs("0123456789abcdef", f);
    CHECK(slurp(p, b, sizeof b) >= 15 && slurp(p, b, sizeof b) <= 16);
    c2o_fclose(f);
    CHECK(slurp(p, b, sizeof b) == 16 && !memcmp(b, "0123456789abcdef", 16));
    f = c2o_fopen(p, "r");
    static char sb[1024];                                  /* setbuf wants a BUFSIZ buffer */
    c2o_setbuf(f, sb);
    CHECK(c2o_fgetc(f) == '0' && c2o_ftell(f) == 1);
    c2o_fclose(f);
    f = c2o_fopen(p, "r");
    c2o_setbuf(f, 0);
    CHECK(c2o_fgetc(f) == '0' && c2o_fgetc(f) == '1' && c2o_ftell(f) == 2);
    *c2o___error() = 0;
    CHECK(c2o_setvbuf(f, 0, 9, 0) == -1 && *c2o___error() == LS_EINVAL);
    c2o_fclose(f);
}

static void macros(void) {
    /* What the SDK's inline getc/putc do: decrement r or w, then call us. */
    const char *p = path("mac.txt");
    F *f = c2o_fopen(p, "w+");
    CHECK(f->r == 0 && f->w == 0 && f->lbfsize == 0);
    f->w = -1;
    CHECK(c2o___swbuf('A', f) == 'A' && f->w == 0 && f->r == 0);
    f->w = -1;
    CHECK(c2o___swbuf(0x141, f) == 0x41 && f->w == 0);       /* converted to unsigned char */
    c2o_rewind(f);
    f->r = -1;
    CHECK(c2o___srget(f) == 'A' && f->r == 0 && f->w == 0);
    f->r = -1;
    CHECK(c2o___srget(f) == 'A' && f->r == 0);
    f->r = -1;
    CHECK(c2o___srget(f) == EOF_ && f->r == 0 && (f->flags & 0x20) && c2o_feof(f));
    CHECK(f->fd == c2o_fileno(f) && f->p == 0);
    f->flags &= (short)~0x20;
    CHECK(!c2o_feof(f));
    c2o_fclose(f);
    /* write to a read-only stream through __swbuf */
    f = c2o_fopen(p, "r");
    f->w = -1;
    CHECK(c2o___swbuf('x', f) == EOF_ && f->w == 0 && (f->flags & 0x40));
    c2o_fclose(f);
    CHECK(c2o___stdinp->fd == 0 && c2o___stdoutp->fd == 1 && c2o___stderrp->fd == 2);
    CHECK(c2o___stdoutp->lbfsize == 0 && c2o___stdoutp->r == 0 && c2o___stdoutp->w == 0);
}

/* ---- children with pipes ---- */
static int wait_status(pid_t pid) {
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static size_t read_all(int fd, char *buf, size_t cap) {
    size_t n = 0;
    ssize_t k;
    while (n < cap - 1 && (k = read(fd, buf + n, cap - 1 - n)) > 0) n += (size_t)k;
    buf[n] = 0;
    return n;
}

static int has_data(int fd) {
    struct pollfd pf = { fd, POLLIN, 0 };
    return poll(&pf, 1, 100) > 0 && (pf.revents & POLLIN);
}

static int vprintf_wrap(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int r = c2o_vprintf(f, ap);
    va_end(ap);
    return r;
}

static void children(void) {
    char buf[512];
    /* line buffering of stdout, no buffering of stderr, exit() flushes */
    int po[2], pe[2], pc[2], pa[2];
    CHECK(!pipe(po) && !pipe(pe) && !pipe(pc) && !pipe(pa));
    pid_t pid = fork();
    if (pid == 0) {
        dup2(po[1], 1);
        dup2(pe[1], 2);
        char t;
        c2o_fputs("partial", c2o___stdoutp);
        c2o_fputs("e1", c2o___stderrp);
        (void)!write(pc[1], "A", 1);
        (void)!read(pa[0], &t, 1);
        c2o_fputs(" line\n", c2o___stdoutp);
        (void)!write(pc[1], "C", 1);
        (void)!read(pa[0], &t, 1);
        c2o_puts("puts");
        c2o_putchar('z');
        c2o_fputs("tail", c2o___stdoutp);
        c2o_exit(5);
    }
    close(po[1]);
    close(pe[1]);
    char t;
    CHECK(read(pc[0], &t, 1) == 1 && t == 'A');
    CHECK(!has_data(po[0]));                               /* "partial" is held back */
    CHECK(has_data(pe[0]) && read(pe[0], buf, sizeof buf) == 2 && !memcmp(buf, "e1", 2));
    (void)!write(pa[1], "B", 1);
    CHECK(read(pc[0], &t, 1) == 1 && t == 'C');
    CHECK(has_data(po[0]));
    ssize_t k = read(po[0], buf, sizeof buf);
    CHECK(k == 13 && !memcmp(buf, "partial line", 12) && buf[12] == '\n');
    (void)!write(pa[1], "D", 1);
    size_t n = read_all(po[0], buf, sizeof buf);
    CHECK(n == 10 && !memcmp(buf, "puts\nztail", 10));
    CHECK(wait_status(pid) == 5);
    close(po[0]);
    close(pe[0]);
    close(pc[0]);
    close(pc[1]);
    close(pa[0]);
    close(pa[1]);

    /* printf, vprintf, putchar through a pipe */
    int p2[2];
    CHECK(!pipe(p2));
    pid = fork();
    if (pid == 0) {
        dup2(p2[1], 1);
        int r1 = c2o_printf("%d %s %.2f\n", 42, "str", 2.5);
        int r2 = vprintf_wrap("[%5d]\n", 7);
        c2o_putchar('X');
        c2o_putchar('\n');
        char lg[3000];
        memset(lg, 'q', sizeof lg - 1);
        lg[sizeof lg - 1] = 0;
        int r3 = c2o_printf("%s\n", lg);
        c2o_printf("%d %d %d", r1, r2, r3);
        c2o_exit(0);
    }
    close(p2[1]);
    static char big[4096];
    n = read_all(p2[0], big, sizeof big);
    CHECK(wait_status(pid) == 0);
    CHECK(!strncmp(big, "42 str 2.50\n[    7]\nX\n", 22));
    CHECK(n == 22 + 3000 + (size_t)snprintf(buf, sizeof buf, "%d %d %d", 12, 8, 3000));
    CHECK(!strcmp(big + n - strlen("12 8 3000"), "12 8 3000"));
    close(p2[0]);

    /* perror text, with and without a prefix */
    CHECK(!pipe(p2));
    pid = fork();
    if (pid == 0) {
        dup2(p2[1], 2);
        *c2o___error() = 2;
        c2o_perror("pfx");
        *c2o___error() = 2;
        c2o_perror("");
        *c2o___error() = 2;
        c2o_perror(0);
        c2o_exit(0);
    }
    close(p2[1]);
    read_all(p2[0], big, sizeof big);
    wait_status(pid);
    close(p2[0]);
    snprintf(buf, sizeof buf, "pfx: %s\n%s\n%s\n", strerror(2), strerror(2), strerror(2));
    CHECK_STR(big, buf);

    /* fprintf to a file, return values, dprintf to a descriptor */
    const char *p = path("pf.txt");
    F *f = c2o_fopen(p, "w");
    CHECK(c2o_fprintf(f, "%s-%d", "ab", 12) == 5);
    CHECK(c2o_fprintf(f, "") == 0);
    CHECK(c2o_fclose(f) == 0 && slurp(p, (unsigned char *)buf, sizeof buf) == 5 && !memcmp(buf, "ab-12", 5));
    int fd = open(p, O_WRONLY | O_TRUNC);
    CHECK(c2o_dprintf(fd, "%d%s", 77, "xyz") == 5);
    close(fd);
    CHECK(slurp(p, (unsigned char *)buf, sizeof buf) == 5 && !memcmp(buf, "77xyz", 5));
    *c2o___error() = 0;
    CHECK(c2o_dprintf(-1, "x") == -1);
    f = c2o_fopen(p, "r");
    CHECK(c2o_fprintf(f, "x") == -1 && c2o_ferror(f));      /* read-only stream */
    c2o_fclose(f);
    /* a write error (full pipe closed) shows as ferror and -1 */
    f = c2o_fopen("/dev/full", "w");
    if (f) {
        CHECK(c2o_setvbuf(f, 0, 2, 0) == 0);
        CHECK(c2o_fputc('a', f) == EOF_ && c2o_ferror(f));
        c2o_fclose(f);
    }

    /* exit() flushes a stream that was never flushed or closed */
    const char *pe2 = path("exitflush.txt");
    pid = fork();
    if (pid == 0) {
        F *g = c2o_fopen(pe2, "w");
        c2o_fputs("flushed by exit", g);
        c2o_exit(9);
    }
    CHECK(wait_status(pid) == 9);
    CHECK(slurp(pe2, (unsigned char *)buf, sizeof buf) == 15 && !memcmp(buf, "flushed by exit", 15));
    /* _exit does not */
    pid = fork();
    if (pid == 0) {
        F *g = c2o_fopen(pe2, "w");
        c2o_fputs("lost", g);
        c2o__exit(0);
    }
    wait_status(pid);
    CHECK(slurp(pe2, (unsigned char *)buf, sizeof buf) == 0);
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/ls_stdio_XXXXXX");
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    roundtrip();
    for (unsigned m = 0; m < 4; m++) model_test(m == 0 ? 60000 : 20000, m);
    text_lines();
    ungetc_tests();
    fgets_old_error();
    modes();
    emfile();
    buffering();
    macros();
    children();
    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd)) fprintf(stderr, "could not remove %s\n", dir);
    CHECK_DONE("test_ls_stdio");
}
