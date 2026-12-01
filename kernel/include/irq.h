/* Interrupt layer: one interrupt controller (the "chip") plus a table of
 * handlers by INTID. */
#ifndef C2O_IRQ_H
#define C2O_IRQ_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define IRQ_MAX 1020           /* INTIDs 1020-1023 are special in GICv3 */
#define IRQ_PER_CPU 32         /* INTIDs 0-15 SGIs, 16-31 PPIs: one per CPU */
#define IRQ_SPURIOUS 1023

typedef void (*irq_handler)(void *ctx);

struct irq_chip {
    const char *name;
    uint32_t (*ack)(void);                          /* INTID; >= IRQ_MAX = none */
    void (*eoi)(uint32_t intid);
    int (*enable)(uint32_t intid, int edge);        /* 0, or -1 if not valid */
    void (*disable)(uint32_t intid);
    int (*cpu_init)(void);                          /* this CPU's interface; 0 or -1 */
    void (*send_sgi)(uint64_t mpidr, uint32_t intid);   /* mpidr ~0: all others */
};

#define IRQ_LEVEL 0
#define IRQ_EDGE  1

void irq_set_chip(const struct irq_chip *chip);
int irq_has_chip(void);
/* edge: IRQ_EDGE or IRQ_LEVEL (from the device tree's interrupt flags). */
int irq_register(uint32_t intid, int edge, irq_handler h, void *ctx);
void irq_handle(void);
uint64_t irq_unhandled(void);
/* On each CPU as it starts (not the boot CPU, which the driver sets up):
 * its interrupt interface, then every SGI/PPI handler registered so far
 * is enabled here too. An SGI/PPI registered after the other CPUs started
 * is only enabled on the CPU that registers it; register them first. SGIs and PPIs are per CPU; SPIs go to the boot CPU. */
int irq_cpu_init(void);
void irq_send_ipi(unsigned cpu, uint32_t sgi);
void irq_send_ipi_others(uint32_t sgi);

#ifdef __cplusplus
}
#endif
#endif
