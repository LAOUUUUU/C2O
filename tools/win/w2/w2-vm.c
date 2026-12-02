/* W2: VirtualAlloc-style memory through ntdll: reserve, commit, write,
 * protect (old protection back), query, decommit, release, and the
 * refusals (write + execute, commit outside a reservation, release not at
 * the base). Our own code. */
#include "w2lib.h"

struct mbi { uint64_t base, abase; uint32_t aprot; uint16_t part, pad0; uint64_t size; uint32_t state, prot, type, pad1; };
static int fails;
static void check(int ok, const char *what, long st) {
    if (ok) return;
    struct w2_line l = { .n = 0 };
    w2_add(&l, "win: vm FAIL "); w2_add(&l, what); w2_add(&l, " "); w2_num(&l, (uint32_t)st);
    w2_emit(&l);
    fails++;
}

int main(void) {
    uint64_t base = 0, size = 0x30000, b, s;
    uint32_t old = 0;
    struct mbi m;
    long st = NtAllocateVirtualMemory(W2_SELF, &base, 0, &size, 0x2000, 0x04);   /* MEM_RESERVE, PAGE_READWRITE */
    check(st == 0 && base && !(base & 0xffff) && size == 0x30000, "reserve", st);
    b = base + 0x10010; s = 0x2000;
    st = NtAllocateVirtualMemory(W2_SELF, &b, 0, &s, 0x1000, 0x04);              /* MEM_COMMIT */
    check(st == 0 && b == base + 0x10000 && s == 0x3000, "commit", st);
    volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)(base + 0x10000);
    p[0] = 1; p[0x2fff] = 2;
    check(p[0] == 1 && p[0x2fff] == 2 && p[0x1000] == 0, "touch", 0);
    st = NtQueryVirtualMemory(W2_SELF, base + 0x11000, 0, &m, sizeof m, 0);
    check(st == 0 && m.state == 0x1000 && m.prot == 0x04 && m.abase == base && m.type == 0x20000 &&
          m.base == base + 0x11000 && m.size == 0x2000, "query commit", st);
    st = NtQueryVirtualMemory(W2_SELF, base, 0, &m, sizeof m, 0);
    check(st == 0 && m.state == 0x2000 && m.size == 0x10000 && m.aprot == 0x04, "query reserve", st);
    b = base + 0x10000; s = 0x1000;
    st = NtProtectVirtualMemory(W2_SELF, &b, &s, 0x02, &old);                    /* PAGE_READONLY */
    check(st == 0 && old == 0x04, "protect", st);
    check(p[0] == 1, "read after protect", 0);
    st = NtProtectVirtualMemory(W2_SELF, &b, &s, 0x40, &old);                    /* EXECUTE_READWRITE */
    check(st == (long)0xC0000045u, "no W+X", st);
    b = base; s = 0x1000;
    st = NtAllocateVirtualMemory(W2_SELF, &b, 0, &s, 0x1000, 0x40);
    check(st == (long)0xC0000045u, "no W+X commit", st);
    b = 0x7f0000000000ull; s = 0x1000;
    st = NtAllocateVirtualMemory(W2_SELF, &b, 0, &s, 0x1000, 0x04);
    check(st == (long)0xC0000018u, "commit outside", st);
    /* RX code: write an instruction, flip to execute-read, run it. */
    b = base + 0x20000; s = 0x1000;
    st = NtAllocateVirtualMemory(W2_SELF, &b, 0, &s, 0x1000, 0x04);
    check(st == 0, "commit code", st);
    volatile uint32_t *code = (volatile uint32_t *)(uintptr_t)b;
    code[0] = 0x52800540u;   /* mov w0, #42 */
    code[1] = 0xd65f03c0u;   /* ret */
    st = NtProtectVirtualMemory(W2_SELF, &b, &s, 0x20, &old);                    /* EXECUTE_READ */
    check(st == 0 && old == 0x04, "to RX", st);
    check(((int (*)(void))(uintptr_t)code)() == 42, "run new code", 0);
    b = base + 0x10000; s = 0;
    st = NtFreeVirtualMemory(W2_SELF, &b, &s, 0x4000);                           /* MEM_DECOMMIT to the end */
    check(st == 0 && b == base + 0x10000 && s == 0x20000, "decommit", st);
    st = NtQueryVirtualMemory(W2_SELF, base + 0x10000, 0, &m, sizeof m, 0);
    check(st == 0 && m.state == 0x2000, "decommitted", st);
    b = base + 0x1000; s = 0;
    st = NtFreeVirtualMemory(W2_SELF, &b, &s, 0x8000);
    check(st == (long)0xC000009Fu, "release not at base", st);
    b = base; s = 0;
    st = NtFreeVirtualMemory(W2_SELF, &b, &s, 0x8000);                           /* MEM_RELEASE */
    check(st == 0 && s == 0x30000, "release", st);
    st = NtQueryVirtualMemory(W2_SELF, base, 0, &m, sizeof m, 0);
    check(st == 0 && m.state == 0x10000, "freed", st);
    /* Images are MEM_IMAGE and can't be released. */
    extern char __ImageBase;
    st = NtQueryVirtualMemory(W2_SELF, (uint64_t)(uintptr_t)&__ImageBase, 0, &m, sizeof m, 0);
    check(st == 0 && m.type == 0x1000000 && m.abase == (uint64_t)(uintptr_t)&__ImageBase, "exe is an image", st);
    b = (uint64_t)(uintptr_t)&__ImageBase; s = 0;
    check(NtFreeVirtualMemory(W2_SELF, &b, &s, 0x8000) != 0, "exe not freeable", 0);
    /* Bad pointers and handles. */
    st = NtAllocateVirtualMemory(W2_SELF, (uint64_t *)8, 0, &s, 0x3000, 0x04);
    check(st == (long)0xC0000005u, "bad pointer", st);
    st = NtAllocateVirtualMemory(4, &b, 0, &s, 0x3000, 0x04);
    check(st == (long)0xC0000008u, "bad handle", st);
    w2_say(fails ? "win: vm FAIL" : "win: vm ok", 0, 0);
    return fails;
}
