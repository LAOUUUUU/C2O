# Docs

- [../STATUS.md](../STATUS.md): live board: who is working on what, claims, rules for parallel accounts, number registries
- [state.md](state.md): what is done, in progress, and known debt
- [roadmap.md](roadmap.md): the phases, in order, with honest sizes
- [CLEANROOM.md](CLEANROOM.md): which sources we may use
- [LESSONS-from-MacxOS.md](LESSONS-from-MacxOS.md): traps learned in the old codebase
- [decisions/](decisions/): one file per design decision
- [modules/boot.md](modules/boot.md): boot path, files, tests (K1)
- [modules/interrupts.md](modules/interrupts.md): exceptions, GICv3, timer, console input (K2)
- [modules/memory.md](modules/memory.md): page allocator, page tables, MMU (K3a, K3b)
- [modules/smp.md](modules/smp.md): threads, scheduler, spinlocks, SMP, exception stacks (K4)
- [modules/processes.md](modules/processes.md): user processes, system calls, personalities, ELF/binfmt (K5)
- [modules/files.md](modules/files.md): heap, wait queues, VFS, ramfs, devfs, initfs, console terminal, shell (K6)
- [decisions/005](decisions/005-vfs-ramfs-initfs-tty.md): VFS, RAM file system, initial archive, console terminal
- [decisions/004](decisions/004-processes-personalities-binfmt.md): processes, personalities, binary formats
- [decisions/003](decisions/003-threads-scheduler-smp.md): threads, scheduler and SMP
- [decisions/002](decisions/002-kernel-address-space.md): kernel address space, MMU bring-up
- [decisions/001](decisions/001-toolchain-boot-and-drivers.md): toolchain, Image format, driver model
- Research: [../research/](../research/)
