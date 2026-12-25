/* Host tests for the Darwin system call layer (packs/mac/darwin_sys.c,
 * Mac track M1): the cases macOS showed us (tests/fixtures/mac/src/
 * errors.S checks the same ones on C2O), the errno table, and 200,000
 * random frames checked against the convention: which call ran with which
 * arguments, carry and x0/x1 on return, and every other register and
 * SPSR bit untouched. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "darwin_sys.h"

/* ---- fakes ---- */
static struct {
    int calls, which;            /* 1 write, 2 getpid, 3 exit, 4 kill, 5 bsd, 6 set_tsd, 7 get_tsd, 8 abstime, 9 timebase */
    int64_t fd;
    uint64_t buf, len, x16;
    int code;
    uint32_t nr;
    long ret;                    /* what write returns */
} fk;

static long f_write(int64_t fd, uint64_t buf, uint64_t len) {
    fk.calls++; fk.which = 1; fk.fd = fd; fk.buf = buf; fk.len = len;
    return fk.ret;
}
static long f_getpid(void) { fk.calls++; fk.which = 2; return 42; }
static void f_exit(uint32_t value) { fk.calls++; fk.which = 3; fk.code = (int)value; }
static void f_kill(uint32_t nr, uint64_t x16) { fk.calls++; fk.which = 4; fk.nr = nr; fk.x16 = x16; }
static uint64_t bsd_a[6], tsd_value;
static long f_bsd(uint32_t nr, const uint64_t *a) {
    fk.calls++; fk.which = 5; fk.nr = nr;
    for (int i = 0; i < 6; i++) bsd_a[i] = a[i];
    return fk.ret;
}
static void f_set_tsd(uint64_t v) { fk.calls++; fk.which = 6; tsd_value = v; }
static uint64_t f_get_tsd(void) { fk.calls++; fk.which = 7; return tsd_value; }
static uint64_t f_abstime(void) { fk.calls++; fk.which = 8; return 0x123456789ull; }
static uint64_t f_timebase(uint64_t info) { fk.calls++; fk.which = 9; fk.buf = info; return KERN_SUCCESS; }
static const struct darwin_ops ops = { f_write, f_getpid, f_exit, f_kill, darwin_result,
                                       f_bsd, f_set_tsd, f_get_tsd, f_abstime, f_timebase };

static void reset(long ret) { memset(&fk, 0, sizeof fk); fk.ret = ret; }

static struct trap_frame frame(uint64_t x16, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    struct trap_frame f;
    memset(&f, 0, sizeof f);
    for (int i = 0; i < 31; i++) f.x[i] = 0x100 + (uint64_t)i;
    f.x[0] = a0; f.x[1] = a1; f.x[2] = a2; f.x[3] = a3; f.x[16] = x16;
    f.sp_el0 = 0x7fff0000; f.elr = 0x100000400; f.esr = 0x56000080;
    return f;
}
static int carry(const struct trap_frame *f) { return (f->spsr & DARWIN_SPSR_C) != 0; }

static void test_cases(void) {
    struct trap_frame f;
    /* write: success clears a carry that was set */
    reset(5);
    f = frame(DARWIN_SYS_WRITE, 1, 0x1000, 5, 0);
    f.spsr = DARWIN_SPSR_C | 0x40000000;           /* C and Z set before */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 1 && fk.fd == 1 && fk.buf == 0x1000 && fk.len == 5);
    CHECK(!carry(&f) && f.x[0] == 5 && f.x[1] == 0 && (f.spsr & 0x40000000));
    /* write to a bad fd: carry, EBADF 9, x1 = 0 */
    reset(C2O_EBADF);
    f = frame(DARWIN_SYS_WRITE, 99, 0x55, 1, 0);
    darwin_syscall(&f, &ops);
    CHECK(carry(&f) && f.x[0] == 9 && f.x[1] == 0);
    /* EFAULT 14 */
    reset(C2O_EFAULT);
    f = frame(DARWIN_SYS_WRITE, 1, 0x10, 4, 0);
    darwin_syscall(&f, &ops);
    CHECK(carry(&f) && f.x[0] == 14);
    /* fd is a 32-bit int: 0x1_0000_0001 is fd 1, 0xffffffff is -1 */
    reset(1);
    f = frame(DARWIN_SYS_WRITE, 0x100000001ull, 0x1000, 1, 0);
    darwin_syscall(&f, &ops);
    CHECK(fk.fd == 1);
    reset(C2O_EBADF);
    f = frame(DARWIN_SYS_WRITE, 0xffffffffull, 0x1000, 1, 0);
    darwin_syscall(&f, &ops);
    CHECK(fk.fd == -1 && carry(&f) && f.x[0] == 9);
    /* a length over INT_MAX is EINVAL, without calling write */
    reset(0);
    f = frame(DARWIN_SYS_WRITE, 1, 0x1000, 0x80000000ull, 0);
    darwin_syscall(&f, &ops);
    CHECK(fk.calls == 0 && carry(&f) && f.x[0] == DARWIN_EINVAL);
    /* getpid, through every spelling of 20 */
    static const uint64_t pids[] = { 20, 0x100000014ull, 0x10014, 0xffffffff00000014ull };
    for (int i = 0; i < 4; i++) {
        reset(0);
        f = frame(pids[i], 7, 7, 0, 0);
        f.spsr = DARWIN_SPSR_C;
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 2 && f.x[0] == 42 && f.x[1] == 0 && !carry(&f));
    }
    /* indirect: x16 = 0, number in x0, arguments from x1 */
    reset(0);
    f = frame(0, DARWIN_SYS_GETPID, 7, 0, 0);
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 2 && f.x[0] == 42);
    reset(3);
    f = frame(0, DARWIN_SYS_WRITE, 1, 0x2000, 3);
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 1 && fk.fd == 1 && fk.buf == 0x2000 && fk.len == 3 && f.x[0] == 3);
    reset(0);
    f = frame(0, 0x10000 + DARWIN_SYS_GETPID, 0, 0, 0);    /* x0's low 16 bits too */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 2);
    /* exit: the whole 32-bit value (the kernel makes the status its low 8 bits) */
    reset(0);
    f = frame(DARWIN_SYS_EXIT, 0xfff12345678ull, 0, 0, 0);
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 3 && fk.code == 0x12345678);
    /* unknown BSD numbers are killed, with the number and the raw x16 */
    static const uint64_t unknown[] = { 9999, 2, 0xffff, 0x7fffffff, 0x1000270full, 7, 338, 501, 152 };
    for (int i = 0; i < 9; i++) {
        reset(0);
        f = frame(unknown[i], 0, 0, 0, 0);
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 4 && fk.nr == (uint32_t)(unknown[i] & 0xffff) && fk.x16 == unknown[i]);
    }
    reset(0);
    f = frame(0, 0, 0, 0, 0);                    /* indirect of indirect */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 4 && fk.nr == 0);
    /* M2: the platform call sets and reads the TSD base; other ops kill. */
    reset(0);
    f = frame(0x80000000ull, 0xabc0, 0x11, 0x22, DARWIN_PLAT_SET_TSD);
    struct trap_frame was = f;
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 6 && tsd_value == 0xabc0 && memcmp(&was, &f, sizeof f) == 0);
    reset(0);
    f = frame(0xffffffff80000000ull, 0, 0x11, 0x22, DARWIN_PLAT_GET_TSD);   /* upper bits ignored */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 7 && f.x[0] == 0xabc0 && f.x[1] == 0x11 && !carry(&f));
    static const uint64_t badops[] = { 0, 1, 4, 0x100000002ull };
    for (int i = 0; i < 4; i++) {
        reset(0);
        f = frame(0x80000000ull, 0, 0, 0, badops[i]);
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 4 && fk.nr == 0x80000000u);
    }
    /* M2: Mach traps -3 (nanoseconds) and -89 (timebase into x0's struct). */
    reset(0);
    f = frame((uint64_t)-3, 0x55, 0x66, 0, 0);
    f.spsr = DARWIN_SPSR_C;
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 8 && f.x[0] == 0x123456789ull && f.x[1] == 0x66 && carry(&f));
    reset(0);
    f = frame(0xffffffa7ull, 0x7000, 0x66, 0, 0);                     /* -89 in the low 32 bits */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 9 && fk.buf == 0x7000 && f.x[0] == KERN_SUCCESS && f.x[1] == 0x66);
    /* M2: the new BSD calls go to bsd() with their six arguments, direct and indirect. */
    static const uint32_t m2[] = { 3, 5, 6, 73, 74, 153, 197, 199, 274, 327, 339, 500 };
    for (int i = 0; i < 12; i++) {
        reset(m2[i]);
        f = frame(m2[i], 10, 11, 12, 13);
        f.x[4] = 14; f.x[5] = 15; f.x[6] = 16;
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 5 && fk.nr == m2[i] && bsd_a[0] == 10 && bsd_a[5] == 15);
        CHECK(!carry(&f) && f.x[0] == m2[i] && f.x[1] == 0);
        reset(C2O_ENOENT);
        f = frame(0, m2[i], 11, 12, 13);
        f.x[4] = 14; f.x[5] = 15; f.x[6] = 16;
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 5 && fk.nr == m2[i] && bsd_a[0] == 11 && bsd_a[5] == 16);
        CHECK(carry(&f) && f.x[0] == DARWIN_ENOENT && f.x[1] == 0);
    }
    /* Mach traps we don't have: x0 = KERN_INVALID_ARGUMENT, nothing else changes */
    static const uint64_t traps[] = { (uint64_t)-31, (uint64_t)-2, 0xffffffffull, 0x80000001ull, 0x1ffffffe1ull };
    for (int i = 0; i < 5; i++) {
        reset(0);
        f = frame(traps[i], 0, 0x77, 0, 0);
        f.spsr = DARWIN_SPSR_C;
        struct trap_frame before = f;
        darwin_syscall(&f, &ops);
        CHECK(fk.calls == 0 && f.x[0] == KERN_INVALID_ARGUMENT);
        before.x[0] = KERN_INVALID_ARGUMENT;
        CHECK(memcmp(&before, &f, sizeof f) == 0);
    }
}

/* darwin_result alone: x0 and bit 29 only. */
static void test_result(void) {
    for (long r = -30; r <= 30; r++) {
        struct trap_frame f = frame(0, 0x77, 0x88, 0, 0), before;
        f.spsr = r & 1 ? DARWIN_SPSR_C | 0x3c0 : 0x80000000ull;
        before = f;
        darwin_result(&f, r);
        CHECK(f.x[0] == (r < 0 ? (uint64_t)darwin_errno(r) : (uint64_t)r));
        CHECK(carry(&f) == (r < 0));
        CHECK((f.spsr & ~DARWIN_SPSR_C) == (before.spsr & ~DARWIN_SPSR_C));
        before.x[0] = f.x[0];
        before.spsr = f.spsr;
        CHECK(memcmp(&before, &f, sizeof f) == 0);
    }
}

static void test_errno(void) {
    static const struct { long c2o; int darwin; } map[] = {
        { C2O_ENOSYS, 78 }, { C2O_EFAULT, 14 }, { C2O_EBADF, 9 }, { C2O_EINVAL, 22 }, { C2O_ENOENT, 2 },
        { C2O_ECHILD, 10 }, { C2O_ENOMEM, 12 }, { C2O_ENOEXEC, 8 }, { C2O_ENOTDIR, 20 }, { C2O_EISDIR, 21 },
        { C2O_EEXIST, 17 }, { C2O_ENOTEMPTY, 66 }, { C2O_ENAMETOOLONG, 63 }, { C2O_EMFILE, 24 },
        { C2O_EBUSY, 16 }, { C2O_E2BIG, 7 }, { C2O_ENOSPC, 28 }, { C2O_EROFS, 30 }, { C2O_EBADPACK, 79 },
        { C2O_ESIG, 80 }, { C2O_ESTALE, 70 },
        { C2O_EMSGSIZE, 40 }, { C2O_EADDRINUSE, 48 }, { C2O_EADDRNOTAVAIL, 49 }, { C2O_ENETUNREACH, 51 },
        { C2O_EHOSTUNREACH, 65 }, { C2O_ECONNREFUSED, 61 }, { C2O_EDESTADDRREQ, 39 }, { C2O_ENETDOWN, 50 },
        { C2O_ENODEV, 6 }, { C2O_ENOTSOCK, 38 }, { C2O_EAFNOSUPPORT, 47 }, { C2O_EPROTONOSUPPORT, 43 },
        { C2O_ENOTCONN, 57 }, { C2O_EPROTO, 100 }, { C2O_EINPROGRESS, 36 }, { C2O_EALREADY, 37 },
        { C2O_EISCONN, 56 }, { C2O_ECONNRESET, 54 }, { C2O_ETIMEDOUT, 60 }, { C2O_EPIPE, 32 },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) CHECK(darwin_errno(map[i].c2o) == map[i].darwin);
    /* anything else (a future error) is EIO, never 0 or negative */
    CHECK(darwin_errno(-22) == DARWIN_EIO);
    CHECK(darwin_errno(-1000) == DARWIN_EIO);
    CHECK(darwin_errno(-0x7fffffffl) == DARWIN_EIO);
    for (long e = -200; e < 0; e++) CHECK(darwin_errno(e) > 0 && darwin_errno(e) <= 107);
}

/* ---- random frames against the convention ---- */
static uint64_t rng = 0x243f6a8885a308d3ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static uint64_t pick(void) {
    static const uint64_t vals[] = { 0, 1, 2, 3, 4, 5, 20, 197, 274, 500, 9999, 0xffff, 0x10000, 0x80000000ull,
                                     0xffffffffull, 0x100000014ull, (uint64_t)-31, (uint64_t)-3, (uint64_t)-89,
                                     0x7fffffff, 0x80000014ull };
    switch (next() % 3) {
    case 0: return vals[next() % (sizeof vals / sizeof vals[0])];
    case 1: return next() & 0xffff;
    default: return next();
    }
}

static void fuzz(long iters) {
    static const long rets[] = { 0, 5, 42, C2O_EBADF, C2O_EFAULT, C2O_ENOSPC, -22, -1000 };
    long bad = 0;
    for (long it = 0; it < iters; it++) {
        long ret = rets[next() % (sizeof rets / sizeof rets[0])];
        reset(ret);
        struct trap_frame f = frame(pick(), pick(), pick(), pick(), pick());
        for (int i = 4; i < 31; i++) if (i != 16) f.x[i] = next();
        f.spsr = next() & 0xf00003c0ull;          /* NZCV and DAIF */
        struct trap_frame before = f;
        darwin_syscall(&f, &ops);
        uint32_t lo = (uint32_t)before.x[16];
        int32_t t = (int32_t)lo;
        int ok = 1;
        /* x2-x30, sp, elr, esr never change */
        for (int i = 2; i < 31; i++) ok &= f.x[i] == before.x[i];
        ok &= f.sp_el0 == before.sp_el0 && f.elr == before.elr && f.esr == before.esr && f.far == before.far;
        ok &= (f.spsr & ~DARWIN_SPSR_C) == (before.spsr & ~DARWIN_SPSR_C);
        if (t == DARWIN_PLATFORM) {
            uint64_t op = before.x[3];
            ok &= f.x[1] == before.x[1] && f.spsr == before.spsr;
            if (op == DARWIN_PLAT_SET_TSD) ok &= fk.which == 6 && tsd_value == before.x[0] && f.x[0] == before.x[0];
            else if (op == DARWIN_PLAT_GET_TSD) ok &= fk.which == 7 && f.x[0] == tsd_value;
            else ok &= fk.which == 4;
        } else if (t < 0) {
            uint64_t want = t == DARWIN_TRAP_ABSTIME ? 0x123456789ull : t == DARWIN_TRAP_TIMEBASE ? KERN_SUCCESS
                                                                                                  : KERN_INVALID_ARGUMENT;
            ok &= f.x[0] == want && f.x[1] == before.x[1] && f.spsr == before.spsr;
            ok &= (t == DARWIN_TRAP_ABSTIME || t == DARWIN_TRAP_TIMEBASE) ? fk.calls == 1 : fk.calls == 0;
        } else {
            uint32_t nr = lo & 0xffff;
            const uint64_t *a = &before.x[0];
            if (nr == 0) { nr = (uint32_t)(before.x[0] & 0xffff); a = &before.x[1]; }
            if (nr == DARWIN_SYS_EXIT) {
                ok &= fk.which == 3 && fk.code == (int)(uint32_t)a[0];
            } else if (nr == DARWIN_SYS_GETPID) {
                ok &= fk.which == 2 && f.x[0] == 42 && f.x[1] == 0 && !carry(&f);
            } else if (nr == DARWIN_SYS_WRITE) {
                if (a[2] > 0x7fffffff) {
                    ok &= fk.calls == 0 && carry(&f) && f.x[0] == DARWIN_EINVAL && f.x[1] == 0;
                } else {
                    ok &= fk.which == 1 && fk.fd == (int64_t)(int32_t)a[0] && fk.buf == a[1] && fk.len == a[2];
                    if (ret >= 0) ok &= !carry(&f) && f.x[0] == (uint64_t)ret && f.x[1] == 0;
                    else ok &= carry(&f) && f.x[0] == (uint64_t)darwin_errno(ret) && f.x[1] == 0;
                }
            } else if (darwin_bsd_known(nr)) {
                ok &= fk.which == 5 && fk.nr == nr && f.x[1] == 0;
                for (int i = 0; i < 6; i++) ok &= bsd_a[i] == a[i];
                if (ret >= 0) ok &= !carry(&f) && f.x[0] == (uint64_t)ret;
                else ok &= carry(&f) && f.x[0] == (uint64_t)darwin_errno(ret);
            } else {
                ok &= fk.which == 4 && fk.nr == nr && fk.x16 == before.x[16];
            }
        }
        if (!ok && bad++ < 5) fprintf(stderr, "fuzz %ld: x16=0x%llx x0=0x%llx breaks the convention\n", it,
                                      (unsigned long long)before.x[16], (unsigned long long)before.x[0]);
    }
    check_count++;
    if (bad) check_failures++;
    printf("test_macho_darwin: %ld random frames, %ld broke the convention\n", iters, bad);
}

/* ---- M2 translations ---- */
static void test_open_flags(void) {
    unsigned c = 0;
    CHECK(darwin_open_flags(0, &c) == 0 && c == C2O_O_READ);
    CHECK(darwin_open_flags(1, &c) == 0 && c == C2O_O_WRITE);
    CHECK(darwin_open_flags(2, &c) == 0 && c == (C2O_O_READ | C2O_O_WRITE));
    CHECK(darwin_open_flags(3, &c) == C2O_EINVAL);
    CHECK(darwin_open_flags(0x100, &c) == 0 && c == (C2O_O_READ | C2O_O_NOFOLLOW));
    /* the mode a program asks for, less what others could write (022, until C2O has a umask) */
    CHECK(darwin_new_mode(0600) == (C2O_MODE_SET | 0600) && darwin_new_mode(0) == C2O_MODE_SET);
    CHECK(darwin_new_mode(0666) == (C2O_MODE_SET | 0644) && darwin_new_mode(0777) == (C2O_MODE_SET | 0755));
    CHECK(darwin_new_mode(0106755) == (C2O_MODE_SET | 0755));
    CHECK(darwin_open_flags(0x601, &c) == 0 && c == (C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC));
    CHECK(darwin_open_flags(0xa09, &c) == 0 && c == (C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL | C2O_O_APPEND));
    CHECK(darwin_open_flags(0x1000000 | 0x4, &c) == 0 && c == C2O_O_READ);   /* CLOEXEC, NONBLOCK: no effect */
    for (uint32_t i = 0; i < 100000; i++) {
        uint32_t d = (uint32_t)next();
        int r = darwin_open_flags(d, &c);
        CHECK(r == ((d & 3) == 3 ? C2O_EINVAL : 0));
        if (!r) CHECK(((c & C2O_O_CREATE) != 0) == ((d & 0x200) != 0) && ((c & C2O_O_APPEND) != 0) == ((d & 8) != 0));
    }
}

static void test_mmap_args(void) {
    struct darwin_map m;
    /* anonymous, private: length rounded to 16 KiB, fd and offset ignored */
    CHECK(darwin_mmap_args(0, 1, 3, 0x1002, 7, 0x123, &m) == 0);
    CHECK(m.len == 0x4000 && m.prot == (C2O_PROT_READ | C2O_PROT_WRITE) && m.flags == C2O_MAP_ANON && m.fd == -1 && m.off == 0);
    CHECK(darwin_mmap_args(0x123456, 0x4001, 1, 0x1002, -1, 0, &m) == 0 && m.addr == 0x120000 && m.len == 0x8000);
    CHECK(darwin_mmap_args(0x200000, 0x4000, 5, 0x1012, -1, 0, &m) == 0 && m.addr == 0x200000 &&
          m.flags == (C2O_MAP_ANON | C2O_MAP_FIXED) && m.prot == (C2O_PROT_READ | C2O_PROT_EXEC));
    CHECK(darwin_mmap_args(0x201000, 0x4000, 1, 0x1012, -1, 0, &m) == C2O_EINVAL);     /* fixed, not 16 KiB aligned */
    CHECK(darwin_mmap_args(0, 0, 1, 0x1002, -1, 0, &m) == C2O_EINVAL);
    CHECK(darwin_mmap_args(0, ~0ull, 1, 0x1002, -1, 0, &m) == C2O_EINVAL);
    CHECK(darwin_mmap_args(0, ~0ull - 0x3fff, 1, 0x1002, -1, 0, &m) == 0);              /* rounds exactly to the top */
    CHECK(darwin_mmap_args(0, 0x4000, 8, 0x1002, -1, 0, &m) == C2O_EINVAL);             /* unknown prot */
    CHECK(darwin_mmap_args(0, 0x4000, 1, 0x1003, -1, 0, &m) == C2O_EINVAL);             /* shared and private */
    CHECK(darwin_mmap_args(0, 0x4000, 7, 0x1802, -1, 0, &m) == DARWIN_ERR_NOTSUP);      /* MAP_JIT */
    CHECK(darwin_mmap_args(0, 0x4000, 1, 0x1002 | 0x20000, -1, 0, &m) == C2O_EINVAL);   /* unknown flag */
    CHECK(darwin_mmap_args(0, 0x4000, 1, 0x1042, -1, 0, &m) == 0);                     /* NORESERVE */
    /* files */
    CHECK(darwin_mmap_args(0, 0x5000, 1, 0x2, 3, 0x8000, &m) == 0 && m.fd == 3 && m.off == 0x8000 && m.flags == 0 &&
          m.len == 0x8000);
    CHECK(darwin_mmap_args(0, 0x5000, 1, 0x2, -1, 0, &m) == C2O_EBADF);
    CHECK(darwin_mmap_args(0, 0x5000, 1, 0x2, 3, 0x800, &m) == C2O_EINVAL);
    CHECK(darwin_mmap_args(0, 0x5000, 1, 0x1, 3, 0, &m) == 0);                          /* shared, read-only */
    CHECK(darwin_mmap_args(0, 0x5000, 3, 0x1, 3, 0, &m) == DARWIN_ERR_NOTSUP);         /* shared, writable */
    CHECK(darwin_mmap_args(0, 0x5000, 3, 0x0, 3, 0, &m) == DARWIN_ERR_NOTSUP);         /* neither: shared */
    CHECK(darwin_errno(DARWIN_ERR_NOTSUP) == DARWIN_ENOTSUP);
    CHECK(darwin_errno(DARWIN_ERR_IO) == DARWIN_EIO);
    uint64_t len;
    CHECK(darwin_range(0x4000, 1, &len) == 0 && len == 0x4000);
    CHECK(darwin_range(0x4000, 0, &len) == 0 && len == 0);
    CHECK(darwin_range(0x1000, 0x4000, &len) == C2O_EINVAL);
    CHECK(darwin_range(0x4000, ~0ull, &len) == C2O_EINVAL);
    unsigned p;
    CHECK(darwin_prot(7, &p) == 0 && p == (C2O_PROT_READ | C2O_PROT_WRITE | C2O_PROT_EXEC));
    CHECK(darwin_prot(0, &p) == 0 && p == 0);
    CHECK(darwin_prot(0x10, &p) == C2O_EINVAL);
}

static uint64_t g64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }
static void test_stat_sysctl_time(void) {
    struct c2o_stat st = { C2O_T_FILE, 2, 1000, 77 };
    uint8_t out[DARWIN_STAT_SIZE];
    memset(out, 0xee, sizeof out);
    darwin_stat(&st, out);
    CHECK((out[4] | out[5] << 8) == 0100644 && (out[6] | out[7] << 8) == 2);
    CHECK(g64(out + 8) == 77 && g64(out + 96) == 1000 && g64(out + 104) == 2 && (out[112] | out[113] << 8) == 4096);
    CHECK(out[143] == 0 && out[120] == 0);
    st.type = C2O_T_DIR; darwin_stat(&st, out); CHECK((out[4] | out[5] << 8) == 040755);
    st.type = C2O_T_DEV; darwin_stat(&st, out); CHECK((out[4] | out[5] << 8) == 020666);
    st.nlink = 0x12345; darwin_stat(&st, out); CHECK((out[6] | out[7] << 8) == 0xffff);
    uint64_t n = 0;
    const void *v = darwin_sysctl("hw.pagesize", 11, &n);
    CHECK(v && n == 8 && *(const uint64_t *)v == 16384);
    CHECK(!darwin_sysctl("hw.pagesize", 10, &n) && !darwin_sysctl("hw.pagesizex", 12, &n));
    CHECK(!darwin_sysctl("hw.ncpu", 7, &n) && !darwin_sysctl("", 0, &n));
    CHECK(darwin_ns(62500000, 62500000) == 1000000000ull);
    CHECK(darwin_ns(1, 24000000) == 41);
    CHECK(darwin_ns(~0ull, 24000000) > 768000000000000000ull);
    CHECK(darwin_ns(5, 0) == 0);
    for (int i = 0; i < 100000; i++) {
        uint64_t f = 1000000 + next() % 2000000000ull, c = next() >> (next() % 64);
        unsigned __int128 exact = (unsigned __int128)c * 1000000000u / f;
        CHECK(darwin_ns(c, f) == (uint64_t)exact);
    }
}

int main(void) {
    test_cases();
    test_open_flags();
    test_mmap_args();
    test_stat_sysctl_time();
    test_result();
    test_errno();
    fuzz(200000);
    CHECK_DONE("test_macho_darwin");
}
