/* Interrupt layer. Handlers may register before the controller starts;
 * they are enabled as soon as it does. */
#include "irq.h"
#include "kernel.h"
#include "percpu.h"
#include "spinlock.h"

static const struct irq_chip *chip;
static struct { irq_handler h; void *ctx; int edge; } table[IRQ_MAX];
static uint64_t unhandled;
static struct spinlock table_lock = SPINLOCK_INIT("irq", LOCK_RANK_IRQ);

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
    if (intid >= IRQ_MAX || !h) return -1;
    uint64_t f = spin_lock_irqsave(&table_lock);
    int bad = table[intid].h != 0;
    if (!bad) {
        /* Publish the handler before the line can fire (on any CPU). */
        table[intid].ctx = ctx;
        table[intid].edge = edge;
        __atomic_store_n(&table[intid].h, h, __ATOMIC_RELEASE);
        if (chip && chip->enable(intid, edge) != 0) {
            __atomic_store_n(&table[intid].h, (irq_handler)0, __ATOMIC_RELEASE);
            bad = 1;
        }
    }
    spin_unlock_irqrestore(&table_lock, f);
    return bad ? -1 : 0;
}

int irq_cpu_init(void) {
    if (!chip || chip->cpu_init() != 0) return -1;
    uint64_t f = spin_lock_irqsave(&table_lock);
    for (uint32_t i = 0; i < IRQ_PER_CPU; i++)
        if (table[i].h && chip->enable(i, table[i].edge) != 0)
            kprintf("c2o: irq: cpu %u can't enable INTID %u\n", this_cpu()->id, i);
    spin_unlock_irqrestore(&table_lock, f);
    return 0;
}

void irq_send_ipi(unsigned cpu, uint32_t sgi) {
    struct cpu *c = cpu_by_id(cpu);
    if (chip && c && c->online) chip->send_sgi(c->mpidr, sgi);
}

void irq_send_ipi_others(uint32_t sgi) {
    if (chip) chip->send_sgi(~0ull, sgi);
}

void irq_handle(void) {
    if (!chip) panic("interrupt with no interrupt controller");
    for (int n = 0; n < MAX_PER_ENTRY; n++) {
        uint32_t id = chip->ack();
        if (id >= IRQ_MAX) return;   /* special INTID: nothing pending */
        irq_handler h = __atomic_load_n(&table[id].h, __ATOMIC_ACQUIRE);
        if (h) {
            h(table[id].ctx);
        } else {
            unhandled++;
            chip->disable(id);       /* a stuck unhandled line stays quiet */
        }
        chip->eoi(id);
    }
}

uint64_t irq_unhandled(void) { return unhandled; }
