# kernel/include/

Headers shared by the C code, the C++ drivers and the host tests (the Makefile adds this folder with `-Ikernel/include`). Headers with `extern "C"` guards are callable from C++.

## Files
| File | What |
|---|---|
| [driver.h](driver.h) | Driver registry: `drivers_probe`, `driver_count`, and the C++ `Driver` base class (name, compatible, start order, virtual `start`). |
| [fdt.h](fdt.h) | Device tree reader API: `struct fdt`, `fdt_open`, `fdt_find_compatible`, `fdt_find_path`, `fdt_prop`, `fdt_reg`, `fdt_interrupt`, `fdt_memreserve`, `fdt_child`, `fdt_by_phandle`, `fdt_cpu_ids`, `fdt_be32`. |
| [gic_sgi.h](gic_sgi.h) | Pure functions computing `ICC_SGI1R_EL1` values: `gic_sgi1r_value` (one CPU) and `gic_sgi1r_others`. Host-tested. |
| [irq.h](irq.h) | Interrupt layer: `struct irq_chip`, `irq_set_chip`, `irq_register`, `irq_handle`, `irq_cpu_init`, `irq_send_ipi`, `IRQ_MAX`, `IRQ_LEVEL`/`IRQ_EDGE`. |
| [kernel.h](kernel.h) | Core services: `kprintf`, console functions, `panic`, `early_panic`, `panic_begin`, `current_el`, and the `mem*`/`str*` declarations. |
| [kfmt.h](kfmt.h) | `kvfmt`, `ksnprintf`, `kvsnprintf` and the supported conversions. |
| [ktest.h](ktest.h) | `ktest_sched`, the entry for boot-time scheduler tests. |
| [lockrank.h](lockrank.h) | `struct lockrank` and `lockrank_acquire/release/highest`; `LOCKRANK_DEPTH` is 8. |
| [memory.h](memory.h) | Boot memory setup: `memory_init`, `memory_selftest`, `memory_ram_ranges`, `memory_nomap_ranges`, `memory_finish`. |
| [mmio.h](mmio.h) | `mmio_read32/64` and `mmio_write32/64` as inline-asm plain LDR/STR. All device register access must use these, because Apple's hypervisor cannot emulate LDP/STP or indexed forms. |
| [percpu.h](percpu.h) | `struct cpu` (lock ranks, current and idle thread, id, MPIDR, GIC redistributor, timer deadline, counters), `this_cpu()` through `TPIDR_EL1`, `MAX_CPUS` (8), stack slot constants. |
| [pgtable.h](pgtable.h) | Page-table API and `PT_R/W/X/DEVICE/BLOCKS` flags. |
| [pmm.h](pmm.h) | Page allocator API, `PAGE_SIZE`, `PMM_MAX_ORDER`, `struct mem_range`. |
| [psci.h](psci.h) | `psci_init`, `psci_method`, `psci_version`, `psci_system_off`, `psci_cpu_on`. |
| [runq.h](runq.h) | Run queue and sleep queue structures and functions. |
| [smp.h](smp.h) | `smp_start`. |
| [spinlock.h](spinlock.h) | `struct spinlock`, `SPINLOCK_INIT`, the lock rank list (`LOCK_RANK_IRQ` 10, `VM` 30, `PMM` 40, `SCHED` 50, `GIC` 60, `CONSOLE_IN` 70, `CONSOLE_OUT` 250, plus test ranks), and the lock functions. |
| [sysreg.h](sysreg.h) | `read_sysreg`, `write_sysreg`, `isb`, `irq_enable_local`, `irq_disable_local`, `wfi`. |
| [thread.h](thread.h) | `struct context`, `struct thread`, thread states, `SCHED_SLICE_TICKS` (2), `SGI_WAKE`, `SGI_STOP`, and the thread and scheduler functions. |
| [ticket.h](ticket.h) | The ticket lock core with C11 atomics, shared by the kernel spinlock and the host tests. |
| [timer.h](timer.h) | `TIMER_HZ` (100) and the timer and counter functions. |
| [trap.h](trap.h) | `struct trap_frame` (288 bytes, shared with `vectors.S`), the `EC_*` exception classes, `trap_entry`, `trap_overflow`. |
| [vm.h](vm.h) | Address-space constants (`KERNEL_VBASE`, `DEVICE_VBASE`, `STACK_VBASE`), `phys_to_virt`, `virt_to_phys`, `ioremap`, `vm_init`, `vm_stack_alloc/free`. |
