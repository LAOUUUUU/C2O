# kernel/include/

Headers shared by the C code, the C++ drivers and the host tests (the Makefile adds this folder with `-Ikernel/include`). Headers with `extern "C"` guards are callable from C++.

## Files
| File | What |
|---|---|
| [binfmt.h](binfmt.h) | `struct binfmt` (name, probe, load), `struct exec_image` / `exec_seg` (`SEG_R/W/X`), the registry functions. |
| [c2o_abi.h](c2o_abi.h) | The native ABI, shared with `user/`: `C2O_SVC_IMM` (0xC2), `SYS_*` numbers, `C2O_E*` errors, `C2O_STATUS_FAULT/GATE`, the note type, the user address layout (`USER_MIN`, `USER_IMAGE_TOP`, `USER_STACK_TOP`, `USER_STACK_SIZE`, `USER_TOP`, `USER_IMAGE_MAX`). |
| [driver.h](driver.h) | Driver registry: `drivers_probe`, `driver_count`, and the C++ `Driver` base class (name, compatible, start order, virtual `start`). |
| [elf.h](elf.h) | `elf_probe`, `elf_load`, `elf_binfmt` and the `ELF_E*` error codes. |
| [fdt.h](fdt.h) | Device tree reader API: `struct fdt`, `fdt_open`, `fdt_find_compatible`, `fdt_find_path`, `fdt_prop`, `fdt_reg`, `fdt_interrupt`, `fdt_memreserve`, `fdt_child`, `fdt_by_phandle`, `fdt_cpu_ids`, `fdt_be32`. |
| [gic_sgi.h](gic_sgi.h) | Pure functions computing `ICC_SGI1R_EL1` values: `gic_sgi1r_value` (one CPU) and `gic_sgi1r_others`. Host-tested. |
| [irq.h](irq.h) | Interrupt layer: `struct irq_chip`, `irq_set_chip`, `irq_register`, `irq_handle`, `irq_cpu_init`, `irq_send_ipi`, `IRQ_MAX`, `IRQ_LEVEL`/`IRQ_EDGE`. |
| [kernel.h](kernel.h) | Core services: `kprintf`, console functions, `panic`, `early_panic`, `panic_begin`, `current_el`, and the `mem*`/`str*` declarations. |
| [kfmt.h](kfmt.h) | `kvfmt`, `ksnprintf`, `kvsnprintf` and the supported conversions. |
| [ktest.h](ktest.h) | `ktest_sched` and `ktest_user`, the entries for boot-time tests. |
| [lockrank.h](lockrank.h) | `struct lockrank` and `lockrank_acquire/release/highest`; `LOCKRANK_DEPTH` is 8. |
| [memory.h](memory.h) | Boot memory setup: `memory_init`, `memory_selftest`, `memory_ram_ranges`, `memory_nomap_ranges`, `memory_finish`. |
| [mmio.h](mmio.h) | `mmio_read32/64` and `mmio_write32/64` as inline-asm plain LDR/STR. All device register access must use these, because Apple's hypervisor cannot emulate LDP/STP or indexed forms. |
| [percpu.h](percpu.h) | `struct cpu` (lock ranks, current and idle thread, id, MPIDR, GIC redistributor, timer deadline, counters), `this_cpu()` through `TPIDR_EL1`, `MAX_CPUS` (8), stack slot constants. |
| [personality.h](personality.h) | `struct personality` (name, gate immediate, call-number register, dispatch), the registry, `native_personality`, `test_personality`. |
| [pgtable.h](pgtable.h) | Page-table API (`pt_map`, `pt_unmap`, `pt_translate`, `pt_free`) and `PT_R/W/X/DEVICE/BLOCKS/U` flags (`PT_U`: an EL0 page, ASID-tagged, never kernel-executable). |
| [pmm.h](pmm.h) | Page allocator API, `PAGE_SIZE`, `PMM_MAX_ORDER`, `struct mem_range`. |
| [process.h](process.h) | `struct process`, `struct fpstate`, `PROC_MAX` (64), spawn/wait/exit, `proc_switch`, `syscall_entry`, `user_fault`, `fpsimd_save/load`. |
| [psci.h](psci.h) | `psci_init`, `psci_method`, `psci_version`, `psci_system_off`, `psci_cpu_on`. |
| [runq.h](runq.h) | Run queue and sleep queue structures and functions. |
| [smp.h](smp.h) | `smp_start`. |
| [spinlock.h](spinlock.h) | `struct spinlock`, `SPINLOCK_INIT`, the lock rank list (`LOCK_RANK_IRQ` 10, `PROC` 20, `VM` 30, `PMM` 40, `SCHED` 50, `GIC` 60, `CONSOLE_IN` 70, `CONSOLE_OUT` 250, plus test ranks), and the lock functions. |
| [sysreg.h](sysreg.h) | `read_sysreg`, `write_sysreg`, `isb`, `irq_enable_local`, `irq_disable_local`, `wfi`. |
| [thread.h](thread.h) | `struct context`, `struct thread` (with `proc` for a user thread), `thread_create_proc`, `THREAD_USER_FRAME`, thread states, `SCHED_SLICE_TICKS` (2), `SGI_WAKE`, `SGI_STOP`, and the thread and scheduler functions. |
| [ticket.h](ticket.h) | The ticket lock core with C11 atomics, shared by the kernel spinlock and the host tests. |
| [timer.h](timer.h) | `TIMER_HZ` (100) and the timer and counter functions. |
| [trap.h](trap.h) | `struct trap_frame` (288 bytes, shared with `vectors.S`), the `EC_*` exception classes, `trap_entry`, `trap_overflow`. |
| [uaccess.h](uaccess.h) | `uaccess_check`, `copy_from_user`, `copy_to_user` against a process's own tables. |
| [vm.h](vm.h) | Address-space constants (`KERNEL_VBASE`, `DEVICE_VBASE`, `STACK_VBASE`), `phys_to_virt`, `virt_to_phys`, `ioremap`, `vm_init`, `vm_stack_alloc/free`. |
