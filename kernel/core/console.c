/* kprintf and panic on top of whichever console driver registered. Every
 * kprintf byte also goes into the log ring (klog.c); a panic ends with the
 * panic QR code (panic_qr.c), printed through the raw path. */
#include "kernel.h"
#include "klog.h"
#include "panic.h"
#include "panic_payload.h"
#include "percpu.h"
#include "kfmt.h"
#include "irq.h"
#include "mmio.h"
#include "spinlock.h"
#include "thread.h"
#include "vm.h"

static void (*console_putc)(char c);
static void (*console_screen)(char c);   /* G4: the text console on the display */

void console_set(void (*putc)(char c)) { console_putc = putc; }
void console_set_screen(void (*putc)(char c)) { console_screen = putc; }
int console_ready(void) { return console_putc != 0; }

/* Input goes to tty.c (console_input). */
static struct spinlock out_lock = SPINLOCK_INIT("console-out", LOCK_RANK_CONSOLE_OUT);
static volatile int panicking = -1;   /* the CPU that panicked */

#ifdef C2O_EARLY_UART
/* Through the boot tables' device window (kmain runs with the MMU on). */
static void early_putc(char c) { mmio_write32(DEVICE_VBASE + C2O_EARLY_UART, (uint8_t)c); }
#endif

static void sink(void *ctx, char c) {
    (void)ctx;
    /* The screen gets the same bytes as the UART, never during a panic
     * (the panic screen takes over; its lock may be held by a stopped CPU). */
    void (*screen)(char) = console_screen;
    if (screen && panicking < 0) {
        if (c == '\n') screen('\r');
        screen(c);
    }
    void (*out)(char) = console_putc;
#ifdef C2O_EARLY_UART
    if (!out) out = early_putc;   /* panics before the console still show */
#endif
    if (!out) return;
    if (c == '\n') out('\r');
    out(c);
}

/* kprintf's sink: the log ring, then the console. */
static void sink_log(void *ctx, char c) {
    klog_putc(c);
    sink(ctx, c);
}

/* The panic QR code's output: straight to the console, no lock, no log. */
static void raw_out(char c) { sink(0, c); }

/* One kprintf's output stays together. After a panic only the panicking
 * CPU prints, without the lock (it may have died holding it). */
int kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n;
    if (panicking >= 0) {
        n = (panicking == (int)this_cpu()->id) ? kvfmt(sink_log, 0, fmt, ap) : 0;
    } else {
        uint64_t f = spin_lock_irqsave(&out_lock);
        n = kvfmt(sink_log, 0, fmt, ap);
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
    if (!__atomic_compare_exchange_n(&panicking, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (none != me) halt();
        return;                           /* again on this CPU: already done */
    }
    panic_qr_mark();                      /* the QR code's log ends here */
    if (sched_running()) irq_send_ipi_others(SGI_STOP);
}

void stop_this_cpu(void) { halt(); }

/* c2o.test=panic-qr-locked: panic while this CPU holds the console lock,
 * as a panic inside the console driver would. The report and its QR code
 * must still come out (they never take the lock). */
void console_test_panic_locked(void) {
    (void)spin_lock_irqsave(&out_lock);
    panic("deliberate panic while holding the console lock");
}

static char panic_msg[PANIC_MSG_MAX];   /* the panicking CPU's message, for the QR code */

void panic(const char *fmt, ...) {
    va_list ap, ap2;
    panic_begin();
    kprintf("\nC2O PANIC: ");
    va_start(ap, fmt);
    va_copy(ap2, ap);
    kvfmt(sink_log, 0, fmt, ap);
    va_end(ap);
    kprintf("\n");
    int n = kvsnprintf(panic_msg, sizeof panic_msg, fmt, ap2);
    va_end(ap2);
    if (n < 0) n = 0;
    int cut = (size_t)n >= sizeof panic_msg;       /* the report says so (flag 2) */
    if (cut) n = sizeof panic_msg - 1;
    panic_qr_emit(panic_msg, (size_t)n, cut, 0, 0, raw_out);
    halt();
}

void panic_fault(const struct trap_frame *f, uint64_t vector, const char *msg) {
    panic_begin();
    kprintf("\nC2O PANIC: %s\n", msg);
    panic_qr_emit(msg, strlen(msg), 0, f, vector, raw_out);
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
