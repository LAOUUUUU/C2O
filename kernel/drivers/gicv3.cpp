// GICv3 interrupt controller. Our own code, written from the Arm Generic
// Interrupt Controller Architecture Specification v3/v4 (IHI 0069):
// distributor (GICD), this CPU's redistributor (GICR), and the CPU interface
// through ICC_* system registers. All interrupts go to Group 1 (IRQ at EL1).
#include "driver.h"
#include "irq.h"
#include "kernel.h"
#include "gic_sgi.h"
#include "mmio.h"
#include "percpu.h"
#include "spinlock.h"
#include "sysreg.h"
#include "vm.h"

namespace {

// Distributor
// Distributor (the same offsets are used in the redistributor's SGI frame
// for INTIDs 0-31)
constexpr uintptr_t GICD_CTLR = 0x0000, GICD_TYPER = 0x0004, GICD_IGROUPR = 0x0080,
                    GICD_ISENABLER = 0x0100, GICD_ICENABLER = 0x0180, GICD_ICPENDR = 0x0280,
                    GICD_ICACTIVER = 0x0380, GICD_IPRIORITYR = 0x0400, GICD_ICFGR = 0x0c00,
                    GICD_IROUTER = 0x6000, GICD_PIDR2 = 0xffe8;
// GICD_CTLR. With DS=1 (one security state, e.g. QEMU without EL3): bit 1
// EnableGrp1, bit 4 ARE. In the non-secure view of a GIC with two security
// states (DS=0): bit 0 EnableGrp1, bit 1 EnableGrp1A, bit 4 ARE_NS.
constexpr uint32_t CTLR_BIT0 = 1 << 0, CTLR_BIT1 = 1 << 1, CTLR_ARE = 1 << 4,
                   CTLR_DS = 1 << 6, CTLR_RWP = 1u << 31;
// Redistributor: RD_base, then SGI_base 64 KiB later
constexpr uintptr_t GICR_CTLR = 0x0000, GICR_TYPER = 0x0008, GICR_WAKER = 0x0014,
                    SGI_BASE = 0x10000;
constexpr uint32_t GICR_CTLR_RWP = 1 << 3;
constexpr uint32_t WAKER_PROCESSOR_SLEEP = 1 << 1, WAKER_CHILDREN_ASLEEP = 1 << 2;
constexpr uint64_t TYPER_VLPIS = 1 << 1, TYPER_LAST = 1 << 4;
// Every interrupt gets the same priority for now: 0x80, the middle of the
// range, below the mask (PMR 0xff) so all are delivered.
constexpr uint32_t PRIORITY_X4 = 0x80808080;
constexpr int SPIN = 1000000;

uintptr_t gicd, gicr_base, gicr_size;
uint32_t lines;
spinlock lock = SPINLOCK_INIT("gic", LOCK_RANK_GIC);

uintptr_t my_gicr() { return this_cpu()->gicr; }

// Wait for a register's "write pending" bit to clear; false on timeout.
bool wait_clear(uintptr_t reg, uint32_t bit) {
    for (int i = 0; i < SPIN; i++)
        if (!(mmio_read32(reg) & bit)) return true;
    return false;
}
bool wait_rwp() { return wait_clear(gicd + GICD_CTLR, CTLR_RWP); }

// The isb keeps the handler's reads after the acknowledgement: an MSI's
// handler reads only RAM, and a used index read too early would miss the
// very buffer the message was for (edge: it doesn't come again).
uint32_t ack() {
    uint32_t id = static_cast<uint32_t>(read_sysreg(S3_0_C12_C12_0) & 0xffffff);   // ICC_IAR1_EL1
    isb();
    return id;
}
void eoi(uint32_t id) { write_sysreg(S3_0_C12_C12_1, id); }                               // ICC_EOIR1_EL1

// The frame holding INTID id's registers: this CPU's SGI frame for 0-31.
uintptr_t frame_for(uint32_t id) { return id < 32 ? my_gicr() + SGI_BASE : gicd; }

bool settle(uint32_t id) {
    return id < 32 ? wait_clear(my_gicr() + GICR_CTLR, GICR_CTLR_RWP) : wait_rwp();
}

int enable(uint32_t id, int edge) {
    if (id >= lines) return -1;
    uint64_t f = spin_lock_irqsave(&lock);
    uintptr_t fr = frame_for(id);
    if (id >= 16) {   // SGIs are always edge-triggered (their ICFGR bits are read-only)
        // Trigger: two bits per INTID, the upper one set for edge.
        uintptr_t cfg = fr + GICD_ICFGR + 4 * (id / 16);
        uint32_t shift = 2 * (id % 16) + 1;
        mmio_write32(cfg, (mmio_read32(cfg) & ~(1u << shift)) | (edge ? 1u << shift : 0));
    }
    mmio_write32(fr + GICD_ISENABLER + 4 * (id / 32), 1u << (id % 32));
    settle(id);
    spin_unlock_irqrestore(&lock, f);
    return 0;
}

void disable(uint32_t id) {
    if (id >= lines) return;
    uint64_t f = spin_lock_irqsave(&lock);
    mmio_write32(frame_for(id) + GICD_ICENABLER + 4 * (id / 32), 1u << (id % 32));
    settle(id);
    spin_unlock_irqrestore(&lock, f);
}

int fail(const char *why) {
    kprintf("c2o: gicv3: %s\n", why);
    return -1;
}

// MPIDR affinity in the packed form GICR_TYPER uses (Aff3.Aff2.Aff1.Aff0).
uint32_t my_affinity() {
    uint64_t m = read_sysreg(mpidr_el1);
    return static_cast<uint32_t>(((m >> 32) & 0xff) << 24 | (m & 0xffffff));
}

uint64_t my_irouter() {
    uint64_t m = read_sysreg(mpidr_el1);
    return (m & 0xff00ffffffull);   // Aff3 at 39:32, Aff2.Aff1.Aff0 at 23:0
}

// This CPU's side: find and wake its redistributor, set up its SGIs and
// PPIs (Group 1, disabled, not pending or active, one priority) and turn
// on its CPU interface. Runs on every CPU.
int cpu_init() {
    uintptr_t rd = gicr_base, found = 0;
    while (rd < gicr_base + gicr_size) {
        uint64_t typer = mmio_read64(rd + GICR_TYPER);
        if (static_cast<uint32_t>(typer >> 32) == my_affinity()) { found = rd; break; }
        if (typer & TYPER_LAST) break;
        rd += (typer & TYPER_VLPIS) ? 0x40000 : 0x20000;
    }
    if (!found) return fail("no redistributor for this cpu");
    this_cpu()->gicr = found;
    mmio_write32(found + GICR_WAKER, mmio_read32(found + GICR_WAKER) & ~WAKER_PROCESSOR_SLEEP);
    if (!wait_clear(found + GICR_WAKER, WAKER_CHILDREN_ASLEEP)) return fail("redistributor didn't wake");

    uintptr_t sgi = found + SGI_BASE;
    mmio_write32(sgi + GICD_IGROUPR, 0xffffffff);
    mmio_write32(sgi + GICD_ICENABLER, 0xffffffff);
    mmio_write32(sgi + GICD_ICPENDR, 0xffffffff);
    mmio_write32(sgi + GICD_ICACTIVER, 0xffffffff);
    for (uint32_t i = 0; i < 32; i += 4)
        mmio_write32(sgi + GICD_IPRIORITYR + i, PRIORITY_X4);
    if (!wait_clear(found + GICR_CTLR, GICR_CTLR_RWP)) return fail("redistributor didn't settle");

    // CPU interface: system registers on, all priorities let through.
    write_sysreg(S3_0_C12_C12_5, read_sysreg(S3_0_C12_C12_5) | 1);   // ICC_SRE_EL1.SRE
    isb();
    write_sysreg(S3_0_C4_C6_0, 0xff);    // ICC_PMR_EL1
    write_sysreg(S3_0_C12_C12_3, 0);     // ICC_BPR1_EL1
    write_sysreg(S3_0_C12_C12_4, 0);     // ICC_CTLR_EL1: EOI also deactivates
    write_sysreg(S3_0_C12_C12_7, 1);     // ICC_IGRPEN1_EL1
    isb();
    return 0;
}

// Software-generated interrupt through ICC_SGI1R_EL1. The dsb makes our
// earlier memory writes visible before the target can see the interrupt.
void send_sgi(uint64_t mpidr, uint32_t intid) {
    uint64_t v = mpidr == ~0ull ? gic_sgi1r_others(intid) : gic_sgi1r_value(mpidr, intid);
    if (!v) return;
    __asm__ volatile("dsb ish" : : : "memory");
    write_sysreg(S3_0_C12_C11_5, v);
    isb();
}

const irq_chip chip = { "gicv3", ack, eoi, enable, disable, cpu_init, send_sgi };

class Gicv3 final : public Driver {
public:
    Gicv3() : Driver("gicv3", "arm,gic-v3", 10) {}
    int start(const struct fdt *f, int node) override {
        uint64_t dbase, dsize, rbase, rsize;
        if (fdt_reg(f, node, 0, &dbase, &dsize) || fdt_reg(f, node, 1, &rbase, &rsize)) return -1;
        gicd = ioremap(dbase, dsize);
        uintptr_t gicr = ioremap(rbase, rsize);
        if (!gicd || !gicr) return fail("registers can't be mapped");
        uint64_t rphys = rbase;
        rbase = gicr;
        uint32_t arch = (mmio_read32(gicd + GICD_PIDR2) >> 4) & 0xf;
        if (arch != 3 && arch != 4) {
            kprintf("c2o: gicv3: not a GICv3/v4 (arch %u)\n", arch);
            return -1;
        }
        lines = 32 * ((mmio_read32(gicd + GICD_TYPER) & 0x1f) + 1);
        if (lines > IRQ_MAX) lines = IRQ_MAX;
        bool one_state = mmio_read32(gicd + GICD_CTLR) & CTLR_DS;
        uint32_t on = one_state ? (CTLR_ARE | CTLR_BIT1) : (CTLR_ARE | CTLR_BIT0 | CTLR_BIT1);

        // Distributor: groups off, then affinity routing on (IROUTER only
        // exists with ARE set), then every SPI: Group 1, disabled, not
        // pending or active, one priority, routed to this CPU; then groups on.
        mmio_write32(gicd + GICD_CTLR, mmio_read32(gicd + GICD_CTLR) & ~(CTLR_BIT0 | CTLR_BIT1));
        if (!wait_rwp()) return fail("distributor didn't settle");
        mmio_write32(gicd + GICD_CTLR, CTLR_ARE);
        if (!wait_rwp()) return fail("distributor didn't settle");
        for (uint32_t i = 32; i < lines; i += 32) {
            mmio_write32(gicd + GICD_IGROUPR + i / 8, 0xffffffff);
            mmio_write32(gicd + GICD_ICENABLER + i / 8, 0xffffffff);
            mmio_write32(gicd + GICD_ICPENDR + i / 8, 0xffffffff);
            mmio_write32(gicd + GICD_ICACTIVER + i / 8, 0xffffffff);
        }
        for (uint32_t i = 32; i < lines; i += 4)
            mmio_write32(gicd + GICD_IPRIORITYR + i, PRIORITY_X4);
        for (uint32_t i = 32; i < lines; i++)
            mmio_write64(gicd + GICD_IROUTER + 8 * i, my_irouter());
        if (!wait_rwp()) return fail("distributor didn't settle");
        mmio_write32(gicd + GICD_CTLR, on);
        if (!wait_rwp()) return fail("distributor didn't settle");

        gicr_base = rbase;
        gicr_size = rsize;
        if (cpu_init() != 0) return -1;

        kprintf("c2o: gicv3: distributor %p, %u interrupt lines%s\n", (void *)dbase, lines,
                one_state ? "" : ", non-secure view");
        kprintf("c2o: gicv3: cpu 0 redistributor %p\n", (void *)(rphys + (my_gicr() - rbase)));
        irq_set_chip(&chip);
        return 0;
    }
};

Gicv3 driver;

}  // namespace
