/* The programs embedded by user_blobs.S. */
#include "kernel.h"
#include "process.h"

#define PROG(n) extern const uint8_t uprog_##n##_start[], uprog_##n##_end[];
PROG(hello) PROG(syscalls) PROG(gate) PROG(fault) PROG(badptr) PROG(fp) PROG(spin) PROG(tpers) PROG(hog) PROG(regs)
#undef PROG
#define PROG(n) { #n, uprog_##n##_start, uprog_##n##_end },
static const struct uprog progs[] = {
    PROG(hello) PROG(syscalls) PROG(gate) PROG(fault) PROG(badptr) PROG(fp) PROG(spin) PROG(tpers) PROG(hog) PROG(regs)
};

const struct uprog *uprog_find(const char *name) {
    for (unsigned i = 0; i < sizeof progs / sizeof progs[0]; i++)
        if (!strcmp(progs[i].name, name)) return &progs[i];
    return 0;
}
