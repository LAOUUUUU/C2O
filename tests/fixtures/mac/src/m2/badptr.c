/* M2 fixture: the Darwin calls' error paths, made with raw svc #0x80 calls
 * (bad pointers, bad descriptors, bad arguments): carry and errno must be
 * the same on macOS and C2O. Our own code. */
#include <stdio.h>
#include <string.h>

struct res { long x0; int carry; };

static struct res sys6(long nr, long a, long b, long c, long d, long e, long f) {
    register long x16 __asm__("x16") = nr;
    register long x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    long nzcv;
    __asm__ volatile("svc #0x80\n mrs %[n], nzcv"
                     : "+r"(x0), "+r"(x1), [n] "=r"(nzcv)
                     : "r"(x16), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory", "cc");
    struct res r = { x0, (int)((nzcv >> 29) & 1) };
    return r;
}

static void show(const char *what, struct res r) {
    if (r.carry) printf("badptr: %s -> error %ld\n", what, r.x0);
    else printf("badptr: %s -> ok\n", what);
}

#define BAD 16L                                   /* inside page zero */

int main(int argc, char **argv) {
    (void)argc;
    struct res fd = sys6(5, (long)argv[0], 0, 0, 0, 0, 0);   /* open(self, O_RDONLY) */
    if (fd.carry) return 1;
    char buf[16];
    size_t len = 4;
    show("write from a bad buffer", sys6(4, 1, BAD, 4, 0, 0, 0));
    show("read into a bad buffer", sys6(3, fd.x0, BAD, 4, 0, 0, 0));
    show("pread into a bad buffer", sys6(153, fd.x0, BAD, 4, 0, 0, 0));
    show("open a bad path", sys6(5, BAD, 0, 0, 0, 0, 0));
    show("fstat into a bad buffer", sys6(339, fd.x0, BAD, 0, 0, 0, 0));
    show("sysctlbyname with a bad name", sys6(274, BAD, 11, (long)buf, (long)&len, 0, 0));
    show("sysctlbyname, buffer too small", sys6(274, (long)"hw.pagesize", 11, (long)buf, (long)&len, 0, 0));
    show("read from a closed descriptor", sys6(3, 99, (long)buf, 1, 0, 0, 0));
    show("close -1", sys6(6, -1, 0, 0, 0, 0, 0));
    show("lseek with whence 7", sys6(199, fd.x0, 0, 7, 0, 0, 0));
    show("munmap a misaligned address", sys6(73, 0x4001, 0x4000, 0, 0, 0, 0));
    show("mmap of length 0", sys6(197, 0, 0, 3, 0x1002, -1, 0));
    show("getentropy of 300 bytes", sys6(500, (long)buf, 300, 0, 0, 0, 0));
    show("pread at a negative offset", sys6(153, fd.x0, (long)buf, 4, -1, 0, 0));
    show("open with access mode 3", sys6(5, (long)argv[0], 3, 0, 0, 0, 0));
    show("close", sys6(6, fd.x0, 0, 0, 0, 0, 0));
    return 0;
}
