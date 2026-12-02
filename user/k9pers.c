/* K9: a program of the k9test personality (tests/boot/packs/k9test_mod.c),
 * which takes this process's exceptions and signals through the version 2
 * hooks. Our own code.
 *   k9pers brk|access|signal|capture|threads|guard   checks, exit 0
 *   k9pers illegal    the module refuses an undefined instruction (killed)
 *   k9pers badpc      the module points the handler at the kernel (killed) */
#include "c2o.h"

#define N "k9pers"
#define PERS_EXC_ACCESS_ID 1       /* personality.h's PERS_EXC_ACCESS */
#define PERS_EXC_BREAKPOINT_ID 5   /* and PERS_EXC_BREAKPOINT */
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)

long k9_brk(void);
long k9_load(uint64_t addr);
long k9_udf(void);
uint64_t k9_x18(void);
void k9_restorer(void);
extern char k9_brk_at[], k9_load_at[];

struct k9rec {
    uint64_t kind, access, esr, far, brk, growth;
    struct c2o_ucontext uc;
};

static long k9call(long nr, long a, long b) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    __asm__ volatile("svc #0x7B" : "+r"(x0) : "r"(x8), "r"(x1) : "memory");
    return x0;
}

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static volatile long seen;

/* Runs at EL0 (the kernel cleaned the module's forged SPSR), on the record. */
static void handler(struct k9rec *r) {
    seen++;
    if (r->kind == PERS_EXC_BREAKPOINT_ID) {
        if (r->brk != 9 || r->uc.pc != (uint64_t)(uintptr_t)k9_brk_at) sys_exit(41);
        r->uc.x[0] = 0x99;
    } else if (r->kind == PERS_EXC_ACCESS_ID) {
        if (r->far != 8 || r->access != 1 || r->uc.pc != (uint64_t)(uintptr_t)k9_load_at) sys_exit(42);
        r->uc.x[0] = 0x77;
    } else {
        sys_exit(43);
    }
    if (r->uc.pstate & ~0xf0000000ull) sys_exit(44);
    r->uc.pc += 4;
    k9call(200, (long)(uintptr_t)&r->uc, 0);   /* frame_restore: never returns */
    sys_exit(45);
}

static volatile long sig_seen;
static void on_signal(long sig, struct c2o_ucontext *uc, long code) {
    if (sig != C2O_SIGUSR1 || code != C2O_SI_USER || !uc->pc || (uc->pstate & ~0xf0000000ull)) sys_exit(51);
    sig_seen++;
}

static int thread_fn(void *arg) {
    (void)arg;
    if (k9_x18() != 0x1234) return 61;        /* thread_start hook */
    if (k9call(203, 0, 0) != 0x1234) return 62;   /* thread_data */
    return 0;
}

static volatile long flag;
static int flagger(void *arg) {
    (void)arg;
    sys_sleep_ms(20);
    __atomic_store_n(&flag, 1, __ATOMIC_RELEASE);
    return 0;
}

static void ill_handler(long sig, struct c2o_ucontext *uc, long code) {
    (void)sig; (void)uc; (void)code;
    sys_exit(70);
}

static int spin_fn(void *arg) {
    (void)arg;
    for (;;) {}
}

int main(int argc, char **argv) {
    const char *m = argc > 1 ? argv[1] : "";
    k9call(201, (long)(uintptr_t)handler, 0);
    if (is(m, "brk")) {
        /* After the round trip interrupts must be on at EL0: on 1 CPU only
         * the timer lets the flagger run while we spin. */
        long sr = sys_mmap(0, 65536, RW, C2O_MAP_ANON, -1, 0);
        long t = thread_start(flagger, 0, (void *)sr, 65536, 0, 0, 0);
        if (k9_brk() != 0x99 || seen != 1) return 2;
        while (!__atomic_load_n(&flag, __ATOMIC_ACQUIRE)) {}
        sys_thread_join(t, 0, 0);
        return 0;
    }
    if (is(m, "access")) return k9_load(8) == 0x77 && seen == 1 ? 0 : 3;
    if (is(m, "illegal")) {   /* the hook refuses before the native rule: this handler never runs */
        struct c2o_sigaction a = { (uint64_t)(uintptr_t)ill_handler, 0, 0, (uint64_t)(uintptr_t)k9_restorer };
        if (sys_sigaction(C2O_SIGILL, &a, 0)) return 4;
        return (int)k9_udf();
    }
    if (is(m, "badpc")) {
        k9call(205, 0, 0);
        return (int)k9_brk();
    }
    if (is(m, "signal")) {
        struct c2o_sigaction a = { (uint64_t)(uintptr_t)on_signal, 0, 0, (uint64_t)(uintptr_t)k9_restorer };
        if (sys_sigaction(C2O_SIGUSR1, &a, 0)) return 4;
        sys_kill(sys_getpid(), C2O_SIGUSR1);
        return sig_seen == 1 ? 0 : 5;
    }
    if (is(m, "capture")) {
        struct c2o_ucontext uc;
        if (k9call(206, (long)(uintptr_t)&uc, 0) || !uc.pc || uc.flags || (uc.pstate & ~0xf0000000ull)) return 6;
        uc.pc = 0xffff000040200000ull;
        if (k9call(200, (long)(uintptr_t)&uc, 0) != C2O_EINVAL) return 7;   /* refused; we carry on */
        if (k9call(200, 8, 0) != C2O_EFAULT) return 8;
        return 0;
    }
    if (is(m, "threads")) {
        long sr = sys_mmap(0, 65536, RW, C2O_MAP_ANON, -1, 0);
        struct c2o_thread_req r;
        memset(&r, 0, sizeof r);
        r.pc = (uint64_t)(uintptr_t)c2o_thread_entry;
        r.sp = (uint64_t)sr + 65536;
        r.x[0] = (uint64_t)(uintptr_t)thread_fn;
        long t = k9call(202, (long)(uintptr_t)&r, 0x1234);
        uint32_t v = 99;
        if (t <= 0 || sys_thread_join(t, &v, 0) != t) return 9;
        return (int)v;
    }
    if (is(m, "terminate")) {   /* thread_terminate: a spinning thread ends with the value given */
        long sr = sys_mmap(0, 65536, RW, C2O_MAP_ANON, -1, 0);
        long t = thread_start(spin_fn, 0, (void *)sr, 65536, 0, 0, 0);
        uint32_t v = 0;
        sys_sleep_ms(10);
        if (t <= 0 || k9call(207, t, 0x5555) != 0 || sys_thread_join(t, &v, 0) != t || v != 0x5555) return 13;
        if (k9call(207, t, 1) != C2O_ESRCH) return 14;
        k9call(207, sys_gettid(), 0x66);   /* the last thread: the process ends with its value */
        for (;;) sys_yield();
    }
    if (is(m, "guard")) {
        long g = sys_mmap(0, 4096, RW, C2O_MAP_ANON | C2O_MAP_GUARD, -1, 0);
        if (g < 0) return 10;
        *(volatile long *)(uintptr_t)g = 3;
        return k9call(204, 0, 0) == 1 && *(volatile long *)(uintptr_t)g == 3 ? 0 : 11;
    }
    return 12;
}
