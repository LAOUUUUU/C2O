/* Core kernel services shared by C and C++ code. */
#ifndef C2O_KERNEL_H
#define C2O_KERNEL_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

int kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_set(void (*putc)(char c));
/* G4: a second output, the text console on the display. Called with the
 * console's output lock held (interrupts off): it must not sleep, wake
 * threads or take a lock ranked at or below LOCK_RANK_CONSOLE_OUT. */
void console_set_screen(void (*putc)(char c));
int console_ready(void);
void console_write(const char *s, size_t n);   /* raw bytes, one piece */
void console_input(char c);     /* called by the console driver's interrupt (tty.c) */
__attribute__((noreturn)) void panic(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));
__attribute__((noreturn)) void early_panic(const char *msg);
void panic_begin(void);          /* before a fatal report: stop other CPUs */
__attribute__((noreturn)) void stop_this_cpu(void);

static inline uint64_t current_el(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
    return (v >> 2) & 3;
}

void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);

#ifdef __cplusplus
}
#endif
#endif
