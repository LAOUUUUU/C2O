/* A sample module for the loader's ld.lld oracle (tests/host/k7/
 * lld_oracle.py): calls into the kernel, a jump table, function pointer
 * tables in data, strings, 64-bit constants, .bss, a personality and the
 * descriptor, so clang emits the relocations real modules will. Built for
 * aarch64 with the kernel's flags; never run on the host. Our own code. */
#include <stdint.h>
#include "module.h"
#include "personality.h"

extern int kprintf(const char *fmt, ...);
extern void *memcpy(void *d, const void *s, unsigned long n);
extern void *memset(void *d, int c, unsigned long n);

static int counter;
static uint64_t table[64];
static char scratch[300];
static const char *const names[] = { "zero", "one", "two", "three" };

__attribute__((noinline)) static int classify(int x) {
    switch (x) {
    case 0: return 11;
    case 1: return 23;
    case 2: return 37;
    case 3: return 41;
    case 4: return 53;
    case 5: return 67;
    case 6: return 79;
    case 7: return 83;
    default: return -1;
    }
}

static int twice(int x) { return 2 * x; }
static int square(int x) { return x * x; }
static int (*const ops[])(int) = { twice, square, classify };
static int (*live_op)(int) = square;

static void dispatch(struct trap_frame *f) {
    (void)f;
    counter++;
}

static const struct personality sample_personality = { "sample", 0x5a, 8, dispatch, 0 };

__attribute__((noinline)) static uint64_t mix(uint64_t v) {
    return v * 0x9e3779b97f4a7c15ull ^ (v >> 29) ^ 0x0123456789abcdefull;
}

static int sample_init(void) {
    memset(scratch, 0, sizeof scratch);
    memcpy(scratch, "sample module", 14);
    for (int i = 0; i < 64; i++) table[i] = mix((uint64_t)i) + (uint64_t)ops[i % 3](i);
    kprintf("%s: %s %d %d\n", scratch, names[counter & 3], classify(counter), live_op(3));
    return personality_register(&sample_personality);
}

static void sample_exit(void) {
    kprintf("sample: bye after %d calls\n", counter);
}

const struct c2o_module c2o_module = {
    MODULE_MAGIC, MODULE_API_VERSION, "sample", sample_init, sample_exit,
};
