/* K9: native signals and user exceptions. Our own code.
 *   sigtest              every check below, with children for the ones that end
 *   sigtest overflow     recurse into the stack guard; SEGV on the alternate stack exits 77
 *   sigtest overflow-noalt  the same without an alternate stack: no room for the frame (-128)
 *   sigtest badpc        a handler points the context at the kernel: sigreturn fails (exit 99)
 *   sigtest pipe         write to a pipe nobody reads: killed by SIGPIPE
 *   sigtest wait         sleep for good (the parent ends it with SIGTERM)
 *   sigtest exec-handler catch USR1, ignore USR2, exec into "after-exec"
 *   sigtest after-exec   USR2 stays ignored, USR1 is back to its default: ended by signal 10 */
#include "c2o.h"

#define N "sigtest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)
#define BIT(n) C2O_SIGBIT(n)

uint64_t fault_load(uint64_t addr);
long do_brk(void);
long do_udf(void);
uint64_t d20_kill(long pid, long sig, uint64_t value);
uint64_t nzcv_kill(long pid, long sig);
long ret_target(void);

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static volatile long hits, last_sig, last_code, last_pid, last_tid, depth;
static volatile uint64_t last_addr, last_pstate, last_esr;

typedef void (*handler_t)(int, struct c2o_siginfo *, struct c2o_ucontext *);

static void on(int sig, handler_t h, uint64_t mask, long flags) {
    long r = set_handler(sig, h, mask, flags);
    if (r) fail(N, "sigaction", r);
}

static void dfl(int sig) {
    struct c2o_sigaction a = { C2O_SIG_DFL, 0, 0, 0 };
    if (sys_sigaction(sig, &a, 0)) fail(N, "sigaction default", sig);
}

static void count(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    hits++;
    last_sig = sig;
    last_code = si->code;
    last_pid = si->pid;
    last_tid = sys_gettid();
    last_addr = si->addr;
    last_esr = si->esr;
    last_pstate = uc->pstate;
    uint64_t m;
    sys_sigmask(C2O_SIG_BLOCK, 0, &m);
    if (!(m & BIT(sig))) depth = -1000;   /* the signal must be blocked while its handler runs */
    __asm__ volatile("movi v20.2d, #0" : : : "v20");
    __asm__ volatile("msr nzcv, xzr" : : : "cc");
}

static void step(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    count(sig, si, uc);
    uc->pc += 4;                          /* over the faulting instruction */
    uc->x[0] = 0x77;
}

static void misaligned(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    count(sig, si, uc);
    uc->pc = uc->x[30];                   /* back to the caller */
    uc->x[0] = 0x66;
}

static void forge(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    count(sig, si, uc);
    uc->pstate = 0xf00003c5ull | (1ull << 21) | (1ull << 22);   /* EL1h, DAIF, SS, PAN: only NZCV may stick */
}

static void kernel_pc(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    count(sig, si, uc);
    uc->pc = 0xffff000040200000ull;
}

static void leave77(int sig, struct c2o_siginfo *si, struct c2o_ucontext *uc) {
    (void)sig; (void)si; (void)uc;
    uint64_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    if (sys_sigaltstack(0, 0) != C2O_EBUSY) sys_exit(79);           /* can't be changed while on it */
    sys_exit(last_addr <= sp && sp < last_addr + STK ? 77 : 78);   /* on the alternate stack? */
}

static volatile long forever = 1;
static long recurse(long n) {
    volatile char pad[512];
    pad[0] = (char)n;
    return forever ? recurse(n + 1) + pad[0] : n;   /* until the stack guard stops it */
}

static const char *const arg_wait[] = { "sigtest", "wait", 0 };
static const char *const arg_pipe[] = { "sigtest", "pipe", 0 };

static long child_status(const char *const *argv, long sig) {
    long pid = spawnv("/bin/sigtest", argv);
    if (pid <= 0) fail(N, "spawn", pid);
    if (sig) {
        sys_sleep_ms(30);
        long r = sys_kill(pid, sig);
        if (r) fail(N, "kill child", r);
    }
    int st;
    long r;
    while ((r = sys_wait(pid, &st, 0)) == C2O_EINTR) {}
    if (r != pid) fail(N, "wait child", r);
    return st;
}

static void basics(void) {
    long me = sys_getpid();
    on(C2O_SIGUSR1, count, 0, 0);
    if (sys_kill(me, C2O_SIGUSR1)) fail(N, "kill self", 0);
    if (hits != 1 || last_sig != C2O_SIGUSR1 || last_code != C2O_SI_USER || last_pid != me) fail(N, "handler ran", hits);
    if (depth < 0) fail(N, "signal not blocked in its handler", 0);
    /* the mask: blocked stays pending until unblocked */
    uint64_t old = 1;
    if (sys_sigmask(C2O_SIG_BLOCK, BIT(C2O_SIGUSR1), &old) || old) fail(N, "block", (long)old);
    sys_kill(me, C2O_SIGUSR1);
    if (hits != 1) fail(N, "blocked signal ran", hits);
    if (sys_sigmask(C2O_SIG_UNBLOCK, BIT(C2O_SIGUSR1), &old) || old != BIT(C2O_SIGUSR1)) fail(N, "unblock", (long)old);
    if (hits != 2) fail(N, "pending signal on unblock", hits);
    if (sys_sigmask(9, 0, 0) != C2O_EINVAL) fail(N, "bad how", 0);
    /* two at once: both handlers have run when the unblocking call returns */
    on(C2O_SIGUSR2, count, 0, 0);
    sys_sigmask(C2O_SIG_BLOCK, BIT(C2O_SIGUSR1) | BIT(C2O_SIGUSR2), 0);
    sys_kill(me, C2O_SIGUSR1);
    sys_kill(me, C2O_SIGUSR2);
    long before2 = hits;
    sys_sigmask(C2O_SIG_UNBLOCK, BIT(C2O_SIGUSR1) | BIT(C2O_SIGUSR2), 0);
    if (hits != before2 + 2) fail(N, "two pending signals delivered together", hits - before2);
    /* KILL can't be caught or blocked */
    if (set_handler(C2O_SIGKILL, count, 0, 0) != C2O_EINVAL) fail(N, "catch KILL", 0);
    sys_sigmask(C2O_SIG_SETMASK, ~0ull, 0);
    sys_sigmask(C2O_SIG_SETMASK, 0, &old);
    if (old & BIT(C2O_SIGKILL) || old & 1) fail(N, "KILL in the mask", (long)old);
    /* ignored: dropped */
    struct c2o_sigaction ign = { C2O_SIG_IGN, 0, 0, 0 }, back;
    if (sys_sigaction(C2O_SIGUSR2, &ign, 0)) fail(N, "ignore", 0);
    sys_kill(me, C2O_SIGUSR2);
    if (sys_sigaction(C2O_SIGUSR2, 0, &back) || back.handler != C2O_SIG_IGN) fail(N, "read action", 0);
    /* bad actions */
    struct c2o_sigaction bad = { (uint64_t)(uintptr_t)count, 0, 0, 0 };
    if (sys_sigaction(C2O_SIGUSR2, &bad, 0) != C2O_EINVAL) fail(N, "handler without restorer", 0);
    bad.restorer = (uint64_t)(uintptr_t)c2o_sigrestorer;
    bad.flags = 64;
    if (sys_sigaction(C2O_SIGUSR2, &bad, 0) != C2O_EINVAL) fail(N, "unknown flag", 0);
    if (sys_sigaction(0, &ign, 0) != C2O_EINVAL || sys_sigaction(64, &ign, 0) != C2O_EINVAL) fail(N, "signal 0/64", 0);
    if (sys_sigaction(C2O_SIGUSR2, (void *)8, 0) != C2O_EFAULT) fail(N, "action at 8", 0);
    /* kill's own errors */
    if (sys_kill(0, C2O_SIGUSR1) != C2O_ESRCH || sys_kill(0x7ffffff0, 0) != C2O_ESRCH) fail(N, "kill nobody", 0);
    if (sys_kill(me, 64) != C2O_EINVAL || sys_kill(me, -1) != C2O_EINVAL) fail(N, "kill signal 64", 0);
    if (sys_kill(me, 0) != 0) fail(N, "kill 0 checks", 0);
    if (sys_tkill(0x7ffffff0, C2O_SIGUSR1) != C2O_ESRCH) fail(N, "tkill nobody", 0);
    /* RESETHAND: once, then the default (which, for CHLD, ignores) */
    on(C2O_SIGCHLD, count, 0, C2O_SA_RESETHAND);
    long h0 = hits;
    sys_kill(me, C2O_SIGCHLD);
    sys_kill(me, C2O_SIGCHLD);
    if (hits != h0 + 1) fail(N, "resethand", hits - h0);
    print("c2o: user: sigtest: handlers, masks, ignore, KILL rules ok\n");
}

static volatile long flag_set;
static uint8_t flag_stack[16384] __attribute__((aligned(16)));
static int flagger(void *arg) {
    (void)arg;
    sys_sleep_ms(20);
    __atomic_store_n(&flag_set, 1, __ATOMIC_RELEASE);
    return 0;
}

static void registers(void) {
    long me = sys_getpid();
    /* FP/SIMD and the flags come back after a handler that changed them */
    on(C2O_SIGUSR1, count, 0, 0);
    if (d20_kill(me, C2O_SIGUSR1, 0x123456789abcdef0ull) != 0x123456789abcdef0ull) fail(N, "d20 after a handler", 0);
    if ((nzcv_kill(me, C2O_SIGUSR1) >> 28) != 0xf) fail(N, "NZCV after a handler", 0);
    if ((last_pstate >> 28) != 0xf) fail(N, "pstate in the context", (long)last_pstate);
    /* a forged pstate keeps only N Z C V: the next signal's context shows it,
     * and interrupts stay on at EL0 (on 1 CPU only the timer lets the
     * flagger run while we spin without system calls) */
    on(C2O_SIGUSR2, forge, 0, 0);
    flag_set = 0;
    long fl = thread_start(flagger, 0, flag_stack, sizeof flag_stack, 0, 0, 0);
    sys_kill(me, C2O_SIGUSR2);
    while (!__atomic_load_n(&flag_set, __ATOMIC_ACQUIRE)) {}
    sys_thread_join(fl, 0, 0);
    sys_kill(me, C2O_SIGUSR1);
    if (last_pstate & ~0xf0000000ull) fail(N, "pstate after a forged one", (long)last_pstate);
    /* sigreturn refuses broken contexts and the caller carries on */
    struct c2o_ucontext uc;
    memset(&uc, 0, sizeof uc);
    uc.pc = 0xffff000040200000ull;
    if (sys_sigreturn(&uc) != C2O_EINVAL) fail(N, "sigreturn to the kernel", 0);
    uc.pc = (uint64_t)(uintptr_t)ret_target;
    uc.flags = 1;
    if (sys_sigreturn(&uc) != C2O_EINVAL) fail(N, "sigreturn flags", 0);
    if (sys_sigreturn((void *)8) != C2O_EFAULT) fail(N, "sigreturn from 8", 0);
    print("c2o: user: sigtest: FP, flags and sanitised contexts ok\n");
}

static void faults(void) {
    on(C2O_SIGSEGV, step, 0, 0);
    long h0 = hits;
    if (fault_load(8) != 0x77 || hits != h0 + 1 || last_sig != C2O_SIGSEGV || last_code != C2O_SI_FAULT || last_addr != 8)
        fail(N, "null read handled", (long)last_addr);
    if (fault_load(0xffff000040200000ull) != 0x77 || last_addr != 0xffff000040200000ull) fail(N, "kernel read handled", 0);
    on(C2O_SIGTRAP, step, 0, 0);
    if (do_brk() != 0x77 || last_sig != C2O_SIGTRAP || (last_esr & 0xffff) != 0x123) fail(N, "BRK handled", (long)last_esr);
    on(C2O_SIGILL, step, 0, 0);
    if (do_udf() != 0x77 || last_sig != C2O_SIGILL) fail(N, "UDF handled", last_sig);
    on(C2O_SIGBUS, misaligned, 0, 0);
    long (*odd)(void) = (long (*)(void))((uintptr_t)ret_target + 2);
    if (odd() != 0x66 || last_sig != C2O_SIGBUS) fail(N, "PC alignment handled", last_sig);
    /* a fault while its signal is blocked: killed (child) is checked by the boot test;
     * here: guard pages tell a program that catches SEGV, then the access goes ahead */
    on(C2O_SIGSEGV, count, 0, 0);
    long g = sys_mmap(0, 2 * 4096, RW, C2O_MAP_ANON | C2O_MAP_GUARD, -1, 0);
    if (g < 0) fail(N, "guard map", g);
    h0 = hits;
    *(volatile uint64_t *)(uintptr_t)g = 5;
    if (hits != h0 + 1 || last_code != C2O_SI_GUARD || last_addr != (uint64_t)g) fail(N, "guard signal", hits - h0);
    if (*(volatile uint64_t *)(uintptr_t)g != 5) fail(N, "guard access went ahead", 0);
    *(volatile uint64_t *)(uintptr_t)g = 6;                 /* one-shot */
    if (hits != h0 + 1) fail(N, "guard twice", hits - h0);
    dfl(C2O_SIGSEGV);
    *(volatile uint64_t *)(uintptr_t)(g + 4096) = 7;          /* not caught: as before, silently */
    if (hits != h0 + 1) fail(N, "guard without a handler", 0);
    print("c2o: user: sigtest: fault, BRK, UDF, alignment and guard page handlers ok\n");
}

/* ---- interrupted waits: a helper thread sends USR1 to the main thread ---- */
static volatile long main_tid;
static int poke(void *arg) {
    sys_sleep_ms((long)arg);
    sys_tkill(main_tid, C2O_SIGUSR1);
    return 0;
}

static volatile uint32_t never;
static int sleeper(void *arg) {
    (void)arg;
    for (;;) sys_sleep_ms(3600 * 1000);   /* until the process ends (signals cut each sleep short) */
}

static volatile long nb_ready;
static int blocks_usr2(void *arg) {
    (void)arg;
    sys_sigmask(C2O_SIG_BLOCK, BIT(C2O_SIGUSR2), 0);
    nb_ready = 1;
    for (;;) sys_sleep_ms(3600 * 1000);
}

static void interrupts(uint8_t *st) {
    on(C2O_SIGUSR1, count, 0, 0);
    main_tid = sys_gettid();
    long r, h0 = hits;
    long t = thread_start(poke, (void *)30, st, STK, 0, 0, 0);
    if ((r = sys_sleep_ms(10000)) != C2O_EINTR) fail(N, "sleep EINTR", r);
    sys_thread_join(t, 0, 0);
    t = thread_start(poke, (void *)30, st, STK, 0, 0, 0);
    if ((r = sys_futex_wait((const void *)&never, 0, 4, C2O_FUTEX_FOREVER)) != C2O_EINTR) fail(N, "futex EINTR", r);
    sys_thread_join(t, 0, 0);
    int32_t fds[2];
    if (sys_pipe(fds)) fail(N, "pipe", 0);
    char c;
    t = thread_start(poke, (void *)30, st, STK, 0, 0, 0);
    if ((r = sys_read(fds[0], &c, 1)) != C2O_EINTR) fail(N, "pipe read EINTR", r);
    sys_thread_join(t, 0, 0);
    sys_close(fds[0]);
    sys_close(fds[1]);
    long s = thread_start(sleeper, 0, st + STK, STK, 0, 0, 0);
    t = thread_start(poke, (void *)30, st, STK, 0, 0, 0);
    if ((r = sys_thread_join(s, 0, 0)) != C2O_EINTR) fail(N, "join EINTR", r);
    sys_thread_join(t, 0, 0);
    long pid = spawnv("/bin/sigtest", arg_wait);
    t = thread_start(poke, (void *)30, st, STK, 0, 0, 0);
    int status;
    if ((r = sys_wait(pid, &status, 0)) != C2O_EINTR) fail(N, "wait EINTR", r);
    sys_thread_join(t, 0, 0);
    if (sys_kill(pid, C2O_SIGKILL) || sys_wait(pid, &status, 0) != pid || status != C2O_STATUS_SIGNAL(C2O_SIGKILL))
        fail(N, "kill the waited child", status);
    if (hits != h0 + 5) fail(N, "a handler per interruption", hits - h0);
    /* thread-directed and process-directed signals reach the right thread */
    on(C2O_SIGUSR2, count, 0, 0);
    if (sys_tkill(s, C2O_SIGUSR2)) fail(N, "tkill", 0);
    for (int i = 0; i < 200 && last_tid != s; i++) sys_sleep_ms(1);
    if (last_tid != s) fail(N, "tkill reached its thread", last_tid);
    sys_sigmask(C2O_SIG_BLOCK, BIT(C2O_SIGUSR2), 0);   /* main blocks it: the sleeper takes it */
    long nb = thread_start(blocks_usr2, 0, st + 2 * STK, STK, 0, 0, 0);   /* newer, and blocking it too */
    if (nb <= 0) fail(N, "thread blocking USR2", nb);
    while (!nb_ready) sys_sleep_ms(1);
    last_tid = 0;
    sys_kill(sys_getpid(), C2O_SIGUSR2);
    for (int i = 0; i < 200 && last_tid != s; i++) sys_sleep_ms(1);
    if (last_tid != s) fail(N, "kill went to a thread not blocking it", last_tid);
    sys_sigmask(C2O_SIG_UNBLOCK, BIT(C2O_SIGUSR2), 0);
    print("c2o: user: sigtest: sleep, futex, pipe, join and wait interrupted; tkill and kill reach threads\n");
}

static void children(void) {
    long st = child_status(arg_wait, C2O_SIGTERM);
    if (st != C2O_STATUS_SIGNAL(C2O_SIGTERM)) fail(N, "TERM ends a child", st);
    st = child_status(arg_pipe, 0);
    if (st != C2O_STATUS_SIGNAL(C2O_SIGPIPE)) fail(N, "SIGPIPE ends a writer", st);
    /* ignored: EPIPE */
    struct c2o_sigaction ign = { C2O_SIG_IGN, 0, 0, 0 };
    sys_sigaction(C2O_SIGPIPE, &ign, 0);
    int32_t fds[2];
    sys_pipe(fds);
    sys_close(fds[0]);
    long r = sys_write(fds[1], "x", 1);
    if (r != C2O_EPIPE) fail(N, "EPIPE", r);
    sys_close(fds[1]);
    print("c2o: user: sigtest: TERM, SIGPIPE and EPIPE ok\n");
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    if (is(mode, "overflow") || is(mode, "overflow-noalt")) {
        long a = sys_mmap(0, STK, RW, C2O_MAP_ANON, -1, 0);
        last_addr = (uint64_t)a;
        if (is(mode, "overflow") && sys_sigaltstack((uint64_t)a, STK)) fail(N, "sigaltstack", 0);
        on(C2O_SIGSEGV, leave77, 0, C2O_SA_ONSTACK);
        return (int)recurse(0);
    }
    if (is(mode, "badpc")) {
        on(C2O_SIGUSR1, kernel_pc, 0, 0);
        sys_kill(sys_getpid(), C2O_SIGUSR1);
        return 1;   /* not reached: the restorer exits 99 */
    }
    if (is(mode, "pipe")) {
        int32_t fds[2];
        sys_pipe(fds);
        sys_close(fds[0]);
        sys_write(fds[1], "x", 1);
        return 1;   /* not reached */
    }
    if (is(mode, "wait")) for (;;) sys_sleep_ms(1000);
    /* For the shell's Ctrl-C cases (tests/boot/run.sh): a program whose
     * child runs for ever, and one that catches INT. */
    if (is(mode, "front-child")) {
        static const char *const hog[] = { "hog", "900000", 0 };
        long pid = spawnv("/bin/hog", hog);
        if (pid < 0) fail(N, "spawn", pid);
        print("c2o: user: sigtest: front-child started\n");
        print_flush();
        for (;;) sys_sleep_ms(1000);
    }
    /* Its child starts hog and ends: hog's parent is init then. */
    if (is(mode, "front-orphan") || is(mode, "front-middle")) {
        const char *next[] = { is(mode, "front-orphan") ? "sigtest" : "hog", is(mode, "front-orphan") ? "front-middle" : "900000", 0 };
        long pid = spawnv(is(mode, "front-orphan") ? "/bin/sigtest" : "/bin/hog", next);
        if (pid < 0) fail(N, "spawn", pid);
        if (is(mode, "front-middle")) return 0;
        for (;;) sys_sleep_ms(1000);
    }
    /* A child of the program in front can't take its place. */
    if (is(mode, "front-busy")) {
        int32_t none = 0, me = (int32_t)sys_getpid();
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &none, 4) != C2O_EBUSY) fail(N, "child cleared the front", 0);
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &me, 4) != C2O_EBUSY) fail(N, "child took the front", 0);
        print("c2o: user: sigtest: front-busy: ok\n");
        return 0;
    }
    if (is(mode, "front-catch")) {
        int32_t other = 1, me = (int32_t)sys_getpid();
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &other, 4) != C2O_ESRCH) fail(N, "init put in front", 0);
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &me, 8) != C2O_EINVAL) fail(N, "length", 0);
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, (void *)8, 4) != C2O_EFAULT) fail(N, "bad address", 0);
        if (sys_devctl(0, 0x0402, &me, 4) != C2O_ENOSYS) fail(N, "unknown op", 0);
        if (sys_devctl(0, C2O_DEVCTL_TTY_FOREGROUND, &me, 4)) fail(N, "naming itself", 0);
        long out = sys_open(P("/dev/console"), C2O_O_WRITE);
        if (out < 0 || sys_devctl((int)out, C2O_DEVCTL_TTY_FOREGROUND, &me, 4) != C2O_EBADF) fail(N, "a console only to write", out);
        sys_close((int)out);
        static const char *const busy[] = { "sigtest", "front-busy", 0 };
        on(C2O_SIGINT, count, 0, 0);
        if (spawnv("/bin/sigtest", busy) < 0) fail(N, "spawn", 0);
        while (!hits) sys_sleep_ms(1000);
        print("c2o: user: sigtest: front-catch: Ctrl-C caught\n");
        return 0;
    }
    if (is(mode, "exec-handler")) {
        struct c2o_sigaction ign = { C2O_SIG_IGN, 0, 0, 0 };
        on(C2O_SIGUSR1, count, 0, 0);
        sys_sigaction(C2O_SIGUSR2, &ign, 0);
        static const char *const next[] = { "sigtest", "after-exec", 0 };
        execv("/bin/sigtest", next);
        return 2;
    }
    if (is(mode, "after-exec")) {
        sys_kill(sys_getpid(), C2O_SIGUSR2);   /* still ignored */
        sys_kill(sys_getpid(), C2O_SIGUSR1);   /* default now: the process ends here */
        return 3;
    }
    if (sys_sigaltstack(0x10000, 100) != C2O_EINVAL) fail(N, "small alternate stack", 0);
    long sr = sys_mmap(0, 4 * STK, RW, C2O_MAP_ANON, -1, 0);
    if (sr < 0) fail(N, "mmap", sr);
    basics();
    registers();
    faults();
    interrupts((uint8_t *)sr);
    children();
    print("c2o: user: sigtest ok\n");
    return 0;
}
