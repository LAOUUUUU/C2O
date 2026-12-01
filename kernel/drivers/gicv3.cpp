// GICv3 interrupt controller. Our own code, written from the Arm Generic
// Interrupt Controller Architecture Specification v3/v4 (IHI 0069):
// distributor (GICD), this CPU's redistributor (GICR), and the CPU interface
// through ICC_* system registers. All interrupts go to Group 1 (IRQ at EL1).
#include "driver.h"
#include "irq.h"
#include "kernel.h"
#include "mmio.h"
#include "sysreg.h"

namespace {

// Distributor
constexpr uintptr_t GICD_CTLR = 0x0000, GICD_TYPER = 0x0004, GICD_IGROUPR = 0x0080,
                    GICD_ISENABLER = 0x0100, GICD_ICENABLER = 0x0180,
                    GICD_IPRIORITYR = 0x0400, GICD_IROUTER = 0x6100, GICD_PIDR2 = 0xffe8;
constexpr uint32_t CTLR_ENABLE_GRP1 = 1 << 1, CTLR_ARE = 1 << 4, CTLR_RWP = 1u << 31;
// Redistributor: RD_base, then SGI_base 64 KiB later
constexpr uintptr_t GICR_TYPER = 0x0008, GICR_WAKER = 0x0014, SGI_BASE = 0x10000;
constexpr uint32_t WAKER_PROCESSOR_SLEEP = 1 << 1, WAKER_CHILDREN_ASLEEP = 1 << 2;
constexpr uint64_t TYPER_VLPIS = 1 << 1, TYPER_LAST = 1 << 4;
constexpr uint32_t DEFAULT_PRIORITY = 0xa0a0a0a0;   // same middle priority for all

uintptr_t gicd, gicr_cpu;
uint32_t lines;

void wait_rwp() {
    for (int i = 0; i < 1000000 && (mmio_read32(gicd + GICD_CTLR) & CTLR_RWP); i++) {}
}

uint32_t ack() { return static_cast<uint32_t>(read_sysreg(S3_0_C12_C12_0) & 0xffffff); } // ICC_IAR1_EL1
void eoi(uint32_t id) { write_sysreg(S3_0_C12_C12_1, id); }                               // ICC_EOIR1_EL1

void enable(uint32_t id) {
    if (id < 32) {
        mmio_write32(gicr_cpu + SGI_BASE + GICD_ISENABLER, 1u << id);
    } else if (id < lines) {
        mmio_write32(gicd + GICD_ISENABLER + 4 * (id / 32), 1u << (id % 32));
        wait_rwp();
    }
}

const irq_chip chip = { "gicv3", ack, eoi, enable };

// MPIDR affinity in the packed form GICR_TYPER uses (Aff3.Aff2.Aff1.Aff0).
uint32_t my_affinity() {
    uint64_t m = read_sysreg(mpidr_el1);
    return static_cast<uint32_t>(((m >> 32) & 0xff) << 24 | (m & 0xffffff));
}

uint64_t my_irouter() {
    uint64_t m = read_sysreg(mpidr_el1);
    return (m & 0xff00ffffffull);   // Aff3 at 39:32, Aff2.Aff1.Aff0 at 23:0
}

class Gicv3 final : public Driver {
public:
    Gicv3() : Driver("gicv3", "arm,gic-v3", 10) {}
    int start(const struct fdt *f, int node) override {
        uint64_t dbase, dsize, rbase, rsize;
        if (fdt_reg(f, node, 0, &dbase, &dsize) || fdt_reg(f, node, 1, &rbase, &rsize)) return -1;
        gicd = dbase;
        uint32_t arch = (mmio_read32(gicd + GICD_PIDR2) >> 4) & 0xf;
        if (arch != 3 && arch != 4) {
            kprintf("c2o: gicv3: not a GICv3/v4 (arch %u)\n", arch);
            return -1;
        }
        lines = 32 * ((mmio_read32(gicd + GICD_TYPER) & 0x1f) + 1);
        if (lines > IRQ_MAX) lines = IRQ_MAX;

        // Distributor: off, every SPI Group 1, disabled, middle priority,
        // routed to this CPU; then on with affinity routing.
        mmio_write32(gicd + GICD_CTLR, 0);
        wait_rwp();
        for (uint32_t i = 32; i < lines; i += 32) {
            mmio_write32(gicd + GICD_IGROUPR + i / 8, 0xffffffff);
            mmio_write32(gicd + GICD_ICENABLER + i / 8, 0xffffffff);
        }
        for (uint32_t i = 32; i < lines; i += 4)
            mmio_write32(gicd + GICD_IPRIORITYR + i, DEFAULT_PRIORITY);
        for (uint32_t i = 32; i < lines; i++)
            mmio_write64(gicd + GICD_IROUTER + 8 * (i - 32), my_irouter());
        mmio_write32(gicd + GICD_CTLR, CTLR_ARE | CTLR_ENABLE_GRP1);
        wait_rwp();

        // Find this CPU's redistributor by affinity.
        gicr_cpu = 0;
        for (uintptr_t rd = rbase; rd < rbase + rsize;) {
            uint64_t typer = mmio_read64(rd + GICR_TYPER);
            if (static_cast<uint32_t>(typer >> 32) == my_affinity()) { gicr_cpu = rd; break; }
            if (typer & TYPER_LAST) break;
            rd += (typer & TYPER_VLPIS) ? 0x40000 : 0x20000;
        }
        if (!gicr_cpu) {
            kprintf("c2o: gicv3: no redistributor for this cpu\n");
            return -1;
        }
        mmio_write32(gicr_cpu + GICR_WAKER,
                     mmio_read32(gicr_cpu + GICR_WAKER) & ~WAKER_PROCESSOR_SLEEP);
        for (int i = 0; i < 1000000 && (mmio_read32(gicr_cpu + GICR_WAKER) & WAKER_CHILDREN_ASLEEP); i++) {}

        // SGIs and PPIs: Group 1, disabled, middle priority.
        mmio_write32(gicr_cpu + SGI_BASE + GICD_IGROUPR, 0xffffffff);
        mmio_write32(gicr_cpu + SGI_BASE + GICD_ICENABLER, 0xffffffff);
        for (uint32_t i = 0; i < 32; i += 4)
            mmio_write32(gicr_cpu + SGI_BASE + GICD_IPRIORITYR + i, DEFAULT_PRIORITY);

        // CPU interface: system registers on, all priorities let through.
        write_sysreg(S3_0_C12_C12_5, read_sysreg(S3_0_C12_C12_5) | 1);   // ICC_SRE_EL1.SRE
        isb();
        write_sysreg(S3_0_C4_C6_0, 0xff);    // ICC_PMR_EL1
        write_sysreg(S3_0_C12_C12_3, 0);     // ICC_BPR1_EL1
        write_sysreg(S3_0_C12_C12_4, 0);     // ICC_CTLR_EL1: EOI also deactivates
        write_sysreg(S3_0_C12_C12_7, 1);     // ICC_IGRPEN1_EL1
        isb();

        kprintf("c2o: gicv3: distributor %p, %u interrupt lines\n", (void *)gicd, lines);
        kprintf("c2o: gicv3: cpu 0 redistributor %p\n", (void *)gicr_cpu);
        irq_set_chip(&chip);
        return 0;
    }
};

Gicv3 driver;

}  // namespace
