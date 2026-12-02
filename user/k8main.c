/* K8: the program the k8test personality starts through its interpreter
 * (tests/boot/packs/k8test_mod.c has the contract). A static PIE speaking
 * svc #0x7C, number in x16, carry-flag errors. Our own code.
 *   k8main basic      every check; exits 0xC0000005 (status 5)
 *   k8main exec       execx /bin/hello (a native program) after a count
 *   k8main badexec    a failed execx keeps the program and its data
 *   k8main fault      a null read: killed, the exit hook still runs
 *   k8main stack      touches the reserved, uncommitted part of its stack
 *   k8main sleep      sleeps 400 ms (the module stays busy), exits 7
 *   k8main unknown    an unknown call: killed with -130
 *   k8main reenter    arms its thread_exit hook to kill it again; exits 0x55 */
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"

struct { uint64_t x[8], x18, sp; } k8start;   /* filled by k8crt0.S */

void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *a = d;
    const unsigned char *b = s;
    while (n--) *a++ = *b++;
    return d;
}
static size_t len(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

static long carry_flag;
static long k8x(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x16 __asm__("x16") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    long c;
    __asm__ volatile("svc #0x7C\n cset %6, cs"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "=r"(c)
                     : "r"(x16)
                     : "memory", "cc");
    carry_flag = c;
    return x0;
}
static long k8(long nr, long a0, long a1, long a2, long a3) { return k8x(nr, a0, a1, a2, a3, 0, 0); }

static void out(const char *s) { k8(100 + SYS_WRITE, 1, (long)s, (long)len(s), 0); }
static void num(long v) {
    char b[24];
    int n = 0;
    unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
    do { b[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    char o[26];
    int k = 0;
    if (v < 0) o[k++] = '-';
    while (n) o[k++] = b[--n];
    o[k] = 0;
    out(o);
}
static __attribute__((noreturn)) void fail(const char *what, long got) {
    out("c2o: user: k8main: FAIL ");
    out(what);
    out(" (");
    num(got);
    out(")\n");
    k8(2, 1, 0, 0, 0);
    for (;;) {}
}

static const char *const table[] = { "one", "two" };   /* relocated pointers */
static volatile int ix[2] = { 0, 1 };                   /* read them for real */

static uint64_t tpidrro(void) { uint64_t v; __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(v)); return v; }
static uint64_t x18(void) { uint64_t v; __asm__ volatile("mov %0, x18" : "=r"(v)); return v; }

static void basic(int argc, char **argv) {
    char **envp = (char **)k8start.x[4];
    long pid = k8(3, 0, 0, 0, 0);
    if (!envp[0] || !eq(envp[0], "K8=1") || envp[1]) fail("envp", 0);
    if (!eq((const char *)k8start.x[7], "k8=hello")) fail("extra string", 0);
    if (k8start.x[1] && !eq((const char *)k8start.x[1], "STARTUP:hello")) fail("start-up page", 0);
    if (!k8start.x[1] && argc == 2) fail("no start-up page", 0);
    if (k8start.x[5] < USER_MIN || (k8start.x[5] & 0xffff)) fail("main slide", (long)k8start.x[5]);
    if (k8start.x[6] != 0x20000000) fail("interpreter slide at the hint", (long)k8start.x[6]);
    if (k8start.x18 != 0x18181818ull + (uint64_t)pid) fail("x18 from thread_start", (long)k8start.x18);
    if (k8start.sp >= USER_STACK_TOP || k8start.sp < USER_STACK_TOP - 0x10000 || (k8start.sp & 15))
        fail("sp in the committed stack", (long)k8start.sp);
    if (!eq(table[ix[0]], "one") || !eq(table[ix[1]], "two")) fail("relocated table", 0);
    if (!eq(argv[0], "k8main")) fail("argv", 0);
    out("c2o: user: k8main: registers, stack and start-up block as the personality built them\n");

    /* Errors in the carry flag with this personality's numbers. */
    if (k8(100 + SYS_WRITE, 99, (long)"x", 1, 0) != 9 || !carry_flag) fail("write(99): carry and 9", carry_flag);
    if (k8(100 + SYS_WRITE, 1, (long)"", 0, 0) != 0 || carry_flag) fail("write ok: carry clear", carry_flag);
    if (k8(100 + SYS_OPEN, (long)"/nope", 5, C2O_O_READ, 0) != 2 || !carry_flag) fail("open: ENOENT", carry_flag);
    if (k8(100 + SYS_STAT, (long)"/bin", 4, 8, 0) != 14 || !carry_flag) fail("stat to a bad pointer", carry_flag);
    out("c2o: user: k8main: errors come back as carry + errno\n");

    /* Private data per process, kept across calls. */
    if (k8(4, 0, 0, 0, 0) != 1 || k8(4, 0, 0, 0, 0) != 2) fail("per-process count", 0);
    /* TPIDRRO_EL0 = the CPU number (retry if we moved in between). */
    int same = 0;
    for (int i = 0; i < 100 && !same; i++) {
        uint64_t a = tpidrro();
        long cpu = k8(6, 0, 0, 0, 0);
        same = a == tpidrro() && (long)a == cpu;
    }
    if (!same) fail("tpidrro_el0 = cpu", (long)tpidrro());
    /* x18 survives calls and yields. */
    for (int i = 0; i < 20; i++) k8(100 + SYS_YIELD, 0, 0, 0, 0);
    if (x18() != 0x18181818ull + (uint64_t)pid) fail("x18 kept", (long)x18());
    /* A dispatcher that sets forbidden SPSR bits: only C gets through. */
    if (k8(9, 0, 0, 0, 0) != 9 || !carry_flag) fail("evil call", carry_flag);
    long t0 = k8(100 + SYS_CLOCK_MS, 0, 0, 0, 0);
    while (k8(100 + SYS_CLOCK_MS, 0, 0, 0, 0) - t0 < 50) k8(100 + SYS_YIELD, 0, 0, 0, 0);
    out("c2o: user: k8main: count, tpidrro = cpu, x18 and the spsr rule ok\n");

    /* Part b through the service table, Windows-style: reserve 1 MiB at 64
     * KiB granularity, commit 64 KiB of it with a guard page under it,
     * query, decommit. */
    long r = k8x(11, 0, 0x100000, 0, C2O_MAP_RESERVE, -1, 0);
    if (carry_flag || (r & 0xffff)) fail("reserve", r);
    struct c2o_vminfo q;
    if (k8(12, r + 0x1000, (long)&q, 0, 0) || q.kind != C2O_VM_RESERVED || q.start != (uint64_t)r || q.end != (uint64_t)r + 0x100000)
        fail("query reserved", (long)q.kind);
    long top = r + 0xf0000;
    if (k8x(11, top, 0x10000, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0) != top) fail("commit", 0);
    if (k8x(11, top - 0x1000, 0x1000, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON | C2O_MAP_FIXED | C2O_MAP_GUARD, -1, 0) != top - 0x1000)
        fail("guard page", 0);
    *(volatile long *)(top + 8) = 5;
    /* Touch the guard: it clears and moves down a page (a stack growing). */
    *(volatile long *)(top - 0x1000) = 6;
    if (k8(12, top - 0x2000, (long)&q, 0, 0) || q.kind != C2O_VM_ANON || !q.guard || q.start != (uint64_t)top - 0x2000)
        fail("guard moved down", (long)q.start);
    if (k8(12, top - 0x1000, (long)&q, 0, 0) || q.guard) fail("touched guard cleared", 0);
    if (k8(13, top, 0x10000, C2O_PROT_READ | C2O_PROT_WRITE | C2O_PROT_EXEC, 0) != 104 || !carry_flag)
        fail("W+X refused (EINVAL: carry + 104)", carry_flag);
    if (k8x(11, top, 0x10000, 0, C2O_MAP_FIXED | C2O_MAP_RESERVE, -1, 0) != top) fail("decommit", 0);
    if (k8(12, top, (long)&q, 0, 0) || q.kind != C2O_VM_RESERVED) fail("decommitted", (long)q.kind);
    if (k8(14, r, 0x100000, 0, 0) || k8(12, r, (long)&q, 0, 0) || q.kind != C2O_VM_FREE) fail("release", 0);
    out("c2o: user: k8main: reserve, commit, guard page growth, query, decommit through the services\n");
}

long k8main(void) {
    int argc = (int)k8start.x[2];
    char **argv = (char **)k8start.x[3];
    if (argc < 2) fail("argc", argc);
    const char *mode = argv[1];
    if (eq(mode, "basic")) {
        basic(argc, argv);
        return 0xC0000005;
    }
    if (eq(mode, "exec")) {
        k8(4, 0, 0, 0, 0);
        static const char args[] = "hello";
        struct c2o_spawnx r = { (uint64_t)"/bin/hello", 10, (uint64_t)args, sizeof args, 0, 0, 0, 0, 0 };
        k8(100 + SYS_EXECX, (long)&r, 0, 0, 0);
        fail("execx", carry_flag);
    }
    if (eq(mode, "badexec")) {
        k8(4, 0, 0, 0, 0);
        struct c2o_spawnx r = { (uint64_t)"/bin/none", 9, 0, 0, 0, 0, 0, 0, 0 };
        if (k8(100 + SYS_EXECX, (long)&r, 0, 0, 0) != 2 || !carry_flag) fail("failed execx", carry_flag);
        if (k8(4, 0, 0, 0, 0) != 2) fail("data kept after a failed exec", 0);
        out("c2o: user: k8main: a failed exec kept the program\n");
        return 0x101;
    }
    if (eq(mode, "fault")) {
        k8(4, 0, 0, 0, 0);
        return *(volatile long *)8;
    }
    if (eq(mode, "stack")) {
        volatile char *p = (volatile char *)(USER_STACK_TOP - 0x10000 - 16);
        return *p;
    }
    if (eq(mode, "sleep")) {
        k8(100 + SYS_SLEEP_MS, 400, 0, 0, 0);
        return 7;
    }
    if (eq(mode, "unknown")) k8(77, 0, 0, 0, 0);
    if (eq(mode, "reenter")) {
        k8(4, 0, 0, 0, 0);
        k8(10, 0, 0, 0, 0);
        return 0x55;
    }
    fail("mode", 0);
}
