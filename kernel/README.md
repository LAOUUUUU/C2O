# kernel/

The C2O kernel for ARM64: a C core, C++ drivers and a small amount of assembly. It boots on QEMU `virt` and on Apple's hypervisor, runs at EL1, and at milestone K5 runs preemptive threads on all CPUs and user processes at EL0 (ELF loader, personalities, native system calls). The programs themselves live in [../user/](../user/README.md). The `Makefile` at the repo root builds everything below into `build/c2o.img`.

## Subfolders
- [arch/](arch/README.md): architecture-specific code (only `arm64`).
- [core/](core/README.md): C code for boot, traps, interrupts, threads, SMP, locks, console, processes, system calls, ELF and the format and personality registries.
- [drivers/](drivers/README.md): C++ drivers (PL011, GICv3, generic timer) and the driver registry.
- [include/](include/README.md): headers shared by C and C++.
- [lib/](lib/README.md): memory and string functions the compiler may call.
- [mm/](mm/README.md): physical allocator, page tables, kernel address space, checked user memory access.

Build flags that apply to all of it (in `Makefile`): `-ffreestanding -mgeneral-regs-only -ffixed-x18 -Werror`, `-Wframe-larger-than=4096`, no VLAs, and for C++ no exceptions, RTTI or thread-safe statics.
