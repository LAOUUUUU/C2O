/* Panics with a QR code: the panic report (message, registers, build,
 * uptime, the log before the panic) as a getc2o.com/panic URL, drawn on the
 * serial console and, once a display driver registers, on the screen.
 * See docs/modules/panic.md. Our own code. */
#ifndef C2O_PANIC_H
#define C2O_PANIC_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct trap_frame;
struct qr_code;
struct fdt;

/* A fatal exception: prints "C2O PANIC: msg", then the QR code with the
 * frame's registers in it, and halts. For trap.c's fault reports. */
__attribute__((noreturn)) void panic_fault(const struct trap_frame *f, uint64_t vector, const char *msg);

/* Boot options from /chosen/bootargs:
 *   c2o.panic_qr=0|off       no QR code
 *   c2o.panic_qr=1|on        black on white with ANSI colours (default)
 *   c2o.panic_qr=plain       no escapes: light modules drawn as blocks,
 *                            for light-on-dark terminals without colour
 *   c2o.panic_qr_max=N       largest version, 1-40 (default
 *                            PANIC_QR_DEFAULT_MAX; bigger = more log
 *                            lines but a bigger code on the screen) */
#define PANIC_QR_DEFAULT_MAX 15         /* 77 modules: 85 x 43 characters */
void panic_qr_init(const struct fdt *f);

/* Called by panic_begin on the CPU that won: the log carried in the code
 * ends here, so the panic's own report lines aren't in it twice. */
void panic_qr_mark(void);

/* Build and print the code through out (a raw, lock-free console path).
 * cut: the caller already shortened msg (flag 2 in the report).
 * Panicking CPU only; a second call (a panic inside the QR code) prints one
 * line and returns at once. */
void panic_qr_emit(const char *msg, size_t len, int cut, const struct trap_frame *f, uint64_t vector,
                   void (*out)(char));

/* A screen that can show the code: set by a display driver (QEMU ramfb or
 * virtio-gpu, later). draw runs on the panicking CPU with interrupts off
 * and the other CPUs stopped, after the serial copy: it must not take
 * locks, allocate, sleep or wait for interrupts. Modules are
 * qr_module(q, x, y), q->size a side; leave a light border of 4 modules. */
struct panic_screen {
    const char *name;
    void (*draw)(const struct qr_code *q, const char *caption);
};
void panic_screen_set(const struct panic_screen *s);

extern volatile int panic_qr_test_nested;   /* c2o.test=panic-qr-nested */
__attribute__((noreturn)) void console_test_panic_locked(void);   /* c2o.test=panic-qr-locked */

#ifdef __cplusplus
}
#endif
#endif
