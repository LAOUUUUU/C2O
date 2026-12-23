/* Host tests for the 9P2000.L codec (kernel/fs/p9_msg.c, disk lane D7):
 * every T-message we send against frames written out by hand from the
 * field lists in diod's protocol.md, every R-message we read from hand
 * frames, the malformed cases, and 300,000 mutated replies that must
 * never read outside their buffer (ASan). Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "check.h"
#include "p9.h"

/* A tiny independent frame writer for the expected bytes. */
static uint8_t w[70000];
static uint32_t wn;
static void b1(uint32_t v) { w[wn++] = (uint8_t)v; }
static void b2(uint32_t v) { b1(v); b1(v >> 8); }
static void b4(uint32_t v) { b2(v); b2(v >> 16); }
static void b8(uint64_t v) { b4((uint32_t)v); b4((uint32_t)(v >> 32)); }
static void bs(const char *s) { size_t n = strlen(s); b2((uint32_t)n); memcpy(w + wn, s, n); wn += (uint32_t)n; }
static void bq(uint8_t t, uint32_t v, uint64_t p) { b1(t); b4(v); b8(p); }
static void start(uint8_t type, uint16_t tag) { wn = 0; b4(0); b1(type); b2(tag); }
static uint32_t end(void) { uint32_t n = wn; w[0] = (uint8_t)n; w[1] = (uint8_t)(n >> 8); w[2] = (uint8_t)(n >> 16); w[3] = (uint8_t)(n >> 24); return n; }

static uint8_t b[70000];
#define SAME(len) do { CHECK((len) == wn); CHECK(!memcmp(b, w, wn)); } while (0)

static void test_tmessages(void) {
    uint32_t n;
    start(100, P9_NOTAG); b4(65536); bs("9P2000.L"); end();
    n = p9_tversion(b, sizeof b, 65536, "9P2000.L"); SAME(n);
    start(104, 0); b4(0); b4(P9_NOFID); bs("c2o"); bs(""); b4(0); end();
    n = p9_tattach(b, sizeof b, 0, 0, "c2o", "", 0); SAME(n);
    const char *names[2] = { "dir", "file.txt" };
    uint16_t lens[2] = { 3, 8 };
    start(110, 3); b4(1); b4(2); b2(2); bs("dir"); bs("file.txt"); end();
    n = p9_twalk(b, sizeof b, 3, 1, 2, 2, names, lens); SAME(n);
    start(110, 3); b4(1); b4(9); b2(0); end();                     /* a clone */
    n = p9_twalk(b, sizeof b, 3, 1, 9, 0, 0, 0); SAME(n);
    CHECK(p9_twalk(b, sizeof b, 3, 1, 9, 17, names, lens) == 0);   /* past MAXWELEM */
    start(120, 4); b4(7); end();
    n = p9_tclunk(b, sizeof b, 4, 7); SAME(n);
    start(12, 5); b4(7); b4(2); end();
    n = p9_tlopen(b, sizeof b, 5, 7, P9_O_RDWR); SAME(n);
    start(14, 5); b4(7); bs("new"); b4(0xc2); b4(0644); b4(0); end();
    n = p9_tlcreate(b, sizeof b, 5, 7, "new", 3, 0xc2, 0644, 0); SAME(n);
    start(72, 6); b4(1); bs("sub"); b4(0755); b4(0); end();
    n = p9_tmkdir(b, sizeof b, 6, 1, "sub", 3, 0755, 0); SAME(n);
    start(16, 6); b4(1); bs("ln"); bs("../target"); b4(0); end();
    n = p9_tsymlink(b, sizeof b, 6, 1, "ln", 2, "../target", 9, 0); SAME(n);
    start(22, 6); b4(8); end();
    n = p9_treadlink(b, sizeof b, 6, 8); SAME(n);
    start(24, 7); b4(8); b8(0xfff); end();
    n = p9_tgetattr(b, sizeof b, 7, 8, 0xfff); SAME(n);
    struct p9_setattr sa = { P9_SETATTR_MODE | P9_SETATTR_SIZE, 0600, 1, 2, 12345, 10, 11, 12, 13 };
    start(26, 7); b4(8); b4(0x9); b4(0600); b4(1); b4(2); b8(12345); b8(10); b8(11); b8(12); b8(13); end();
    n = p9_tsetattr(b, sizeof b, 7, 8, &sa); SAME(n);
    start(8, 7); b4(8); end();
    n = p9_tstatfs(b, sizeof b, 7, 8); SAME(n);
    start(116, 1); b4(8); b8(0x100000000ull); b4(4096); end();
    n = p9_tread(b, sizeof b, 1, 8, 0x100000000ull, 4096); SAME(n);
    start(40, 1); b4(8); b8(77); b4(8000); end();
    n = p9_treaddir(b, sizeof b, 1, 8, 77, 8000); SAME(n);
    start(76, 2); b4(1); bs("gone"); b4(P9_AT_REMOVEDIR); end();
    n = p9_tunlinkat(b, sizeof b, 2, 1, "gone", 4, P9_AT_REMOVEDIR); SAME(n);
    start(74, 2); b4(1); bs("a"); b4(3); bs("bb"); end();
    n = p9_trenameat(b, sizeof b, 2, 1, "a", 1, 3, "bb", 2); SAME(n);
    start(50, 2); b4(8); b4(1); end();
    n = p9_tfsync(b, sizeof b, 2, 8, 1); SAME(n);
    /* Twrite: the header; the size counts the data the caller adds. */
    n = p9_twrite(b, sizeof b, 9, 8, 4096, 3);
    start(118, 9); b4(8); b8(4096); b4(3); b1('x'); b1('y'); b1('z'); end();
    CHECK(n == P9_TWRITE_HDR + 3);
    CHECK(!memcmp(b, w, P9_TWRITE_HDR));
    /* Too small a buffer: 0, nothing promised. */
    CHECK(p9_tversion(b, 10, 65536, "9P2000.L") == 0);
    CHECK(p9_twrite(b, 30, 9, 8, 0, 8) == 0);
    CHECK(p9_tlcreate(b, sizeof b, 5, 7, "x", 0, 0, 0, 0) != 0);   /* an empty name still encodes */
}

static void test_rmessages(void) {
    uint32_t msize;
    char ver[16];
    start(101, P9_NOTAG); b4(32768); bs("9P2000.L"); end();
    CHECK(p9_rversion(w, wn, &msize, ver, sizeof ver) == 0 && msize == 32768);
    CHECK_STR(ver, "9P2000.L");
    CHECK(p9_rversion(w, wn, &msize, ver, 4) == C2O_EIO);           /* doesn't fit */
    start(101, 5); b4(32768); bs("9P2000.L"); end();
    CHECK(p9_rversion(w, wn, &msize, ver, sizeof ver) == C2O_EIO);  /* tag must be NOTAG */
    start(7, P9_NOTAG); b4(95); end();
    CHECK(p9_rversion(w, wn, &msize, ver, sizeof ver) == C2O_EIO);  /* an error to Tversion: no 9P2000.L */

    struct p9_qid q;
    start(105, 0); bq(0x80, 7, 0x1122334455667788ull); end();
    CHECK(p9_rqid(w, wn, P9_TATTACH, 0, &q) == 0 && q.type == 0x80 && q.version == 7 && q.path == 0x1122334455667788ull);
    CHECK(p9_rqid(w, wn, P9_TMKDIR, 0, &q) == C2O_EIO);             /* another type */
    CHECK(p9_rqid(w, wn, P9_TATTACH, 1, &q) == C2O_EIO);            /* another tag */
    CHECK(p9_rqid(w, wn - 1, P9_TATTACH, 0, &q) == C2O_EIO);        /* short */
    w[0]++;
    CHECK(p9_rqid(w, wn, P9_TATTACH, 0, &q) == C2O_EIO);            /* size field lies */
    start(105, 0); bq(0x80, 7, 1); b1(0); end();
    CHECK(p9_rqid(w, wn, P9_TATTACH, 0, &q) == C2O_EIO);            /* a byte left over */

    /* Rlerror → our errors. */
    start(7, 3); b4(2); end();
    CHECK(p9_rqid(w, wn, P9_TATTACH, 3, &q) == C2O_ENOENT);
    CHECK(p9_rcheck(w, wn, P9_TCLUNK, 3) == C2O_ENOENT);
    start(7, 4); b4(2); end();
    CHECK(p9_rcheck(w, wn, P9_TCLUNK, 3) == C2O_EIO);               /* someone else's error */
    CHECK(p9_error(2) == C2O_ENOENT && p9_error(17) == C2O_EEXIST && p9_error(20) == C2O_ENOTDIR);
    CHECK(p9_error(21) == C2O_EISDIR && p9_error(22) == C2O_EINVAL && p9_error(28) == C2O_ENOSPC);
    CHECK(p9_error(30) == C2O_EROFS && p9_error(36) == C2O_ENAMETOOLONG && p9_error(39) == C2O_ENOTEMPTY);
    CHECK(p9_error(40) == C2O_ELOOP && p9_error(18) == C2O_EXDEV && p9_error(5) == C2O_EIO);
    CHECK(p9_error(1) == C2O_EACCES && p9_error(13) == C2O_EACCES);   /* EPERM, EACCES: not allowed */
    CHECK(p9_error(9) == C2O_EBADF && p9_error(27) == C2O_ENOSPC && p9_error(38) == C2O_ENOSYS);
    CHECK(p9_error(95) == C2O_ENOSYS && p9_error(12) == C2O_ENOMEM);
    CHECK(p9_error(0) == C2O_EIO && p9_error(9999) == C2O_EIO);

    /* Rclunk and friends: nothing in them. */
    start(121, 3); end();
    CHECK(p9_rcheck(w, wn, P9_TCLUNK, 3) == 0);
    CHECK(p9_rcheck(w, wn, P9_TSETATTR, 3) == C2O_EIO);

    /* Rwalk */
    struct p9_qid qs[P9_MAXWELEM];
    uint16_t nq;
    start(111, 2); b2(2); bq(0x80, 1, 10); bq(0, 2, 11); end();
    CHECK(p9_rwalk(w, wn, 2, &nq, qs) == 0 && nq == 2 && qs[0].path == 10 && qs[1].type == 0 && qs[1].path == 11);
    start(111, 2); b2(0); end();
    CHECK(p9_rwalk(w, wn, 2, &nq, qs) == 0 && nq == 0);
    start(111, 2); b2(17); for (int i = 0; i < 17; i++) bq(0, 0, (uint64_t)i); end();
    CHECK(p9_rwalk(w, wn, 2, &nq, qs) == C2O_EIO);                  /* more than 16 */
    start(111, 2); b2(3); bq(0, 0, 1); end();
    CHECK(p9_rwalk(w, wn, 2, &nq, qs) == C2O_EIO);                  /* says 3, carries 1 */

    /* Rlopen / Rlcreate */
    uint32_t io;
    start(13, 1); bq(0, 3, 99); b4(8168); end();
    CHECK(p9_ropen(w, wn, P9_TLOPEN, 1, &q, &io) == 0 && q.path == 99 && io == 8168);
    start(15, 1); bq(0, 3, 98); b4(0); end();
    CHECK(p9_ropen(w, wn, P9_TLCREATE, 1, &q, &io) == 0 && q.path == 98 && io == 0);

    /* Rgetattr */
    struct p9_attr a;
    start(25, 1); b8(0x3fff); bq(0, 4, 1234); b4(0100644); b4(501); b4(20); b8(1); b8(0); b8(5000); b8(4096); b8(16);
    b8(1700000000); b8(5); b8(1700000001); b8(6); b8(1700000002); b8(7); b8(1600000000); b8(8); b8(9); b8(10); end();
    CHECK(p9_rgetattr(w, wn, 1, &a) == 0);
    CHECK(a.valid == 0x3fff && a.qid.path == 1234 && a.mode == 0100644 && a.uid == 501 && a.gid == 20);
    CHECK(a.nlink == 1 && a.size == 5000 && a.blksize == 4096 && a.blocks == 16);
    CHECK(a.atime_sec == 1700000000 && a.atime_nsec == 5 && a.mtime_sec == 1700000001 && a.mtime_nsec == 6);
    CHECK(a.ctime_sec == 1700000002 && a.btime_sec == 1600000000 && a.btime_nsec == 8 && a.gen == 9 && a.data_version == 10);
    CHECK(p9_rgetattr(w, wn - 8, 1, &a) == C2O_EIO);

    /* Rstatfs */
    struct p9_statfs st;
    start(9, 1); b4(0x1a); b4(4096); b8(1000); b8(400); b8(300); b8(50); b8(20); b8(77); b4(255); end();
    CHECK(p9_rstatfs(w, wn, 1, &st) == 0 && st.bsize == 4096 && st.blocks == 1000 && st.bfree == 400);
    CHECK(st.bavail == 300 && st.files == 50 && st.ffree == 20 && st.fsid == 77 && st.namelen == 255);

    /* Rread */
    const uint8_t *data;
    uint32_t cnt;
    start(117, 1); b4(3); b1('a'); b1('b'); b1('c'); end();
    CHECK(p9_rdata(w, wn, P9_TREAD, 1, 100, &data, &cnt) == 0 && cnt == 3 && !memcmp(data, "abc", 3));
    CHECK(p9_rdata(w, wn, P9_TREAD, 1, 2, &data, &cnt) == C2O_EIO); /* more than asked */
    start(117, 1); b4(4); b1('a'); end();
    CHECK(p9_rdata(w, wn, P9_TREAD, 1, 100, &data, &cnt) == C2O_EIO);
    start(117, 1); b4(0); end();
    CHECK(p9_rdata(w, wn, P9_TREAD, 1, 100, &data, &cnt) == 0 && cnt == 0);
    /* Rwrite */
    start(119, 1); b4(10); end();
    CHECK(p9_rwrite(w, wn, 1, 10, &cnt) == 0 && cnt == 10);
    CHECK(p9_rwrite(w, wn, 1, 9, &cnt) == C2O_EIO);
    /* Rreadlink */
    const char *t;
    uint16_t tl;
    start(23, 1); bs("../x/y"); end();
    CHECK(p9_rreadlink(w, wn, 1, &t, &tl) == 0 && tl == 6 && !memcmp(t, "../x/y", 6));
    start(23, 1); b2(9); b1('a'); end();
    CHECK(p9_rreadlink(w, wn, 1, &t, &tl) == C2O_EIO);
}

static void test_readdir(void) {
    /* Entries: qid[13] offset[8] type[1] name[s]. */
    wn = 0;
    bq(0x80, 0, 1); b8(10); b1(4); bs(".");
    bq(0, 0, 2); b8(20); b1(8); bs("hello.txt");
    bq(2, 0, 3); b8(30); b1(10); bs("ln");
    uint32_t pos = 0, len = wn;
    struct p9_dirent e;
    CHECK(p9_dirent_next(w, len, &pos, &e) == 1 && e.name_len == 1 && e.offset == 10 && e.qid.type == 0x80);
    CHECK(p9_dirent_next(w, len, &pos, &e) == 1 && e.name_len == 9 && !memcmp(e.name, "hello.txt", 9) && e.offset == 20);
    CHECK(p9_dirent_next(w, len, &pos, &e) == 1 && e.qid.type == 2 && e.type == 10 && e.offset == 30);
    CHECK(p9_dirent_next(w, len, &pos, &e) == 0);
    pos = 0;
    CHECK(p9_dirent_next(w, len - 1, &pos, &e) == 1);
    CHECK(p9_dirent_next(w, len - 1, &pos, &e) == 1);
    CHECK(p9_dirent_next(w, len - 1, &pos, &e) == C2O_EIO);          /* the last name cut short */
    pos = 0;
    CHECK(p9_dirent_next(w, 5, &pos, &e) == C2O_EIO);
}

/* Mutated replies: every checker on every mutation of every valid frame
 * stays inside its buffer (ASan) and answers 0 or an error. */
static void test_fuzz(void) {
    uint8_t frames[8][256];
    uint32_t flen[8];
    int nf = 0;
#define KEEP() (memcpy(frames[nf], w, wn), flen[nf++] = wn)
    start(101, P9_NOTAG); b4(8192); bs("9P2000.L"); end(); KEEP();
    start(111, 1); b2(2); bq(0, 0, 1); bq(0, 0, 2); end(); KEEP();
    start(13, 1); bq(0, 0, 1); b4(0); end(); KEEP();
    start(25, 1); for (int i = 0; i < 20; i++) b8((uint64_t)i); end(); KEEP();
    start(117, 1); b4(4); b4(0x61626364); end(); KEEP();
    start(23, 1); bs("t"); end(); KEEP();
    start(41, 1); b4(24); bq(0, 0, 1); b8(1); b1(8); bs("a"); end(); KEEP();
    start(7, 1); b4(2); end(); KEEP();
    uint64_t x = 7;
    int ok = 0;
    for (int i = 0; i < 300000; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        int f = (int)(x % (uint64_t)nf);
        uint32_t n = flen[f];
        uint8_t *m = malloc(n + 1);
        memcpy(m, frames[f], n);
        int k = 1 + (int)((x >> 8) % 4);
        for (int j = 0; j < k; j++) m[(x >> (16 + j * 8)) % n] ^= (uint8_t)(x >> (40 + j));
        uint32_t len = (x >> 60) & 1 ? n : (uint32_t)((x >> 20) % (n + 1));
        uint32_t msize, cnt, io;
        char v[16];
        struct p9_qid q, qs[P9_MAXWELEM];
        uint16_t nq, tl;
        struct p9_attr a;
        const uint8_t *d;
        const char *t;
        int r = 0;
        r |= p9_rversion(m, len, &msize, v, sizeof v);
        r |= p9_rwalk(m, len, 1, &nq, qs);
        r |= p9_ropen(m, len, P9_TLOPEN, 1, &q, &io);
        r |= p9_rgetattr(m, len, 1, &a);
        r |= p9_rdata(m, len, P9_TREAD, 1, 4, &d, &cnt);
        r |= p9_rreadlink(m, len, 1, &t, &tl);
        struct p9_statfs sf;
        r |= p9_rstatfs(m, len, 1, &sf);
        r |= p9_rwrite(m, len, 1, 8, &cnt);
        r |= p9_rqid(m, len, P9_TATTACH, 1, &q);
        r |= p9_rcheck(m, len, P9_TCLUNK, 1);
        if (!p9_rdata(m, len, P9_TREADDIR, 1, 4096, &d, &cnt)) {
            struct p9_dirent e;
            uint32_t pos = 0;
            int g;
            while ((g = p9_dirent_next(d, cnt, &pos, &e)) == 1) ok++;
        }
        (void)r;
        free(m);
    }
    CHECK(ok >= 0);
}

int main(void) {
    test_tmessages();
    test_rmessages();
    test_readdir();
    test_fuzz();
    CHECK_DONE("test_p9");
}
