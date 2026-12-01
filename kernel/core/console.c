/* kprintf and panic on top of whichever console driver registered. */
#include "kernel.h"
#include "percpu.h"
#include "kfmt.h"
#include "irq.h"
#include "mmio.h"
#include "spinlock.h"
#include "thread.h"
#include "vm.h"

static void (*console_putc)(char c);

void console_set(void (*putc)(char c)) { console_putc = putc; }
int console_ready(void) { return console_putc != 0; }

/* Input queue: filled by the console's interrupt handler (on the CPU the
 * UART's SPI is routed to), read from any CPU; both sides take in_lock. */
static struct spinlock in_lock = SPINLOCK_INIT("console-in", LOCK_RANK_CONSOLE_IN);
static struct spinlock out_lock = SPINLOCK_INIT("console-out", LOCK_RANK_CONSOLE_OUT);
static char inbuf[256];
static unsigned in_head, in_tail;
static volatile int panicking = -1;   /* the CPU that panicked */

void console_input(char c) {
    uint64_t f = spin_lock_irqsave(&in_lock);
    if (in_head - in_tail < sizeof inbuf) inbuf[in_head++ % sizeof inbuf] = c;
    spin_unlock_irqrestore(&in_lock, f);
}

int console_trygetc(void) {
    uint64_t f = spin_lock_irqsave(&in_lock);
    int c = in_tail != in_head ? (unsigned char)inbuf[in_tail++ % sizeof inbuf] : -1;
    spin_unlock_irqrestore(&in_lock, f);
    return c;
}

#ifdef C2O_EARLY_UART
/* Through the boot tables' device window (kmain runs with the MMU on). */
static void early_putc(char c) { mmio_write32(DEVICE_VBASE + C2O_EARLY_UART, (uint8_t)c); }
#endif

static void sink(void *ctx, char c) {
    (void)ctx;
    void (*out)(char) = console_putc;
#ifdef C2O_EARLY_UART
    if (!out) out = early_putc;   /* panics before the console still show */
#endif
    if (!out) return;
    if (c == '\n') out('\r');
    out(c);
}

/* One kprintf's output stays together. After a panic only the panicking
 * CPU prints, without the lock (it may have died holding it). */
int kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n;
    if (panicking >= 0) {
        n = (panicking == (int)this_cpu()->id) ? kvfmt(sink, 0, fmt, ap) : 0;
    } else {
        uint64_t f = spin_lock_irqsave(&out_lock);
        n = kvfmt(sink, 0, fmt, ap);
        spin_unlock_irqrestore(&out_lock, f);
    }
    va_end(ap);
    return n;
}

/* Raw bytes (user programs' output), kept together like one kprintf. */
void console_write(const char *s, size_t n) {
    if (panicking >= 0) return;
    uint64_t f = spin_lock_irqsave(&out_lock);
    for (size_t i = 0; i < n; i++) sink(0, s[i]);
    spin_unlock_irqrestore(&out_lock, f);
}

static __attribute__((noreturn)) void halt(void) {
    for (;;) __asm__ volatile("msr daifset, #0xf\n wfe");
}

/* Stop the other CPUs (SGI_STOP) and keep the console to ourselves. If two
 * CPUs fail at once, the second just stops. */
void panic_begin(void) {
    __asm__ volatile("msr daifset, #0xf" : : : "memory");
    int me = (int)this_cpu()->id, none = -1;
    if (!__atomic_compare_exchange_n(&panicking, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) &&
        none != me)
        halt();
    if (sched_running()) irq_send_ipi_others(SGI_STOP);
}

void stop_this_cpu(void) { halt(); }

void panic(const char *fmt, ...) {
    va_list ap;
    panic_begin();
    kprintf("\nC2O PANIC: ");
    va_start(ap, fmt);
    kvfmt(sink, 0, fmt, ap);
    va_end(ap);
    kprintf("\n");
    halt();
}

/* For failures before any console exists. Prints only on boards with a
 * known early UART (C2O_EARLY_UART, set by the Makefile for QEMU virt). */
void early_panic(const char *msg) {
#ifdef C2O_EARLY_UART
    for (const char *p = "\r\nC2O PANIC: "; *p; p++) early_putc(*p);
    for (const char *p = msg; *p; p++) early_putc(*p);
    early_putc('\r');
    early_putc('\n');
#else
    (void)msg;
#endif
    halt();
}
