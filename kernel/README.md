# kernel/

The C2O kernel for ARM64: a C core, C++ drivers and a small amount of assembly. It boots on QEMU `virt` and on Apple's hypervisor and runs at EL1. It has preemptive threads on all CPUs; user processes at EL0 (ELF loader, personalities, native system calls, threads, signals, shared memory, channels); loadable modules and signed packs; users and permissions; a VFS over a RAM file system, a journaled disk file system and a folder shared from the host; display and input; and a network stack. `/bin/sh` is the first program. The programs themselves live in [../user/](../user/README.md). The `Makefile` at the repo root builds everything below into `build/c2o.img`.

## Subfolders
- [arch/](arch/README.md): architecture-specific code (only `arm64`).
- [core/](core/README.md): C code for boot, traps, interrupts, threads, wait queues, SMP, locks, console and terminal, processes, system calls, ELF, the format and personality registries, channels, permissions, the clock and random numbers.
- [blk/](blk/README.md): block devices: the virtio-blk protocol, `/dev/vdN`, kernel block I/O, the block cache and GPT partitions (disk lane).
- [fs/](fs/README.md): the VFS, ramfs, devfs, path names, the initial archive, pipes, c2fs and the 9P client.
- [drivers/](drivers/README.md): C++ drivers (serial port, interrupt controller, timers, PCI, and the virtio disk, screen, input, network, shared-folder and entropy devices) and the driver registry.
- [include/](include/README.md): headers shared by C and C++.
- [lib/](lib/README.md): memory and string functions the compiler may call.
- [mm/](mm/README.md): physical allocator, kernel heap, page tables, kernel address space, user address spaces, shared memory, checked user memory access.
- [module/](module/README.md): K7 loadable modules and signed `.c2pack` support packs (the loader, the pack checker, signature blocks, installed packs).
- [net/](net/README.md): the network: the pure core (N0) and the stack in the kernel with its sockets for UDP and ping (N1) and TCP (N2).

Build flags that apply to all of it (in `Makefile`): `-ffreestanding -mgeneral-regs-only -ffixed-x18 -Werror`, `-Wframe-larger-than=4096`, no VLAs, and for C++ no exceptions, RTTI or thread-safe statics.
