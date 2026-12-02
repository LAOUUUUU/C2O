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
    int calls, which;            /* 1 write, 2 getpid, 3 exit, 4 kill */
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
static const struct darwin_ops ops = { f_write, f_getpid, f_exit, f_kill, darwin_result };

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
    static const uint64_t unknown[] = { 9999, 2, 0xffff, 0x7fffffff, 0x1000270full };
    for (int i = 0; i < 5; i++) {
        reset(0);
        f = frame(unknown[i], 0, 0, 0, 0);
        darwin_syscall(&f, &ops);
        CHECK(fk.which == 4 && fk.nr == (uint32_t)(unknown[i] & 0xffff) && fk.x16 == unknown[i]);
    }
    reset(0);
    f = frame(0, 0, 0, 0, 0);                    /* indirect of indirect */
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 4 && fk.nr == 0);
    /* the platform call isn't in M1 */
    reset(0);
    f = frame(0x80000000ull, 0, 0, 0, 2);
    darwin_syscall(&f, &ops);
    CHECK(fk.which == 4);
    /* Mach traps: x0 = KERN_INVALID_ARGUMENT, nothing else changes */
    static const uint64_t traps[] = { (uint64_t)-31, (uint64_t)-3, 0xffffffffull, 0x80000001ull, 0x1ffffffe1ull };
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
    static const uint64_t vals[] = { 0, 1, 4, 20, 9999, 0xffff, 0x10000, 0x80000000ull, 0xffffffffull,
                                     0x100000014ull, (uint64_t)-31, (uint64_t)-3, 0x7fffffff, 0x80000014ull };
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
        /* x2-x30 (except for nothing), sp, elr, esr never change */
        for (int i = 2; i < 31; i++) ok &= f.x[i] == before.x[i];
        ok &= f.sp_el0 == before.sp_el0 && f.elr == before.elr && f.esr == before.esr && f.far == before.far;
        ok &= (f.spsr & ~DARWIN_SPSR_C) == (before.spsr & ~DARWIN_SPSR_C);
        if (t == DARWIN_PLATFORM) {
            ok &= fk.which == 4;
        } else if (t < 0) {
            ok &= fk.calls == 0 && f.x[0] == KERN_INVALID_ARGUMENT && f.x[1] == before.x[1] && f.spsr == before.spsr;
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

int main(void) {
    test_cases();
    test_result();
    test_errno();
    fuzz(200000);
    CHECK_DONE("test_macho_darwin");
}
