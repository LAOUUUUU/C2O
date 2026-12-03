/* Exception dispatch from vectors.S. Our own code, written from the Arm ARM
 * (ESR_EL1 encoding, D23.2.41; vector offsets, D1.10.2). */
#include "c2o_abi.h"
#include "harden.h"
#include "irq.h"
#include "kernel.h"
#include "panic.h"
#include "percpu.h"
#include "process.h"
#include "thread.h"
#include "trap.h"
#include "uthread.h"

#define TEST_BRK_RESUME 0x77   /* BRK #0x77: step over it (trap_frame_selftest) */
#define TEST_FRAME_FLIP 0xffff0000ull   /* vectors.S expects bits 31:16 flipped */
#define TEST_NZCV_FLIP  0xf0000000ull   /* and the N Z C V flags inverted */

int trap_test_mode;   /* set only while a boot self-test runs */

static const char *const kinds[] = { "sync", "irq", "fiq", "serror" };
static const char *const sources[] = { "EL1t", "EL1h", "EL0 (AArch64)", "EL0 (AArch32)" };

static const char *ec_name(uint32_t ec) {
    switch (ec) {
    case EC_UNKNOWN:    return "unknown reason (undefined instruction)";
    case EC_SVC64:      return "SVC instruction";
    case EC_FPAC:       return "pointer authentication failure";
    case EC_IABT_LOWER:
    case EC_IABT_SAME:  return "instruction abort";
    case EC_PC_ALIGN:   return "PC alignment fault";
    case EC_DABT_LOWER:
    case EC_DABT_SAME:  return "data abort";
    case EC_SP_ALIGN:   return "SP alignment fault";
    case EC_SERROR:     return "SError";
    case EC_BRK64:      return "BRK instruction";
    default:            return "other";
    }
}

static __attribute__((noreturn)) void report(struct trap_frame *f, uint64_t vector) {
    uint32_t ec = (uint32_t)(f->esr >> 26);
    panic_begin();
    struct thread *t = this_cpu()->current;
    if (t) kprintf("\nc2o: cpu %u, thread '%s'", this_cpu()->id, t->name);
    kprintf("\nC2O EXCEPTION: %s from %s\n", kinds[vector & 3], sources[(vector >> 2) & 3]);
    kprintf("  ESR 0x%016lx ELR %p FAR %p SPSR 0x%lx\n", (unsigned long)f->esr,
            (void *)f->elr, (void *)f->far, (unsigned long)f->spsr);
    kprintf("  class 0x%02x: %s", ec, ec_name(ec));
    if (ec == EC_DABT_SAME || ec == EC_DABT_LOWER)
        kprintf(" (%s, fault status 0x%02lx)", (f->esr >> 6) & 1 ? "write" : "read",
                (unsigned long)(f->esr & 0x3f));
    kprintf("\n");
    /* Say what the hardening features mean when they are what stopped us. */
    uint64_t top = f->elr >> 48;
    int from_el1 = ((vector >> 2) & 3) < 2;
    if (from_el1 && pauth_on() && (ec == EC_FPAC || (ec == EC_IABT_SAME && top != 0xffff && top != 0)))
        kprintf("  c2o: a return address failed pointer authentication (forged or corrupted)%s\n",
                ec == EC_FPAC ? "" : ", seen at the jump (no FPAC)");
    if (from_el1 && pan_level() && ec == EC_DABT_SAME && (f->esr & 0x3c) == 0x0c && f->far < USER_TOP)
        kprintf("  c2o: the kernel touched user memory directly (PAN); use copy_from_user/copy_to_user\n");
    for (int i = 0; i < 31; i += 2) {
        if (i == 30) kprintf("  x30 %p  sp_el0 %p\n", (void *)f->x[30], (void *)f->sp_el0);
        else kprintf("  x%-2d %p  x%-2d %p\n", i, (void *)f->x[i], i + 1, (void *)f->x[i + 1]);
    }
    panic_fault(f, vector, "unhandled exception");   /* + the QR code, registers in it */
}

void trap_entry(struct trap_frame *f, uint64_t vector) {
    uint64_t kind = vector & 3, src = vector >> 2;
    if (src >= 2) {                       /* from EL0: a user process */
        if (ktest_el0_mode) ktest_el0_entry(f);   /* boot tests only (ktest_harden.c) */
        if (src == 2 && kind == 1) {
            irq_handle();
        } else if (src == 2 && kind == 0 && (f->esr >> 26) == EC_SVC64) {
            syscall_entry(f);
        } else {
            user_fault(f, vector);        /* kills the process, never the kernel */
        }
        /* A switch that came due runs before EL0 does; then (K9) a kill or
         * a signal for this thread is seen to. */
        uthread_return_check(f);
        return;
    }
    if (src == 1 && kind == 1) {          /* IRQ while in the kernel */
        irq_handle();
        sched_irq_exit();                 /* may switch threads; we return later */
        return;
    }
    if (src == 1 && kind == 0) {
        uint32_t ec = (uint32_t)(f->esr >> 26);
        if (trap_test_mode && ec == EC_BRK64 && (f->esr & 0xffff) == TEST_BRK_RESUME) {
            /* Change every saved register, the flags and sp_el0, so the test
             * can tell state restored from the frame from state the handler
             * never touched. */
            for (int i = 0; i < 31; i++) f->x[i] ^= TEST_FRAME_FLIP;
            f->spsr ^= TEST_NZCV_FLIP;
            f->sp_el0 ^= TEST_FRAME_FLIP;
            f->elr += 4;
            return;
        }
    }
    report(f, vector);
}

/* From vectors.S when an exception's frame would have landed in a stack
 * guard: we're on this CPU's exception stack now. */
void trap_overflow(struct trap_frame *f, uint64_t vector, uint64_t old_sp) {
    panic_begin();
    struct thread *t = this_cpu()->current;
    kprintf("\nC2O EXCEPTION: kernel stack overflow on cpu %u in thread '%s' (sp %p",
            this_cpu()->id, t ? t->name : "boot", (void *)old_sp);
    if (t) kprintf(", stack %p-%p", (void *)t->stack_bottom, (void *)t->stack_top);
    kprintf(")\n");
    /* Say whether the frame really would have gone past the stack. */
    uint64_t frame = old_sp - sizeof(struct trap_frame);
    if (t && frame < t->stack_bottom)
        kprintf("c2o: the trap frame would start %lu bytes into the guard%s\n",
                (unsigned long)(t->stack_bottom - frame),
                /* the first fault in the guard, not one nested inside it */
                t->stack_bottom - frame <= 2 * sizeof(struct trap_frame) ? " (first frame)" : "");
    else if (t)
        kprintf("c2o: but the trap frame fits the stack: wrong overflow check\n");
    report(f, vector);
}
