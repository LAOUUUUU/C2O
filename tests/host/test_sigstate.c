/* Host tests for the signal rules (kernel/core/sigstate.c, K9): masks,
 * picking, defaults, action checks, fault mapping, frame placement and
 * the sanitising of every frame handed back to EL0, plus random operations
 * against a model. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c2o_abi.h"
#include "sigstate.h"
#include "trap.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define BIT(n) C2O_SIGBIT(n)

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static void test_valid_and_defaults(void) {
    CHECK(!sig_valid(0) && sig_valid(1) && sig_valid(63) && !sig_valid(64) && !sig_valid(-1));
    struct c2o_sigaction dfl = { C2O_SIG_DFL, 0, 0, 0 }, ign = { C2O_SIG_IGN, 0, 0, 0 };
    struct c2o_sigaction h = { 0x400000, 0, 0, 0x400100 };
    for (int s = 1; s < C2O_NSIG; s++) {
        int want = s == C2O_SIGCHLD ? SIGACT_IGNORE : SIGACT_TERM;
        CHECK(sig_disposition(s, &dfl) == want);
        CHECK(sig_disposition(s, &ign) == (s == C2O_SIGKILL ? SIGACT_TERM : SIGACT_IGNORE));
        CHECK(sig_disposition(s, &h) == (s == C2O_SIGKILL ? SIGACT_TERM : SIGACT_HANDLER));
    }
}

static void test_pick(void) {
    CHECK(sig_pick(0, 0) == 0);
    CHECK(sig_pick(BIT(15), 0) == 15);
    CHECK(sig_pick(BIT(15) | BIT(2), 0) == 2);
    CHECK(sig_pick(BIT(15) | BIT(2), BIT(2)) == 15);
    CHECK(sig_pick(BIT(15), BIT(15)) == 0);
    CHECK(sig_pick(BIT(63), 0) == 63);
    CHECK(sig_pick(1, 0) == 0);                    /* bit 0 is no signal */
    CHECK(sig_pick(BIT(9), ~0ull) == 9);           /* KILL can't be masked */
}

static void test_mask(void) {
    uint64_t m = 0;
    CHECK(sig_mask_apply(&m, C2O_SIG_BLOCK, BIT(2) | BIT(15)) == 0 && m == (BIT(2) | BIT(15)));
    CHECK(sig_mask_apply(&m, C2O_SIG_UNBLOCK, BIT(2)) == 0 && m == BIT(15));
    CHECK(sig_mask_apply(&m, C2O_SIG_SETMASK, ~0ull) == 0);
    CHECK(!(m & BIT(C2O_SIGKILL)) && !(m & 1) && (m & BIT(63)) && (m & BIT(2)));
    uint64_t before = m;
    CHECK(sig_mask_apply(&m, 3, 0) == -1 && m == before);
    CHECK(sig_mask_apply(&m, -1, 0) == -1 && m == before);
}

static void test_action_check(void) {
    struct c2o_sigaction a = { 0x400000, 0, 0, 0x400100 };
    CHECK(sig_action_check(C2O_SIGTERM, &a) == 0);
    CHECK(sig_action_check(0, &a) == C2O_EINVAL);
    CHECK(sig_action_check(64, &a) == C2O_EINVAL);
    CHECK(sig_action_check(C2O_SIGKILL, &a) == C2O_EINVAL);
    struct c2o_sigaction d = { C2O_SIG_DFL, 0, 0, 0 };
    CHECK(sig_action_check(C2O_SIGKILL, &d) == C2O_EINVAL);   /* can't even be set to its default */
    a.restorer = 0;
    CHECK(sig_action_check(C2O_SIGTERM, &a) == C2O_EINVAL);   /* a handler needs a restorer */
    a.restorer = 0x400100;
    a.handler = USER_TOP;
    CHECK(sig_action_check(C2O_SIGTERM, &a) == C2O_EINVAL);   /* a kernel address */
    a.handler = 0x400000;
    a.restorer = ~0ull;
    CHECK(sig_action_check(C2O_SIGTERM, &a) == C2O_EINVAL);
    a.restorer = 0x400100;
    a.flags = 8;
    CHECK(sig_action_check(C2O_SIGTERM, &a) == C2O_EINVAL);   /* unknown flag */
    a.flags = C2O_SA_ONSTACK | C2O_SA_RESETHAND | C2O_SA_NODEFER;
    CHECK(sig_action_check(C2O_SIGTERM, &a) == 0);
    struct c2o_sigaction i = { C2O_SIG_IGN, 0, 0, 0 };
    CHECK(sig_action_check(C2O_SIGTERM, &i) == 0);
    /* the mask is cleaned when stored */
    struct c2o_sigaction m = { 0x400000, ~0ull, 0, 0x400100 };
    sig_action_clean(&m);
    CHECK(m.mask == (~0ull & ~1ull & ~BIT(C2O_SIGKILL)));
}

static void test_handler_mask(void) {
    struct c2o_sigaction a = { 0x400000, BIT(3), 0, 0x400100 };
    CHECK(sig_handler_mask(BIT(10), 15, &a) == (BIT(10) | BIT(3) | BIT(15)));
    a.flags = C2O_SA_NODEFER;
    CHECK(sig_handler_mask(BIT(10), 15, &a) == (BIT(10) | BIT(3)));
}

static uint64_t esr(uint32_t ec, uint32_t iss) { return (uint64_t)ec << 26 | 1u << 25 | iss; }

static void test_fault_map(void) {
    int code = -1;
    CHECK(sig_from_fault(esr(EC_DABT_LOWER, 0x07), &code) == C2O_SIGSEGV && code == C2O_SI_FAULT);
    CHECK(sig_from_fault(esr(EC_DABT_LOWER, 0x0f | 1 << 6), &code) == C2O_SIGSEGV);
    CHECK(sig_from_fault(esr(EC_IABT_LOWER, 0x0d), &code) == C2O_SIGSEGV);
    CHECK(sig_from_fault(esr(EC_DABT_LOWER, 0x21), &code) == C2O_SIGBUS);   /* alignment fault */
    CHECK(sig_from_fault(esr(EC_PC_ALIGN, 0), &code) == C2O_SIGBUS);
    CHECK(sig_from_fault(esr(EC_SP_ALIGN, 0), &code) == C2O_SIGBUS);
    CHECK(sig_from_fault(esr(EC_UNKNOWN, 0), &code) == C2O_SIGILL);
    CHECK(sig_from_fault(esr(0x18, 0), &code) == C2O_SIGILL);             /* MSR/MRS */
    CHECK(sig_from_fault(esr(0x01, 0), &code) == C2O_SIGILL);             /* WFI/WFE */
    CHECK(sig_from_fault(esr(EC_BRK64, 0xf000), &code) == C2O_SIGTRAP);
    CHECK(sig_from_fault(esr(EC_FPAC, 0), &code) == C2O_SIGILL);
    CHECK(sig_from_fault(esr(EC_SVC64, 0), &code) == 0);                  /* never a fault */
    CHECK(sig_from_fault(esr(EC_SERROR, 0), &code) == 0);
    CHECK(sig_from_fault(esr(0x2c, 0), &code) == C2O_SIGFPE);             /* trapped FP exception */
}

static void test_frame_place(void) {
    uint64_t sz = sizeof(struct c2o_sigframe);
    CHECK(sz % 16 == 0);
    CHECK(sig_frame_addr(0x7ffff000, 0, 0, 0, sz) == ((0x7ffff000 - sz) & ~15ull));
    CHECK(sig_frame_addr(0x7ffff008, 0, 0, 0, sz) % 16 == 0);
    /* on the alternate stack, top down */
    uint64_t base = 0x50000000, size = 0x4000;
    CHECK(sig_frame_addr(0x7ffff000, base, size, 1, sz) == ((base + size - sz) & ~15ull));
    /* already on it: stay below the current sp */
    CHECK(sig_frame_addr(base + 0x2000, base, size, 1, sz) == ((base + 0x2000 - sz) & ~15ull));
    /* no alternate stack set: the normal stack */
    CHECK(sig_frame_addr(0x7ffff000, 0, 0, 1, sz) == ((0x7ffff000 - sz) & ~15ull));
    /* no room: 0 */
    CHECK(sig_frame_addr(USER_MIN + 16, 0, 0, 0, sz) == 0);
    CHECK(sig_frame_addr(8, 0, 0, 0, sz) == 0);
    CHECK(sig_frame_addr(USER_TOP + 0x10000, 0, 0, 0, sz) == 0);          /* sp in the kernel half */
    CHECK(sig_frame_addr(base + 0x100, base, size, 1, sz) == 0);         /* the alt stack is full */
    /* an unaligned alternate stack: aligning down must not leave it */
    CHECK(sig_frame_addr(0x7ffff000, 0x50000008, sz + 4, 1, sz) == 0);
    CHECK(sig_frame_addr(0x7ffff000, 0x50000008, sz + 8, 1, sz) == 0x50000010);
}

static void test_uc_roundtrip(void) {
    struct trap_frame f, g;
    for (int i = 0; i < 31; i++) f.x[i] = 0x1000 + (uint64_t)i;
    f.sp_el0 = 0x7fff0000;
    f.elr = 0x400004;
    f.spsr = 0x60000000 | 0x3c5;   /* Z C set, plus DAIF and EL1h that must never come back */
    f.esr = 0x5600c200;
    f.far = 0x1234;
    struct c2o_ucontext uc;
    memset(&uc, 0x55, sizeof uc);
    sig_uc_from_frame(&uc, &f, BIT(7));
    CHECK(uc.x[5] == 0x1005 && uc.sp == 0x7fff0000 && uc.pc == 0x400004 && uc.pstate == 0x60000000);
    CHECK(uc.sigmask == BIT(7) && uc.flags == 0);
    memset(&g, 0, sizeof g);
    g.esr = 7;
    CHECK(sig_uc_to_frame(&g, &uc) == 0);
    CHECK(g.x[30] == 0x101e && g.sp_el0 == 0x7fff0000 && g.elr == 0x400004 && g.spsr == 0x60000000 && g.esr == 7);
    /* everything but NZCV is dropped */
    uc.pstate = ~0ull;
    CHECK(sig_uc_to_frame(&g, &uc) == 0 && g.spsr == 0xf0000000ull);
    uc.pstate = 0x5;               /* EL1h asked for */
    CHECK(sig_uc_to_frame(&g, &uc) == 0 && g.spsr == 0);
    /* a pc that isn't a user address: refused, frame untouched */
    struct trap_frame keep = g;
    uc.pc = USER_TOP;
    CHECK(sig_uc_to_frame(&g, &uc) == -1 && !memcmp(&g, &keep, sizeof g));
    uc.pc = 0xffff000040200000ull;
    CHECK(sig_uc_to_frame(&g, &uc) == -1 && !memcmp(&g, &keep, sizeof g));
    uc.pc = 0x400000;
    uc.flags = 1;
    CHECK(sig_uc_to_frame(&g, &uc) == -1 && !memcmp(&g, &keep, sizeof g));
}

static void test_sanitize(void) {
    struct trap_frame f;
    memset(&f, 0, sizeof f);
    f.elr = 0x400000;
    f.spsr = ~0ull;
    CHECK(sig_frame_sanitize(&f) == 0 && f.spsr == 0xf0000000ull);
    f.spsr = 0x3c5;
    CHECK(sig_frame_sanitize(&f) == 0 && f.spsr == 0);
    f.elr = USER_TOP - 4;
    CHECK(sig_frame_sanitize(&f) == 0);
    f.elr = USER_TOP;
    CHECK(sig_frame_sanitize(&f) == -1);
    f.elr = ~0ull;
    CHECK(sig_frame_sanitize(&f) == -1);
}

/* Random mask operations and picks against a model with plain loops. */
static void test_random(void) {
    uint64_t mask = 0, model = 0;
    for (int i = 0; i < 200000; i++) {
        int how = (int)(rnd() % 4);
        uint64_t set = rnd() & rnd();
        int r = sig_mask_apply(&mask, how, set);
        if (how == C2O_SIG_BLOCK) model |= set;
        else if (how == C2O_SIG_UNBLOCK) model &= ~set;
        else if (how == C2O_SIG_SETMASK) model = set;
        model &= ~(1ull | BIT(C2O_SIGKILL));
        CHECK(r == (how <= 2 ? 0 : -1));
        CHECK(mask == model);
        uint64_t pending = rnd() & rnd() & rnd();
        int want = 0;
        for (int s = 1; s < C2O_NSIG && !want; s++)
            if ((pending & BIT(s)) && (!(mask & BIT(s)) || s == C2O_SIGKILL)) want = s;
        CHECK(sig_pick(pending, mask) == want);
        if (fails > 20) return;
    }
}

int main(void) {
    test_valid_and_defaults();
    test_pick();
    test_mask();
    test_action_check();
    test_handler_mask();
    test_fault_map();
    test_frame_place();
    test_uc_roundtrip();
    test_sanitize();
    test_random();
    printf("test_sigstate: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
