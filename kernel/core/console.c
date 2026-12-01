/* kprintf and panic on top of whichever console driver registered. */
#include "kernel.h"
#include "kfmt.h"
#include "mmio.h"
#include "vm.h"

static void (*console_putc)(char c);

void console_set(void (*putc)(char c)) { console_putc = putc; }
int console_ready(void) { return console_putc != 0; }

/* Input queue: filled by the console's interrupt handler, read with
 * interrupts masked so both sides never run at once (one CPU until K4). */
static char inbuf[256];
static volatile unsigned in_head, in_tail;

void console_input(char c) {
    if (in_head - in_tail < sizeof inbuf) inbuf[in_head++ % sizeof inbuf] = c;
}

int console_trygetc(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n msr daifset, #2" : "=r"(daif) : : "memory");
    int c = in_tail != in_head ? (unsigned char)inbuf[in_tail++ % sizeof inbuf] : -1;
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");   /* as the caller had it */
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

int kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = kvfmt(sink, 0, fmt, ap);
    va_end(ap);
    return n;
}

static __attribute__((noreturn)) void halt(void) {
    for (;;) __asm__ volatile("msr daifset, #0xf\n wfe");
}

void panic(const char *fmt, ...) {
    va_list ap;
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
