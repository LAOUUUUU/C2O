// Arm generic timer: the EL1 virtual timer drives a 100 Hz tick. Our own
// code, written from the Arm ARM chapter D12 (CNTV_CVAL_EL0, CNTV_CTL_EL0,
// CNTVCT_EL0, CNTFRQ_EL0) and the device tree binding for "arm,armv8-timer"
// (interrupt order: secure phys, non-secure phys, virtual, hyp).
#include "driver.h"
#include "irq.h"
#include "kernel.h"
#include "percpu.h"
#include "thread.h"
#include "sysreg.h"
#include "timer.h"
#include "timercheck.h"

namespace {

constexpr uint64_t CTL_ENABLE = 1;

uint64_t interval;
uint32_t timer_intid;
volatile uint64_t ticks;   // counted by the boot CPU

// Each CPU has its own virtual timer and deadline (struct cpu).
void tick(void *) {
    cpu *c = this_cpu();
    uint64_t now = counter_now();
    int ticked = c->next_deadline <= now;   // K11b: else a sleeper's deadline between ticks
    // Count every period that passed, even if the interrupt came late
    // (slow emulation, a paused VM), so ticks always track real time.
    if (ticked) {
        uint64_t missed = (now - c->next_deadline) / interval + 1;
        c->next_deadline += missed * interval;
        if (c->id == 0) ticks = ticks + missed;
    }
    c->timer_irqs = c->timer_irqs + 1;
    sched_tick(ticked);   // drops a wake_at that is due, maybe sets a new one
    timer_program();
}

void start_local() {
    cpu *c = this_cpu();
    c->next_deadline = counter_now() + interval;
    write_sysreg(cntv_cval_el0, c->next_deadline);
    write_sysreg(cntv_ctl_el0, CTL_ENABLE);
}

class Timer final : public Driver {
public:
    Timer() : Driver("timer", "arm,armv8-timer", 20) {}
    int start(const struct fdt *f, int node) override {
        uint32_t intid;
        int edge;
        if (fdt_interrupt(f, node, 2, &intid, &edge)) return -1;
        uint64_t freq = counter_freq();
        if (freq < 1000 * TIMER_HZ) {
            kprintf("c2o: timer: counter frequency %lu Hz is too low\n", static_cast<unsigned long>(freq));
            return -1;
        }
        interval = freq / TIMER_HZ;
        if (irq_register(intid, edge, tick, nullptr)) return -1;
        timer_intid = intid;
        start_local();
        kprintf("c2o: timer: virtual timer INTID %u, counter %lu Hz, %d Hz tick\n", intid,
                static_cast<unsigned long>(freq), TIMER_HZ);
        return 0;
    }
};

Timer driver;

}  // namespace

extern "C" uint64_t counter_now(void) {
    isb();   // don't let the read run ahead of earlier instructions
    return read_sysreg(cntvct_el0);
}

extern "C" uint64_t counter_freq(void) { return read_sysreg(cntfrq_el0); }
// The new deadline must take effect before the EOI, or the still-high
// timer line can fire once more (HVF).
extern "C" void timer_program(void) {
    cpu *c = this_cpu();
    uint64_t at = c->next_deadline;
    if (c->wake_at && c->wake_at < at) at = c->wake_at;
    if (c->budget_at && c->budget_at < at) at = c->budget_at;
    write_sysreg(cntv_cval_el0, at);
    isb();
}

extern "C" uint64_t timer_ticks(void) { return ticks; }
extern "C" uint64_t timer_interrupts(void) { return this_cpu()->timer_irqs; }

// A secondary CPU: its own timer (the PPI is enabled by irq_cpu_init).
extern "C" int timer_cpu_init(void) {
    if (!interval) return -1;
    start_local();
    return 0;
}

// Wait about 300 ms by the counter with interrupts on. The ticks counted
// must match the time that really passed (+-1) and real interrupts must
// have arrived (timercheck.h). A host that stops or slows us only makes it
// take longer; it gives up 3 s after the start.
extern "C" int timer_selftest(void) {
    if (!interval) return -1;
    // Start right after an interrupt, with the counter and the ticks read
    // together (not across a stop by the host).
    uint64_t start, t0, i0;
    for (int tries = 0;; tries++) {
        wfi();
        start = counter_now();
        t0 = ticks;
        i0 = this_cpu()->timer_irqs;
        if (counter_now() - start < interval / 2 || tries == 100) break;
    }
    uint64_t span = counter_freq() * 3 / 10, limit = counter_freq() * 3;
    for (;;) {
        wfi();
        uint64_t before = counter_now() - start;
        uint64_t dt = ticks - t0, di = this_cpu()->timer_irqs - i0;
        uint64_t after = counter_now() - start;
        int r = timer_check(before, dt, after, di, interval, span, limit);
        if (r == TIMER_CHECK_WAIT) continue;
        kprintf("c2o: timer: %lu ticks in %lu ms (%lu interrupts)\n", static_cast<unsigned long>(dt),
                static_cast<unsigned long>(before * 1000 / counter_freq()), static_cast<unsigned long>(di));
        return r == TIMER_CHECK_OK ? 0 : -1;
    }
}

// For the trap-frame IRQ test: the interrupt counter's address.
extern "C" volatile uint64_t *timer_interrupt_counter(void) { return &this_cpu()->timer_irqs; }
