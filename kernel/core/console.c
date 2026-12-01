/* kprintf and panic on top of whichever console driver registered. */
#include "kernel.h"
#include "kfmt.h"
#include "mmio.h"

static void (*console_putc)(char c);

void console_set(void (*putc)(char c)) { console_putc = putc; }
int console_ready(void) { return console_putc != 0; }

static void sink(void *ctx, char c) {
    (void)ctx;
    if (!console_putc) return;
    if (c == '\n') console_putc('\r');
    console_putc(c);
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

/* Only for failures before any console exists: QEMU virt's PL011. */
void early_panic(const char *msg) {
    const uintptr_t uart = 0x09000000;
    for (const char *p = "\r\nC2O PANIC: "; *p; p++) mmio_write32(uart, (uint8_t)*p);
    for (const char *p = msg; *p; p++) mmio_write32(uart, (uint8_t)*p);
    mmio_write32(uart, '\r');
    mmio_write32(uart, '\n');
    halt();
}
