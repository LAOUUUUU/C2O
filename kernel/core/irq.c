/* Interrupt layer. Handlers may register before the controller starts;
 * they are enabled as soon as it does. */
#include "irq.h"
#include "kernel.h"

static const struct irq_chip *chip;
static struct { irq_handler h; void *ctx; int edge; } table[IRQ_MAX];
static uint64_t unhandled;

#define MAX_PER_ENTRY 64   /* bound the loop so one stuck line can't hang us */

void irq_set_chip(const struct irq_chip *c) {
    chip = c;
    for (uint32_t i = 0; i < IRQ_MAX; i++)
        if (table[i].h && chip->enable(i, table[i].edge) != 0) {
            kprintf("c2o: irq: %s can't enable INTID %u\n", chip->name, i);
            table[i].h = 0;
        }
}

int irq_has_chip(void) { return chip != 0; }

int irq_register(uint32_t intid, int edge, irq_handler h, void *ctx) {
    if (intid >= IRQ_MAX || !h || table[intid].h) return -1;
    if (chip && chip->enable(intid, edge) != 0) return -1;
    table[intid].h = h;
    table[intid].ctx = ctx;
    table[intid].edge = edge;
    return 0;
}

void irq_handle(void) {
    if (!chip) panic("interrupt with no interrupt controller");
    for (int n = 0; n < MAX_PER_ENTRY; n++) {
        uint32_t id = chip->ack();
        if (id >= IRQ_MAX) return;   /* special INTID: nothing pending */
        if (table[id].h) {
            table[id].h(table[id].ctx);
        } else {
            unhandled++;
            chip->disable(id);       /* a stuck unhandled line stays quiet */
        }
        chip->eoi(id);
    }
}

uint64_t irq_unhandled(void) { return unhandled; }
