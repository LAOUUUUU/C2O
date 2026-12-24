# kernel/

The C2O kernel for ARM64: a C core, C++ drivers and a small amount of assembly. It boots on QEMU `virt` and on Apple's hypervisor, runs at EL1, and at milestone K6 runs preemptive threads on all CPUs, user processes at EL0 (ELF loader, personalities, native system calls), a VFS with a RAM file system unpacked from an archive in the image, a console terminal, and `/bin/sh` as the first program. The programs themselves live in [../user/](../user/README.md). The `Makefile` at the repo root builds everything below into `build/c2o.img`.

## Subfolders
- [arch/](arch/README.md): architecture-specific code (only `arm64`).
- [core/](core/README.md): C code for boot, traps, interrupts, threads, wait queues, SMP, locks, console and terminal, processes, system calls, ELF and the format and personality registries.
- [blk/](blk/README.md): block devices: the virtio-blk protocol, `/dev/vdN`, kernel block I/O (disk lane).
- [fs/](fs/README.md): the VFS, ramfs, devfs, path names and the initial archive.
- [drivers/](drivers/README.md): C++ drivers (PL011, GICv3, generic timer) and the driver registry.
- [include/](include/README.md): headers shared by C and C++.
- [lib/](lib/README.md): memory and string functions the compiler may call.
- [mm/](mm/README.md): physical allocator, kernel heap, page tables, kernel address space, checked user memory access.
- [module/](module/README.md): K7 loadable modules and signed `.c2pack` support packs (the loader, the pack checker, signature blocks). Not linked into the image until K7 part 2.
- [net/](net/README.md): the network: the pure core (N0) and the stack in the kernel with its sockets (N1).

Build flags that apply to all of it (in `Makefile`): `-ffreestanding -mgeneral-regs-only -ffixed-x18 -Werror`, `-Wframe-larger-than=4096`, no VLAs, and for C++ no exceptions, RTTI or thread-safe statics.
