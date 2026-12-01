/* Interrupt layer: one interrupt controller (the "chip") plus a table of
 * handlers by INTID. */
#ifndef C2O_IRQ_H
#define C2O_IRQ_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define IRQ_MAX 1020           /* INTIDs 1020-1023 are special in GICv3 */
#define IRQ_SPURIOUS 1023

typedef void (*irq_handler)(void *ctx);

struct irq_chip {
    const char *name;
    uint32_t (*ack)(void);                          /* INTID; >= IRQ_MAX = none */
    void (*eoi)(uint32_t intid);
    int (*enable)(uint32_t intid, int edge);        /* 0, or -1 if not valid */
    void (*disable)(uint32_t intid);
};

#define IRQ_LEVEL 0
#define IRQ_EDGE  1

void irq_set_chip(const struct irq_chip *chip);
int irq_has_chip(void);
/* edge: IRQ_EDGE or IRQ_LEVEL (from the device tree's interrupt flags). */
int irq_register(uint32_t intid, int edge, irq_handler h, void *ctx);
void irq_handle(void);
uint64_t irq_unhandled(void);

#ifdef __cplusplus
}
#endif
#endif
