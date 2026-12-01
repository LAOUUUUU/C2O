/* K8: a native static position-independent executable. The kernel places
 * it at a slide and applies its R_AARCH64_RELATIVE relocations (the
 * pointer tables below) before it runs. Our own code.
 *   pie        checks itself, prints where it runs
 *   pie exec   execs a fixed-address program (hello) */
#include "c2o.h"

#define N "pie"

static const char *const words[] = { "alpha", "beta", "gamma" };   /* pointers: relocated */
static int one(void) { return 1; }
static int two(void) { return 2; }
static int (*const fns[])(void) = { one, two };
static const char *mutable_word = "delta";
static volatile int ix[3] = { 0, 1, 2 };   /* opaque indices: the tables are really read */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    uintptr_t pc;
    __asm__ volatile("adr %0, ." : "=r"(pc));
    if (pc >= 0x400000 && pc < 0x500000) fail(N, "not moved (still at the link address)", (long)pc);
    if (strcmp(words[ix[0]], "alpha") || strcmp(words[ix[2]], "gamma")) fail(N, "pointer table", 0);
    if ((uintptr_t)words[ix[1]] < pc - 0x100000 || (uintptr_t)words[ix[1]] > pc + 0x100000)
        fail(N, "pointer near the code", (long)words[ix[1]]);
    if (fns[ix[0]]() + fns[ix[1]]() != 3) fail(N, "function table", 0);
    if (strcmp(mutable_word, "delta")) fail(N, "writable pointer", 0);
    mutable_word = words[0];
    if (argc == 2 && !strcmp(argv[1], "exec")) {
        static const char *const av[] = { "hello", 0 };
        execv("/bin/hello", av);
        fail(N, "exec", 0);
    }
    print("c2o: user: pie: relocated, running at a slide\n");
    return 0;
}
