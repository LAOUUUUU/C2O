# kernel/drivers/

C++ drivers and their registry. A driver is a class deriving from `Driver` (`driver.h`); a global object registers itself from its constructor, which `kmain` runs from `.init_array`. `drivers_probe` then calls `start()` for every device-tree node whose `compatible` matches, lowest `order` first. All register access goes through `mmio.h`, so Apple's hypervisor can emulate it. No exceptions, RTTI or destructors at exit.

## Files
| File | What |
|---|---|
| [driver.cpp](driver.cpp) | The registry: the `Driver` constructor, `driver_count()`, `drivers_probe()` (starts drivers in order, once per matching node, returns how many started), plus the small C++ runtime the kernel needs (`__cxa_pure_virtual` panics, `atexit` does nothing). |
| [pl011.cpp](pl011.cpp) | Arm PL011 UART, compatible `arm,pl011`, order 0. The first one found becomes the console (`console_set`). Address from the DTB through `ioremap`; sets 8N1 with FIFO, enables the receive interrupt (registered from the DTB's interrupt entry) and passes received bytes to `console_input`. Baud rate is not set (QEMU ignores it). Prints `c2o: console pl011 at ...`. |
| [gicv3.cpp](gicv3.cpp) | GICv3 interrupt controller, compatible `arm,gic-v3`, order 10. Sets up the distributor (affinity routing, all SPIs Group 1 and routed to the boot CPU), each CPU's redistributor and CPU interface through `ICC_*` system registers, and software-generated interrupts (`send_sgi`). Registers itself as the `irq_chip` for `irq.h`. Handles both the one- and two-security-state views. Takes the `LOCK_RANK_GIC` lock for read-modify-writes. |
| [timer.cpp](timer.cpp) | Arm generic timer, compatible `arm,armv8-timer`, order 20. The EL1 virtual timer gives a 100 Hz tick per CPU (`TIMER_HZ`); the tick counts missed periods so time stays right when an interrupt is late, writes the new deadline and does an `isb` before the EOI (needed under HVF), and calls `sched_tick`. Also `timer_ticks`, `timer_selftest`, `timer_cpu_init`. |

Depends on `kernel/include` (`driver.h`, `fdt.h`, `irq.h`, `mmio.h`, `vm.h`, `percpu.h`) and the console in `kernel/core`.
