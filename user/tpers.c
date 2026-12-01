/* A program for the kernel's test personality: svc #0x7E, call number in
 * x16, and its own numbering (1 write, 2 exit, 3 getpid). arg 1: also try
 * the native gate, which must kill it. Linked with tcrt0.S and note_test.S. */
#include <stddef.h>
#include <stdint.h>

#define T_WRITE 1
#define T_EXIT 2
#define T_GETPID 3

static long tcall(long nr, long a0, long a1) {
    register long x16 __asm__("x16") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    __asm__ volatile("svc #0x7E" : "+r"(x0) : "r"(x16), "r"(x1) : "memory");
    return x0;
}

static void say(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    tcall(T_WRITE, (long)s, (long)n);
}

int main(int argc, char **argv) {
    long arg = argc > 1 && argv[1][0] == '1';
    if (tcall(T_GETPID, 0, 0) <= 0) return 1;
    say("c2o: user: hello from the test personality\n");
    if (arg == 1) {
        register long x8 __asm__("x8") = 0;   /* native exit */
        register long x0 __asm__("x0") = 0;
        __asm__ volatile("svc #0xC2" : "+r"(x0) : "r"(x8) : "memory");
        say("c2o: user: tpers: FAIL still alive\n");
        return 1;
    }
    return 5;
}

/* Called by tcrt0.S with main's result. */
__attribute__((noreturn)) void texit(long code) {
    tcall(T_EXIT, code, 0);
    for (;;) {}
}
