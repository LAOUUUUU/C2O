/* M2 fixture: printf's conversions, compared byte for byte with macOS. Our own code. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

int main(void) {
    printf("printf: [%d] [%i] [%u] [%x] [%X] [%o] [%c] [%s] [%%]\n", -42, 7, 3000000000u, 0xbeef, 0xbeef, 8, 'Z', "str");
    printf("printf: [%5d] [%-5d] [%05d] [%+d] [% d] [%.3d] [%#x] [%#o]\n", 42, 42, 42, 42, 42, 7, 255, 8);
    printf("printf: [%ld] [%lld] [%llu] [%zu] [%hd] [%hhu] [%jd]\n", -(1L << 40), -9223372036854775807LL - 1,
           18446744073709551615ULL, (size_t)123456, (short)-3, (unsigned char)300, (intmax_t)77);
    printf("printf: [%10s] [%-10s] [%.2s] [%*d] [%-*d] [%.*s]\n", "right", "left", "cut", 6, 9, 6, 9, 3, "abcdef");
    printf("printf: [%f] [%.2f] [%10.3f] [%-10.1f] [%e] [%E] [%g] [%G]\n", 3.14159265, 2.675, -1.5, 0.05, 123456.789,
           0.000123, 0.0001, 1e20);
    printf("printf: [%.0f] [%.0f] [%.1f] [%g] [%g] [%#g] [%a]\n", 0.5, 1.5, 0.25, 100000.0, 1000000.0, 1.0, 1.0);
    printf("printf: [%f] [%f] [%e] [%.17g] [%.20f]\n", 1e300 * 1e10, -0.0, 0.0, 0.1, 0.1);
    char buf[8];
    int n = snprintf(buf, sizeof buf, "%s", "truncated text");
    printf("printf: snprintf returned %d and kept [%s] (%zu bytes)\n", n, buf, strlen(buf));
    int counted = 0;
    printf("printf: a literal format may count%n", &counted);   /* %n: only from read-only formats */
    printf(" (%d bytes)\n", counted);
    n = printf("printf: done\n");
    printf("printf: that line was %d bytes\n", n);
    return 0;
}
