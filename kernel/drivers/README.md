# kernel/drivers/

C++ drivers and their registry. A driver is a class deriving from `Driver` (`driver.h`); a global object registers itself from its constructor, which `kmain` runs from `.init_array`. `drivers_probe` then calls `start()` for every device-tree node whose `compatible` matches, lowest `order` first. All register access goes through `mmio.h`, so Apple's hypervisor can emulate it. No exceptions, RTTI or destructors at exit.

## Files
| File | What |
|---|---|
| [driver.cpp](driver.cpp) | The registry: the `Driver` constructor, `driver_count()`, `drivers_probe()` (starts drivers in order, once per matching node, returns how many started), plus the small C++ runtime the kernel needs (`__cxa_pure_virtual` panics, `atexit` does nothing). |
| [pl011.cpp](pl011.cpp) | Arm PL011 UART, compatible `arm,pl011`, order 0. The first one found becomes the console (`console_set`). Address from the DTB through `ioremap`; sets 8N1 with FIFO, enables the receive interrupt (registered from the DTB's interrupt entry) and passes received bytes to `console_input`. Baud rate is not set (QEMU ignores it). Prints `c2o: console pl011 at ...`. |
| [gicv3.cpp](gicv3.cpp) | GICv3 interrupt controller, compatible `arm,gic-v3`, order 10. Sets up the distributor (affinity routing, all SPIs Group 1 and routed to the boot CPU), each CPU's redistributor and CPU interface through `ICC_*` system registers, and software-generated interrupts (`send_sgi`). Registers itself as the `irq_chip` for `irq.h`. Handles both the one- and two-security-state views. Takes the `LOCK_RANK_GIC` lock for read-modify-writes. |
| [timer.cpp](timer.cpp) | Arm generic timer, compatible `arm,armv8-timer`, order 20. The EL1 virtual timer gives a 100 Hz tick per CPU (`TIMER_HZ`); the tick counts missed periods so time stays right when an interrupt is late, writes the new deadline and does an `isb` before the EOI (needed under HVF), and calls `sched_tick`. Also `timer_ticks`, `timer_selftest`, `timer_cpu_init`. |
| [display.cpp](display.cpp) | G1-G2: the primary display (virtio-gpu, else ramfb), the contiguous frame carve-out, `c2o.display=`, the display API and lock, following host resizes, the panic takeover, the `display-boot`/`display-modes` tests. Not a `Driver`: `kmain` calls `display_init` after `vfs_init`. See [docs/modules/display.md](../../docs/modules/display.md). |
| [display_draw.cpp](display_draw.cpp), [display_mark.h](display_mark.h) | Drawing (pure, also built on the host): clip, fill, test pattern, the C2O mark from the brand polygons (generated header), the boot frame. |
| [fwcfg.h](fwcfg.h), [fwcfg.cpp](fwcfg.cpp), [fwcfg_dir.cpp](fwcfg_dir.cpp) | G1: QEMU fw_cfg over MMIO with DMA (from the DTB); the file directory and DMA structure (pure). |
| [ramfb.cpp](ramfb.cpp), [ramfb_cfg.cpp](ramfb_cfg.cpp) | G1: QEMU ramfb through `etc/ramfb`; its configuration bytes (pure). |
| [virtio_ring.cpp](virtio_ring.cpp), [virtio_mmio.cpp](virtio_mmio.cpp) | G2: split virtqueues that check everything the device writes (pure); the virtio-mmio transport, legacy and modern, the interrupt loop, `virtio_abandon`, the panic restart. |
| [virtio_gpu.h](virtio_gpu.h), [virtio_gpu_proto.cpp](virtio_gpu_proto.cpp), [virtio_gpu.cpp](virtio_gpu.cpp) | G2: virtio-gpu 2D requests and response parsers (pure); the driver (resources, scanout, batched flush, cursor queue, display events, watchdog, panic redraw) and its boot tests. |
| [input_core.cpp](input_core.cpp), [input.cpp](input.cpp), [virtio_input.cpp](virtio_input.cpp) | G3: event translation, device kinds, lock keys, the event ring (pure); the kernel input queue and the `input-log` test; the virtio-input driver. `kmain` calls `input_init`. |

Depends on `kernel/include` (`driver.h`, `fdt.h`, `irq.h`, `mmio.h`, `vm.h`, `percpu.h`) and the console in `kernel/core`.
