/* libSystem v0 host tests: printf.c (formatting, snprintf family, fortify
 * variants). Our own code.
 *
 * Our c2o_snprintf is compared byte for byte with the host's snprintf: a
 * hand-written table, then randomized differential tests (random bit
 * patterns, subnormals, huge and tiny values, exact ties, every precision,
 * flags and widths; random integers through every integer conversion;
 * truncation at random buffer sizes). Parts where the host's output is
 * known to differ from macOS (%a, %p with NULL, odd formats) only run on
 * macOS, where the host library is the reference. */
#include <errno.h>
#include <math.h>
#include <wchar.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "ls.h"

#if defined(__clang__)
#pragma clang diagnostic ignored "-Wformat"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#pragma clang diagnostic ignored "-Wformat-security"
#pragma clang diagnostic ignored "-Wformat-extra-args"
#pragma clang diagnostic ignored "-Wformat-invalid-specifier"
#pragma clang diagnostic ignored "-Wformat-insufficient-args"
#else
#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"
#endif

int c2o_snprintf(char *, size_t, const char *, ...);
int c2o_vsnprintf(char *, size_t, const char *, va_list);
int c2o_sprintf(char *, const char *, ...);
int c2o_vsprintf(char *, const char *, va_list);
int c2o_asprintf(char **, const char *, ...);
int c2o_vasprintf(char **, const char *, va_list);
int c2o___sprintf_chk(char *, int, size_t, const char *, ...);
int c2o___snprintf_chk(char *, size_t, int, size_t, const char *, ...);
int c2o___vsprintf_chk(char *, int, size_t, const char *, va_list);
int c2o___vsnprintf_chk(char *, size_t, int, size_t, const char *, va_list);

#ifdef __APPLE__
#define ON_MAC 1
#else
#define ON_MAC 0
#endif

static uint64_t rs = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return rs;
}
static unsigned rn(unsigned n) { return (unsigned)(rnd() % n); }

static int mismatches;
static void report(const char *fmt, const char *want, int rw, const char *got, int rg) {
    mismatches++;
    if (mismatches <= 20)
        fprintf(stderr, "MISMATCH fmt=\"%s\"\n  want (%d) \"%s\"\n  got  (%d) \"%s\"\n", fmt, rw, want, rg, got);
}

/* One comparison: host snprintf against ours. */
#define T(...) do { \
    static char a_[8192], b_[8192]; \
    int ra_ = snprintf(a_, sizeof a_, __VA_ARGS__); \
    int rb_ = c2o_snprintf(b_, sizeof b_, __VA_ARGS__); \
    check_count++; \
    if (ra_ != rb_ || strcmp(a_, b_)) { check_failures++; report(#__VA_ARGS__, a_, ra_, b_, rb_); } \
} while (0)

/* Same, with a format built at run time. */
#define TF(fmtstr, ...) do { \
    static char a_[8192], b_[8192]; \
    int ra_ = snprintf(a_, sizeof a_, fmtstr, __VA_ARGS__); \
    int rb_ = c2o_snprintf(b_, sizeof b_, fmtstr, __VA_ARGS__); \
    check_count++; \
    if (ra_ != rb_ || strcmp(a_, b_)) { check_failures++; report(fmtstr, a_, ra_, b_, rb_); } \
} while (0)

static int vwrap_host(char *s, size_t n, const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int r = vsnprintf(s, n, f, ap);
    va_end(ap);
    return r;
}
static int vwrap_ours(char *s, size_t n, const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int r = c2o_vsnprintf(s, n, f, ap);
    va_end(ap);
    return r;
}

static double from_bits(uint64_t u) {
    double d;
    memcpy(&d, &u, 8);
    return d;
}

static void table(void) {
    /* integers */
    T("%d|%5d|%-5d|%05d|%+d|% d|%.5d|%8.5d|%-8.5d|%08.5d", 42, 42, 42, 42, 42, 42, 42, 42, 42, 42);
    T("%d|%i|%u|%o|%x|%X", -17, -17, 17u, 17u, 255u, 255u);
    T("%.0d|%5.0d|%+.0d|%#.0o|%#o|%#x|%#X|%#.0x", 0, 0, 0, 0, 0, 0, 0, 0);
    T("%#x|%#X|%#o|%#.3o|%#.3x|%#08x|%-#8x|", 255, 255, 8, 8, 1, 255, 255);
    T("%hhd|%hd|%hhu|%hu|%hx|%hho|%hhx", 300, 70000, -1, 70000, 70000, 300, 300);
    T("%hhd|%hd", -129, -32769);
    T("%ld|%lld|%jd|%zd|%td|%qd", -1L, -1LL, (intmax_t)-1, (ssize_t)-5, (ptrdiff_t)-5, (long long)-5);
    T("%lu|%llu|%ju|%zu|%tu|%qu", -1L, -1LL, (uintmax_t)-1, (size_t)-1, (size_t)-1, (unsigned long long)-1);
    T("%lx|%llX|%jo|%zx|%tx|%qx", 255L, 255LL, (uintmax_t)8, (size_t)255, (size_t)255, (unsigned long long)255);
    T("%d|%d", 2147483647, (int)-2147483647 - 1);
    T("%lld|%lld", 9223372036854775807LL, (long long)(-9223372036854775807LL - 1));
    T("%llu|%llx|%llo", 18446744073709551615ULL, 18446744073709551615ULL, 18446744073709551615ULL);
    T("%+i|% i|%+5d|%-+5d|% 5d|", 5, 5, 5, 5, 5);
    T("%5.3d|%-5.3d|%+5.3d|%.3d|%.3u|%.3x|%+.3d", 5, 5, 5, -5, 5, 5, 5);
    T("%05d|%05u|%0+5d|%0 5d|%-05d|%05.1d", -5, 5, 5, 5, 5, 5);
    T("%*d|%-*d|%*d|", 5, 1, 5, 1, -5, 1);
    T("%.*d|%.*d|%*.*f|%.*f|", 3, 1, -3, 1, 10, 2, 3.14159, -1, 3.14159);
    T("%'d|%'.2f", 1234567, 1234.5);
    /* chars and strings */
    T("%c|%5c|%-5c|%05c|", 65, 65, 65, 'x');
    T("%c", 256 + 65);
    T("%s|%10s|%-10s|%.3s|%10.3s|%-10.3s|%.0s|%.2s|", "hello", "hello", "hello", "hello", "abcdef", "abcdef", "abc", "abc");
    T("%05s|%-05s|%+s|% s|%#s|", "ab", "ab", "a", "a", "a");
    T("%s", "");
    T("%5s|%-5s|", "", "");
    T("%%|%5%|%-5%|%05%|");
    T("a%%b%%c|%d%%", 5);
    /* %n */
    {
        int n1 = -1, n2 = -1;
        signed char n3 = -1;
        short n4 = -1;
        long long n5 = -1;
        char a[64], b[64];
        /* %n only from read-only formats (macOS's rule): these literals are
         * registered as such, as init.c does for loaded images */
        static const char F1[] = "ab%ncd%n", F2[] = "abc%hhn|%hn|%lln", F3[] = "abcdefgh%n";
        __ls_add_readonly((uintptr_t)F1, (uintptr_t)F1 + sizeof F1);
        __ls_add_readonly((uintptr_t)F2, (uintptr_t)F2 + sizeof F2);
        __ls_add_readonly((uintptr_t)F3, (uintptr_t)F3 + sizeof F3);
        int ra = snprintf(a, sizeof a, F1, &n1, &n2);
        int na1 = n1, na2 = n2;
        n1 = n2 = -1;
        int rb = c2o_snprintf(b, sizeof b, F1, &n1, &n2);
        CHECK(ra == rb && na1 == n1 && na2 == n2 && !strcmp(a, b));
        c2o_snprintf(b, sizeof b, F2, &n3, &n4, &n5);
        CHECK(n3 == 3 && n4 == 4 && n5 == 5);
        /* %n counts what the format produced, even past a short buffer */
        char tiny[4];
        n1 = -1;
        c2o_snprintf(tiny, sizeof tiny, F3, &n1);
        CHECK(n1 == 8);
        /* a format built at run time: the process stops (status 134) */
        int pfd[2];
        CHECK(pipe(pfd) == 0);
        pid_t pid = fork();
        if (pid == 0) {
            dup2(pfd[1], 2);
            char w[16];
            strcpy(w, "ab%n");
            c2o_snprintf(b, sizeof b, w, &n1);
            _exit(0);
        }
        close(pfd[1]);
        char why[128] = { 0 };
        size_t got = 0;
        ssize_t k;
        while (got < sizeof why - 1 && (k = read(pfd[0], why + got, sizeof why - 1 - got)) > 0) got += (size_t)k;
        close(pfd[0]);
        int wst = 0;
        waitpid(pid, &wst, 0);
        CHECK(WIFEXITED(wst) && WEXITSTATUS(wst) == 134);
        CHECK_STR(why, "libSystem: %n in a writable format string\n");
    }
    /* pointers: only the shape is checked against glibc, exactly on macOS */
    {
        char b[64];
        c2o_snprintf(b, sizeof b, "%p|%10p|%-10p|", (void *)0x1234, (void *)0x1234, (void *)0x1234);
        CHECK_STR(b, "0x1234|    0x1234|0x1234    |");
        c2o_snprintf(b, sizeof b, "%p", (void *)0);
        CHECK_STR(b, "0x0");
        c2o_snprintf(b, sizeof b, "%.5p|%010p|%#p|%+p|% p|", (void *)255, (void *)255, (void *)255, (void *)255, (void *)255);
        CHECK_STR(b, "0x000ff|0x000000ff|0xff|0xff|0xff|");
        c2o_snprintf(b, sizeof b, "%.0p|%012p|%-#12p|", (void *)0, (void *)0, (void *)255);
        CHECK_STR(b, "0x|0x0000000000|0xff        |");
        c2o_snprintf(b, sizeof b, "%s|%.3s|%8s|%-8s|", (char *)0, (char *)0, (char *)0, (char *)0);
        CHECK_STR(b, "(null)|(nu|  (null)|(null)  |");
    }
    /* floats: %f %e %g */
    T("%f|%e|%g|%E|%G|%F", 1.5, 1.5, 1.5, 1.5, 1.5, 1.5);
    T("%.0f|%.0f|%.0f|%.0f|%.0f", 0.5, 1.5, 2.5, 3.5, -0.5);
    T("%.2f|%.2f|%.1f|%.1f|%.1f", 0.125, 0.375, 0.25, 0.35, 0.05);
    T("%.0e|%.0e|%.0e|%.1e|%.1e", 2.5, 3.5, 0.5, 1.25, 1.35);
    T("%#.0f|%#.0e|%#.0g|%#g|%#g|%#e|%#.3g|%#.10g", 3.0, 3.0, 3.0, 1.0, 100000.0, 1.0, 1.0, 3.14);
    T("%g|%g|%g|%g|%g|%g|%g", 100000.0, 1000000.0, 0.0001, 0.00001, 123456789.0, 0.000123456, 1e100);
    T("%g|%g|%g|%g|%g", 99999.95, 999999.5, 9.9999995, 0.0, -0.0);
    T("%.0g|%#.0g|%.1g|%.2g|%.3g|%.3g", 123.0, 123.0, 0.95, 0.995, 9999.5, 999.5);
    T("%G|%G|%G", 1e-10, 1e-5, 1e20);
    T("%.40f", 0.1);
    T("%.20e", 0.1);
    T("%.30g", 0.1);
    T("%.17g|%.16g|%.15g", 0.1, 0.1, 0.1);
    T("%.3f|%.3f|%.0f", 2.0005, 1.0005, 1e15 + 0.5);
    T("%f|%f", 1e22, 1.5e300);
    T("%f|%e", 5e-324, 5e-324);
    T("%f|%e|%g", 1.7976931348623157e308, 1.7976931348623157e308, 1.7976931348623157e308);
    T("%.1100f", 5e-324);
    T("%.1100f", 1.7976931348623157e308);
    T("%.1074f", 2.2250738585072014e-308);
    T("%.800e", 0.1);
    T("%.100g", 5e-324);
    T("%e|%e|%.0e|%+e|%010e|%E", 0.0, -0.0, 0.0, 1.0, -1.0, 12345.678);
    T("%010.2e|%-12.2e|%012.3f|%12.3f|%+012.3f|% 012.3f|", 1e5, 1e5, -3.14159, -3.14159, 3.14159, 3.14159);
    T("%+g|%+.0e|%+f|% f", 0.0, -0.0, 1.0, 1.0);
    T("%10.3f|%-10.3f|%+10.3f|%010.3f|", 3.14159, 3.14159, 3.14159, 3.14159);
    T("%f|%f|%f", 1e-7, 123456.7890123, -987654321.123456789);
    T("%.3f|%.3f|%.3f|%.3f", 0.0004, 0.0005, 0.0006, 0.9995);
    T("%.0f|%.0f|%.0f", 0.4, 0.6, 999999999999999.5);
    T("%Lf|%Lg|%Le", (long double)1.5, (long double)1e300, (long double)0.1);
    T("%hf|%lf|%lg|%lE|%jf", 1.0, 1.0, 1.5, 1.5, 1.5);
    /* inf and nan */
    T("%f|%e|%g|%F|%E|%G", HUGE_VAL, HUGE_VAL, HUGE_VAL, HUGE_VAL, HUGE_VAL, HUGE_VAL);
    T("%f|%f|%+f|% f|%+f", -HUGE_VAL, from_bits(0x7ff8000000000000ull), HUGE_VAL, HUGE_VAL, from_bits(0x7ff8000000000000ull));
    T("%010f|%-8f|%010.3f|%#g|%8.2e|", HUGE_VAL, from_bits(0x7ff8000000000000ull), -HUGE_VAL, from_bits(0x7ff8000000000000ull), HUGE_VAL);
    T("%f|%F|%+f|% f", from_bits(0xfff8000000000000ull), from_bits(0xfff8000000000000ull), from_bits(0xfff8000000000000ull), from_bits(0xfff8000000000000ull));
    T("%f|%f", from_bits(0x7ff0000000000001ull), from_bits(0xffffffffffffffffull));
    /* bad and odd formats */
    {
        char b[64];
        int r = c2o_snprintf(b, sizeof b, "abc%");
        CHECK(r == 3 && !strcmp(b, "abc"));
        r = c2o_snprintf(b, sizeof b, "%y|%Z|");
        CHECK(r == 4 && !strcmp(b, "y|Z|"));
        r = c2o_snprintf(b, sizeof b, "%D|%U|%O", 1L, 2L, 8L);
        CHECK(!strcmp(b, "1|2|10"));
        errno = 0;
        *c2o___error() = 0;
        r = c2o_snprintf(b, sizeof b, "%2147483648d|", 1);
        CHECK(r == -1 && *c2o___error() == LS_EOVERFLOW);
        r = c2o_snprintf(b, sizeof b, "%2147483647d|", 1);
        CHECK(r == -1 && *c2o___error() == LS_EOVERFLOW);
        *c2o___error() = 0;
        r = c2o_snprintf(b, sizeof b, "%lc|", (int)0x20ac);
        CHECK(r == -1 && *c2o___error() == 92);
        r = c2o_snprintf(b, sizeof b, "%lc|%5lc|%C|", 65, 66, 67);
        CHECK(r == 10 && !strcmp(b, "A|    B|C|"));
        r = c2o_snprintf(b, sizeof b, "%ls|%.2ls|%6ls|%-6ls|%S", (int32_t[]){ 'a', 'b', 'c', 0 }, (int32_t[]){ 'a', 'b', 'c', 0 },
                         (int32_t[]){ 'x', 0 }, (int32_t[]){ 'x', 0 }, (int32_t[]){ 'y', 0 });
        CHECK(!strcmp(b, "abc|ab|     x|x     |y"));
        r = c2o_snprintf(b, sizeof b, "%ls|", (int32_t *)0);
        CHECK(r == 7 && !strcmp(b, "(null)|"));
        *c2o___error() = 0;
        r = c2o_snprintf(b, sizeof b, "%ls|", (int32_t[]){ 'a', 0x20ac, 0 });
        CHECK(r == -1 && *c2o___error() == 92);
        /* a NUL byte from %c is output and counted */
        r = c2o_snprintf(b, sizeof b, "a%cb", 0);
        CHECK(r == 3 && b[0] == 'a' && b[1] == 0 && b[2] == 'b' && b[3] == 0);
        r = c2o_snprintf(b, sizeof b, "%5c|", 0);
        CHECK(r == 6 && b[4] == 0 && b[5] == '|');
    }
    /* positional */
    T("%1$d %2$d %1$d", 1, 2);
    T("%2$s %1$s", "a", "b");
    T("%1$*2$d|", 7, 5);
    T("%2$.*1$f", 3, 3.14159);
    T("%3$d %1$d %2$s %1$d", 1, "x", 3);
    T("%1$s %1$s %2$f", "x", 2.5);
    T("%1$d %d", 1, 2);
    T("%d %1$d %d", 1, 2, 3);
    T("%d %d %1$d %d", 1, 2, 3);
    T("%1$d %d %d", 1, 2, 3);
    T("cost $5 %d", 7);
    T("%1$lld %2$hhd %3$c %4$.2f %5$p", 5LL, 300, 'x', 2.5, (void *)0x10);
    {
        char b[64];
        *c2o___error() = 0;
        int r = c2o_snprintf(b, sizeof b, "%0$d", 1);
        CHECK(r == -1 && *c2o___error() == LS_EINVAL);
        *c2o___error() = 0;
        r = c2o_snprintf(b, sizeof b, "%65$d", 1);
        CHECK(r == -1 && *c2o___error() == LS_EINVAL);
    }
    /* snprintf return values */
    {
        char b[16];
        CHECK(c2o_snprintf(b, 0, "hello") == 5);
        CHECK(c2o_snprintf(NULL, 0, "hello %d", 5) == 7);
        memset(b, 'X', sizeof b);
        CHECK(c2o_snprintf(b, 1, "hello") == 5 && b[0] == 0 && b[1] == 'X');
        memset(b, 'X', sizeof b);
        CHECK(c2o_snprintf(b, 4, "hello") == 5 && !strcmp(b, "hel") && b[4] == 'X');
        CHECK(c2o_snprintf(b, sizeof b, "%s", "") == 0 && b[0] == 0);
    }
    /* vsnprintf wrappers */
    {
        char a[64], b[64];
        int ra = vwrap_host(a, sizeof a, "%d %s %.3f %c %lld", 5, "x", 2.5, 'q', 7LL);
        int rb = vwrap_ours(b, sizeof b, "%d %s %.3f %c %lld", 5, "x", 2.5, 'q', 7LL);
        CHECK(ra == rb && !strcmp(a, b));
    }
}

#if ON_MAC
static void table_mac(void) {
    T("%a|%a|%a|%a|%a|%A", 1.0, 0.0, -0.0, 0.1, 3.0, 255.5);
    T("%a|%a|%a|%a", 5e-324, 2.2250738585072014e-308, 1.7976931348623157e308, 1.5e-310);
    T("%.0a|%.0a|%.0a|%.0a|%.0a|%.0a|%.0a", 1.5, 2.5, 1.0, 1.75, 0.75, 0.5, 3.5);
    T("%.1a|%.1a|%.1a|%.1a|%.1a|%.1a", 1.96875, 1.03125, 1.09375, 1.984375, 1.99, 5e-324);
    T("%.2a|%.3a|%#a|%#.0a|%.0a|%.3a|%.20a", 1.0, 0.1, 1.0, 1.0, 0.0, 0.0, 1.0);
    T("%20a|%-20a|%020a|%+a|% a|%.2a|%#a", 1.0, 1.0, -1.0, 1.0, 1.0, -0.0, 0.0);
    T("%a|%A|%a|%.1a|%.0a", HUGE_VAL, -HUGE_VAL, from_bits(0x7ff8000000000000ull), 1e-320, 1e-320);
    T("%.0a|%.0a|%.0a|%.0a", 1.5000001, 1.4999, 1.9999, -1.5);
    T("%La", (long double)1.0);
    /* %g in the e style keeps the zeros after an exact tie that went down (a macOS quirk) */
    T("%g|%g|%g|%g|%g", 1797405.0, 1700005.0, 1000005.0, 1700015.0, 1999995.0);
    T("%.3g|%.3g|%.3g|%.3g|%.3g|%.3g", 1.005e10, 1.095e10, 1.0049e10, 100500.0, 1005.0, 2005.0);
    T("%.4g|%.4g|%.2g|%.2g|%#g", 10005.0, 1000.5, 1250.0, 1050.0, 1797405.0);
    T("%.14g|%.14g|%.15g|%.15g|%.3g|%.3g", 100000000000005.0, 100000000000015.0, 1000000000000005.0, 5644084973315205.0, 1.005e14, 1.005e15);
    T("%.0p|%.0p|%010p|%#p", (void *)0, (void *)1, (void *)255, (void *)255);
    T("%p|%p|%20p|%-20p|", (void *)0, (void *)0x7fff12345678, (void *)0, (void *)16);
    T("%s|%.3s|%.10s|%8s|", (char *)0, (char *)0, (char *)0, (char *)0);
    T("%y|%Z|%");
    T("%5");
    T("abc%");
    T("%hhhd", 1);
    T("%.f|", 2.5);
    T("%lc|%ls|%.2ls|%5lc|%C|%S|", (wint_t)65, L"abc", L"abc", (wint_t)66, (wint_t)67, L"hi");
    T("%lc|%ls|", (wint_t)0x80, L"\x80");
}
#endif

/* ---- random differential tests ---- */
static const char flagchars[] = "-+ #0";

static void build_fmt(char *f, char conv, int allow_flags) {
    char *p = f;
    *p++ = '%';
    if (allow_flags) {
        for (int i = 0; i < 5; i++)
            if (rn(4) == 0) *p++ = flagchars[i];
        if (rn(3) == 0) p += sprintf(p, "%u", rn(70));
        if (rn(3) != 0) p += sprintf(p, ".%u", rn(61));
    }
    *p++ = conv;
    *p = 0;
}

static double nice_double(void) {
    switch (rn(8)) {
    case 0: return (double)(int)(rn(2000001) - 1000000) / (double)(1u << rn(12));          /* exact ties */
    case 1: return (double)(rn(100000)) * 0.001;                                           /* decimal-looking */
    case 2: return from_bits(((uint64_t)(1023 + (int)rn(200) - 100) << 52) | (rnd() & 0x000fffffffffffffull));
    case 3: return (double)(int64_t)rnd() / 1024.0;
    case 4: return 0.5 + (double)rn(20) + (rn(2) ? 0.0 : 0.25);                            /* %.0f ties */
    case 5: return from_bits(rnd() & 0x800fffffffffffffull);                               /* subnormals and zero */
    case 6: return from_bits((rnd() & 0x800fffffffffffffull) | ((uint64_t)(1023 + (int)rn(120) - 60) << 52));
    default: return (double)rn(1000) * 1e15 + (double)rn(1000);
    }
}

static void random_floats(long count) {
    static const char convs[] = "feEgGF";
    for (long it = 0; it < count; it++) {
        double d = rn(2) ? from_bits(rnd()) : nice_double();
        int a_ok = ON_MAC;
        char conv = convs[rn(6)];
        if (a_ok && rn(4) == 0) conv = rn(2) ? 'a' : 'A';
        char f[64];
        build_fmt(f, conv, 1);
        TF(f, d);
    }
}

static void random_big_precision(long count) {
    static char a[4096], b[4096];
    for (long it = 0; it < count; it++) {
        double d = rn(2) ? from_bits(rnd() & 0x7fffffffffffffffull) : nice_double();
        if (d != d || d - d != 0) continue;
        char f[32];
        int prec = (int)rn(1200);
        char conv = "feg"[rn(3)];
        snprintf(f, sizeof f, "%%.%d%c", prec, conv);
        int ra = snprintf(a, sizeof a, f, d), rb = c2o_snprintf(b, sizeof b, f, d);
        check_count++;
        if (ra != rb || strcmp(a, b)) {
            check_failures++;
            report(f, a, ra, b, rb);
        }
    }
}

static void random_ints(long count) {
    static const char *mods[] = { "", "hh", "h", "l", "ll", "j", "z", "t", "q" };
    static const char convs[] = "diuoxX";
    for (long it = 0; it < count; it++) {
        char f[64], *p = f;
        int m = (int)rn(9);
        char conv = convs[rn(6)];
        *p++ = '%';
        for (int i = 0; i < 5; i++)
            if (rn(4) == 0) *p++ = flagchars[i];
        if (rn(3) == 0) p += sprintf(p, "%u", rn(30));
        if (rn(3) == 0) p += sprintf(p, ".%u", rn(25));
        p += sprintf(p, "%s%c", mods[m], conv);
        uint64_t v = rnd();
        switch (rn(4)) {
        case 0: v &= 0xff; break;
        case 1: v &= 0xffffffff; break;
        case 2: v = 0; break;
        default: break;
        }
        if (rn(5) == 0) v = (uint64_t)-(int64_t)(v & 0xffff);
        if (m <= 2) { TF(f, (int)v); }
        else { TF(f, (long long)v); }
    }
}

/* Truncation: every buffer size, canary bytes after the buffer. */
static void random_truncation(long count) {
    static const char *fmts[] = { "%s|%d|%5.2f", "hello world %x", "%10s", "%-12d|", "%e", "%.20f", "", "%c%c%c", "%s", "%g|%g" };
    for (long it = 0; it < count; it++) {
        char a[80], b[80];
        size_t n = rn(40);
        memset(a, 0xAA, sizeof a);
        memset(b, 0xAA, sizeof b);
        int k = (int)rn(10), ra, rb;
        double d = nice_double();
        int iv = (int)rnd();
        switch (k) {
        case 0: ra = snprintf(a, n, fmts[k], "abc", iv, d); rb = c2o_snprintf(b, n, fmts[k], "abc", iv, d); break;
        case 1: ra = snprintf(a, n, fmts[k], iv, 0); rb = c2o_snprintf(b, n, fmts[k], iv, 0); break;
        case 2: ra = snprintf(a, n, fmts[k], "abc"); rb = c2o_snprintf(b, n, fmts[k], "abc"); break;
        case 3: ra = snprintf(a, n, fmts[k], iv); rb = c2o_snprintf(b, n, fmts[k], iv); break;
        case 4: case 5: ra = snprintf(a, n, fmts[k], d); rb = c2o_snprintf(b, n, fmts[k], d); break;
        case 6: ra = snprintf(a, n, "%s", ""); rb = c2o_snprintf(b, n, "%s", ""); break;
        case 7: ra = snprintf(a, n, fmts[k], 'x', 'y', 'z'); rb = c2o_snprintf(b, n, fmts[k], 'x', 'y', 'z'); break;
        case 8: ra = snprintf(a, n, fmts[k], "a long string that will not fit in most buffers"); rb = c2o_snprintf(b, n, fmts[k], "a long string that will not fit in most buffers"); break;
        default: ra = snprintf(a, n, fmts[k], d, d * 3); rb = c2o_snprintf(b, n, fmts[k], d, d * 3); break;
        }
        check_count++;
        if (ra != rb || memcmp(a, b, sizeof a)) {
            check_failures++;
            report(fmts[k], a, ra, b, rb);
            if (k == 9) {
                char x[200], y[200];
                snprintf(x, sizeof x, fmts[k], d, d * 3);
                c2o_snprintf(y, sizeof y, fmts[k], d, d * 3);
                fprintf(stderr, "  full: host \"%s\" ours \"%s\" n=%zu\n", x, y, n);
            }
        }
    }
}

/* ---- fortify, sprintf, asprintf ---- */
static int run_child_overflow(int which, char *msg, size_t msglen) {
    int fds[2];
    if (pipe(fds)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 2);
        char small[8];
        if (which == 0) c2o___sprintf_chk(small, 0, sizeof small, "%s", "this is longer than eight bytes");
        else if (which == 1) c2o___snprintf_chk(small, 100, 0, sizeof small, "%d", 5);
        else if (which == 2) c2o___sprintf_chk(small, 0, sizeof small, "12345678");   /* needs 9 with the NUL */
        else if (which == 3) c2o___snprintf_chk(small, 20, 0, 8, "x");
        else c2o___sprintf_chk(small, 0, 0, "%s", "");   /* nothing to print, but no room for the NUL */
        _exit(99);
    }
    close(fds[1]);
    size_t n = 0;
    ssize_t k;
    while (n < msglen - 1 && (k = read(fds[0], msg + n, msglen - 1 - n)) > 0) n += (size_t)k;
    msg[n] = 0;
    close(fds[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -2;
}

static void test_fortify(void) {
    char b[16], msg[128];
    int r = c2o___sprintf_chk(b, 0, sizeof b, "%d-%s", 12, "ab");
    CHECK(r == 5 && !strcmp(b, "12-ab"));
    r = c2o___sprintf_chk(b, 1, sizeof b, "1234567890abcde");     /* 15 + NUL = 16: fits exactly */
    CHECK(r == 15 && !strcmp(b, "1234567890abcde"));
    r = c2o___snprintf_chk(b, sizeof b, 0, sizeof b, "%s", "this is a long string");
    CHECK(r == 21 && !strcmp(b, "this is a long "));
    r = c2o___sprintf_chk(b, 0, (size_t)-1, "%d", 7);              /* unknown size: unchecked */
    CHECK(r == 1 && !strcmp(b, "7"));
    for (int w = 0; w < 5; w++) {
        int st = run_child_overflow(w, msg, sizeof msg);
        CHECK(st == 134);
        CHECK_STR(msg, "libSystem: buffer overflow detected\n");
    }
}

static void test_sprintf_asprintf(void) {
    char b[64];
    CHECK(c2o_sprintf(b, "%d|%s|%.2f", 5, "xy", 1.005) == snprintf(NULL, 0, "%d|%s|%.2f", 5, "xy", 1.005));
    CHECK_STR(b, "5|xy|1.00");
    char *p = 0;
    int r = c2o_asprintf(&p, "%s-%d", "abc", 42);
    CHECK(r == 6 && p && !strcmp(p, "abc-42"));
    c2o_free(p);
    p = (char *)1;
    r = c2o_asprintf(&p, "%s", "");
    CHECK(r == 0 && p && p[0] == 0);
    c2o_free(p);
    /* longer than any internal buffer */
    char big[3000];
    memset(big, 'z', sizeof big - 1);
    big[sizeof big - 1] = 0;
    r = c2o_asprintf(&p, "<%s>", big);
    CHECK(r == (int)sizeof big + 1 && p && p[0] == '<' && p[sizeof big] == '>' && p[sizeof big + 1] == 0);
    c2o_free(p);
    p = (char *)1;
    *c2o___error() = 0;
    r = c2o_asprintf(&p, "%lc", 0x20ac);
    CHECK(r == -1 && p == 0);
}

/* A sink that stops after the first call: the count is what was given. */
static int stop_sink(void *ctx, const char *s, size_t n) {
    (void)s;
    *(size_t *)ctx += n;
    return -1;
}
static int vformat_wrap(ls_sink put, void *ctx, const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int r = __ls_vformat(put, ctx, f, ap);
    va_end(ap);
    return r;
}
static void test_sink(void) {
    size_t given = 0;
    char big[600];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    int r = vformat_wrap(stop_sink, &given, "%s%s", big, big);
    CHECK(r >= 256 && given == 256);
}

int main(void) {
    table();
#if ON_MAC
    table_mac();
#endif
    if (getenv("LS_SEED")) rs ^= strtoull(getenv("LS_SEED"), 0, 0) * 0x2545f4914f6cdd1dull;
    random_floats(1050000);
    random_big_precision(15000);
    random_ints(150000);
    random_truncation(50000);
    test_fortify();
    test_sprintf_asprintf();
    test_sink();
    if (mismatches) fprintf(stderr, "%d mismatches in total\n", mismatches);
    CHECK_DONE("test_ls_printf");
}
