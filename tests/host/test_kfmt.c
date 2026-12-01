/* Host tests for the kernel's printf formatter (kernel/core/kfmt.c). */
#include "check.h"
#include <stdint.h>
#include "kfmt.h"

static char buf[256];
#define F(...) (ksnprintf(buf, sizeof buf, __VA_ARGS__), buf)

int main(void) {
    CHECK_STR(F("plain"), "plain");
    CHECK_STR(F("%%"), "%");
    CHECK_STR(F("%c%c", 'o', 'k'), "ok");
    CHECK_STR(F("%s!", "hi"), "hi!");
    CHECK_STR(F("%s", (char *)0), "(null)");
    CHECK_STR(F("%d", 0), "0");
    CHECK_STR(F("%d", -42), "-42");
    CHECK_STR(F("%i", 123), "123");
    CHECK_STR(F("%d", INT32_MIN), "-2147483648");
    CHECK_STR(F("%u", 4294967295u), "4294967295");
    CHECK_STR(F("%x", 0xbeefu), "beef");
    CHECK_STR(F("%X", 0xbeefu), "BEEF");
    CHECK_STR(F("%lx", 0xfffffffffffffffful), "ffffffffffffffff");
    CHECK_STR(F("%llu", 18446744073709551615ull), "18446744073709551615");
    CHECK_STR(F("%lld", (long long)INT64_MIN), "-9223372036854775808");
    CHECK_STR(F("%zu", (size_t)77), "77");
    CHECK_STR(F("%p", (void *)0x9000000), "0x0000000009000000");
    CHECK_STR(F("%5d|", 42), "   42|");
    CHECK_STR(F("%-5d|", 42), "42   |");
    CHECK_STR(F("%05d", -42), "-0042");
    CHECK_STR(F("%08x", 0x1234u), "00001234");
    CHECK_STR(F("%*d", 4, 7), "   7");
    CHECK_STR(F("%-6s|", "ab"), "ab    |");
    CHECK_STR(F("%2s", "abcd"), "abcd");

    /* Edge cases from review. */
    const char *lz = "%-05d|";
    CHECK_STR(F(lz, -42), "-42  |");                 /* - wins over 0 */
    CHECK_STR(F("%*d|", -4, 7), "7   |");           /* negative * = left */
    CHECK_STR(F("%3c|", 'x'), "  x|");
    CHECK_STR(F("%8s|", (char *)0), "  (null)|");
    CHECK_STR(F("%p", (void *)0), "0x0000000000000000");
    const char *lone = "50%";
    CHECK_STR(F(lone), "50%");
    char one[1];
    CHECK(ksnprintf(one, 1, "abc") == 3 && one[0] == 0);
    /* Huge widths are clamped to 4096 instead of overflowing. */
    const char *huge = "%99999999999d";
    CHECK(ksnprintf(buf, sizeof buf, huge, 1) == 4096);
    CHECK(ksnprintf(buf, sizeof buf, "%*d", (int)(-2147483647 - 1), 1) == 4096);

    /* Truncation: always terminated, returns the full length. */
    char small[5];
    int n = ksnprintf(small, sizeof small, "%s", "abcdefgh");
    CHECK(n == 8);
    CHECK_STR(small, "abcd");
    CHECK(ksnprintf(small, 0, "xyz") == 3);

    /* Unknown conversion prints itself instead of eating arguments. */
    const char *odd = "%q%d";
    CHECK_STR(F(odd, 5), "%q5");
    CHECK_DONE("kfmt");
}
