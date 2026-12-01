# docs/decisions/

One file per design decision, numbered in the order they were made. Each gives the date, the status, the decision and the reason. New decisions get the next number.

## Files
| File | What |
|---|---|
| [001-toolchain-boot-and-drivers.md](001-toolchain-boot-and-drivers.md) | K1, 2026-11-30. Clang and LLD 21 with plain Make, builds only on the Linux box; the raw arm64 Image with our own 64-byte header (`text_offset 0x200000`); EL2 dropped to EL1 in `start.S`; hardware found through the device tree; C++ `Driver` classes that register from global constructors; MMIO only through `mmio_read32/mmio_write32`; `-mstrict-align` while the MMU is off. |
| [002-kernel-address-space.md](002-kernel-address-space.md) | K3b, 2026-12-01. 4 KiB granule, 48-bit, four levels; TTBR1 holds the linear map (`KERNEL_VBASE + pa`) with the kernel inside it and a device window at `DEVICE_VBASE + pa`; TTBR0 off after `vm_init`; W^X enforced; the boot tables built by `start.S`. |
| [004-processes-personalities-binfmt.md](004-processes-personalities-binfmt.md) | K5, 2026-12-01. One thread per process, own TTBR0 + 8-bit ASID, EPD0 for kernel threads, `TLBI ASIDE1IS` before reuse; W^X user pages; `struct binfmt` registry producing an `exec_image`; `struct personality` picked at exec from an ELF note, gate immediate checked (mismatch kills); bad user pointers return `EFAULT`; eager FP/SIMD switching. |
| [003-threads-scheduler-smp.md](003-threads-scheduler-smp.md) | K4, 2026-12-01. One run queue and one lock, round robin with 20 ms slices; the scheduler lock held across the context switch; ticket spinlocks with lock ranks; 32 KiB stack slots with a 16 KiB guard checked via x18 in the vectors; `struct cpu` found through `TPIDR_EL1`; secondary CPUs through PSCI CPU_ON. |
| [005-vfs-ramfs-initfs-tty.md](005-vfs-ramfs-initfs-tty.md) | K6, 2026-12-01. Vnodes + mount table, lexically canonical paths, one sleeping VFS lock (devices unlocked), eventcount wait queues, ramfs, our own `C2OINIT1` initial archive embedded in the image, devfs, a console line discipline, spawn/exec by path with an argument block on the stack, fd 0-2 and cwd inherited, init adopts orphans, a size-class kernel heap. |
