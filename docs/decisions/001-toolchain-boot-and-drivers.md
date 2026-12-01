# 001: Toolchain, boot format and driver model

**Date:** 2026-11-30 · **Status:** accepted (Lao approved the kernel brief)

## Decision
- Clang + LLD 21 (Ubuntu, minipc), target `aarch64-none-elf`, plain Make.
  Builds and tests only run on the minipc (`tools/box.sh`).
- The kernel is linked at `0x40200000` and shipped as a raw arm64 Image with
  our own 64-byte header (`text_offset 0x200000`, flags `0x2`). The ELF is
  kept for GDB. `tools/check_image.py` checks the header on every build.
- `start.S` drops EL2 to EL1 when entered at EL2; the kernel always runs at
  EL1. It refuses to run at any address but the linked one until the MMU is
  on (K3).
- Hardware comes from the device tree. The only hard-coded device address is
  QEMU virt's PL011, used by `early_panic` when there is no console yet.
- Drivers are C++ classes deriving from `Driver`; a global object registers
  itself from its constructor (run by `kmain` from `.init_array`) and
  `drivers_probe` starts it for each matching DTB node. No exceptions, RTTI,
  thread-safe statics or destructors at exit.
- MMIO goes through `mmio_read32/mmio_write32` (plain LDR/STR inline asm), so
  Apple's hypervisor can emulate every access.
- Until the MMU is on, all memory is Device memory, so the kernel is built
  with `-mstrict-align` (unaligned access would fault).

## Why
See `research/kernel-foundation/RESEARCH.md`. The Image format boots the
same file on QEMU, UTM, U-Boot and Apple Silicon chainloaders.
