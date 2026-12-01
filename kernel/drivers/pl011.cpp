// Arm PL011 UART console. Our own code, written from the PL011 Technical
// Reference Manual (Arm DDI 0183). The address comes from the device tree.
// Baud rate setup waits for clocks from the DTB (K2); QEMU ignores it.
#include "driver.h"
#include "irq.h"
#include "kernel.h"
#include "mmio.h"
#include "vm.h"

namespace {

constexpr uintptr_t DR = 0x00, FR = 0x18, LCR_H = 0x2c, CR = 0x30, IFLS = 0x34, IMSC = 0x38, ICR = 0x44;
constexpr uint32_t FR_RXFE = 1 << 4, IMSC_RX = 1 << 4, IMSC_RT = 1 << 6;
constexpr uint32_t FR_TXFF = 1 << 5, FR_BUSY = 1 << 3;
constexpr uint32_t LCR_H_FEN = 1 << 4, LCR_H_WLEN8 = 3 << 5;
constexpr uint32_t CR_UARTEN = 1 << 0, CR_TXE = 1 << 8, CR_RXE = 1 << 9;

uintptr_t base;

void putc(char c) {
    while (mmio_read32(base + FR) & FR_TXFF) {}
    mmio_write32(base + DR, static_cast<uint8_t>(c));
}

// Received bytes arrive by interrupt and go to the console input queue.
void rx_interrupt(void *) {
    mmio_write32(base + ICR, IMSC_RX | IMSC_RT);   // clear first: a byte arriving
                                                   // while we drain raises it again
    while (!(mmio_read32(base + FR) & FR_RXFE)) console_input(static_cast<char>(mmio_read32(base + DR) & 0xff));
}

class Pl011 final : public Driver {
public:
    Pl011() : Driver("pl011", "arm,pl011", 0) {}
    int start(const struct fdt *f, int node) override {
        if (console_ready()) return -1;          // first UART is the console
        uint64_t addr, size;
        if (fdt_reg(f, node, 0, &addr, &size) != 0) return -1;
        base = ioremap(addr, size);
        if (!base) return -1;
        // Let anything still being sent finish before turning it off.
        for (int i = 0; i < 1000000 && (mmio_read32(base + FR) & FR_BUSY); i++) {}
        mmio_write32(base + CR, 0);
        mmio_write32(base + IMSC, 0);
        mmio_write32(base + ICR, 0x7ff);
        mmio_write32(base + LCR_H, LCR_H_WLEN8 | LCR_H_FEN);
        mmio_write32(base + IFLS, 0);    // receive interrupt at 1/8 full: one key is enough
        mmio_write32(base + CR, CR_UARTEN | CR_TXE | CR_RXE);
        console_set(putc);
        uint32_t intid;
        int edge;
        if (fdt_interrupt(f, node, 0, &intid, &edge) == 0 && irq_register(intid, edge, rx_interrupt, nullptr) == 0)
            mmio_write32(base + IMSC, IMSC_RX | IMSC_RT);
        kprintf("c2o: console pl011 at %p (from the device tree)\n", (void *)addr);
        return 0;
    }
};

Pl011 driver;

}  // namespace
