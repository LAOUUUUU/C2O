/* Interrupt layer. Handlers may register before the controller starts;
 * they are enabled as soon as it does. */
#include "irq.h"
#include "kernel.h"

static const struct irq_chip *chip;
static struct { irq_handler h; void *ctx; } table[IRQ_MAX];
static uint64_t unhandled;

void irq_set_chip(const struct irq_chip *c) {
    chip = c;
    for (uint32_t i = 0; i < IRQ_MAX; i++)
        if (table[i].h) chip->enable(i);
}

int irq_register(uint32_t intid, irq_handler h, void *ctx) {
    if (intid >= IRQ_MAX || !h || table[intid].h) return -1;
    table[intid].h = h;
    table[intid].ctx = ctx;
    if (chip) chip->enable(intid);
    return 0;
}

void irq_handle(void) {
    if (!chip) panic("interrupt with no interrupt controller");
    for (;;) {
        uint32_t id = chip->ack();
        if (id >= IRQ_MAX) return;   /* spurious: nothing pending */
        if (table[id].h) table[id].h(table[id].ctx);
        else unhandled++;
        chip->eoi(id);
    }
}

uint64_t irq_unhandled(void) { return unhandled; }
