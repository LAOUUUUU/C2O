// Arm PL031 real-time clock (K10): the wall clock's start. Our own code,
// written from the PrimeCell RTC (PL031) Technical Reference Manual (Arm
// DDI 0224): RTCDR at 0x000 counts seconds, RTCCR bit 0 says it runs, the
// PrimeCell id registers at 0xFE0 name the part (0x031). QEMU's virt
// machine starts it from the host's UTC time. Read once at boot; the
// generic timer's counter carries the time forward (clock.c).
#include "clock.h"
#include "driver.h"
#include "kernel.h"
#include "mmio.h"
#include "timer.h"
#include "vm.h"

namespace {

constexpr uintptr_t RTCDR = 0x000, RTCCR = 0x00c, PERIPHID0 = 0xfe0, PERIPHID1 = 0xfe4;

class Pl031 final : public Driver {
public:
    Pl031() : Driver("pl031", "arm,pl031", 30) {}
    int start(const struct fdt *f, int node) override {
        uint64_t addr, size;
        if (fdt_reg(f, node, 0, &addr, &size) != 0 || size < 0x1000) return -1;
        uintptr_t base = ioremap(addr, size);
        if (!base) return -1;
        uint32_t part = (mmio_read32(base + PERIPHID0) & 0xff) | (mmio_read32(base + PERIPHID1) & 0xf) << 8;
        if (part != 0x031) {
            kprintf("c2o: rtc: pl031 at %p has part number 0x%x; not used\n", (void *)addr, part);
            return -1;
        }
        if (!(mmio_read32(base + RTCCR) & 1)) {
            kprintf("c2o: rtc: pl031 at %p is stopped; no wall clock\n", (void *)addr);
            return -1;
        }
        uint64_t c = counter_now();
        uint32_t s = mmio_read32(base + RTCDR);
        clock_set_wall(s, c);
        kprintf("c2o: rtc: pl031 at %p, wall clock from it (%u s since 1970)\n", (void *)addr, s);
        return 0;
    }
};

Pl031 driver;

}  // namespace
