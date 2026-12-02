/* M2 fixture: an ordinary program that makes its own Darwin system calls
 * (svc #0x80, number in x16) besides linking libSystem: the bytes it
 * writes are the same on macOS and C2O. Our own code. */
static long sys3(long nr, long a, long b, long c) {
    register long x16 __asm__("x16") = nr;
    register long x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
    __asm__ volatile("svc #0x80" : "+r"(x0), "+r"(x1) : "r"(x16), "r"(x2) : "memory", "cc");
    return x0;
}

int main(void) {
    static const char m[] = "raw: written by svc #0x80 from an LC_MAIN program\n";
    long n = sys3(4, 1, (long)m, sizeof m - 1);
    static char out[] = "raw: write returned 00\n";
    out[20] = (char)('0' + n / 10 % 10);
    out[21] = (char)('0' + n % 10);
    sys3(4, 1, (long)out, sizeof out - 1);
    return 9;
}
