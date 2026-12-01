# Lessons from MacxOS

The old codebase (~/Documents/MacxOS, Nov 2026) is not reused as code. These
are the traps it hit, so C2O avoids them from the start.

## Hypervisor.framework (HVF) and UTM
- TCG keeps caches coherent and hides cache bugs. After copying program code
  into memory, clean the D-cache to the point of unification (`dc cvau`) and
  invalidate the I-cache (`ic ialluis`), or HVF runs stale instructions at
  random. Run user-space tests several times under HVF after cache, MMU or
  user-space changes.
- HVF asserts on MMIO done with LDP/STP or pre/post-indexed addressing. All
  MMIO goes through inline-asm plain LDR/STR.
- QEMU `-accel hvf` only offers GICv3. Support GICv3 from the start.
- The minipc can't run HVF; check HVF by hand on the Mac.
- edk2 hands the OS a device tree only with `acpi=off` (QEMU/UTM default is
  ACPI). Long-term, parse ACPI too.
- UTM uses PCI devices (virtio-pci, xHCI USB keyboard/mouse, Intel HDA sound),
  not virtio-mmio. `utm://start?name=X` matches by prefix; `utm://stop` does
  nothing; utmctl triggers an Apple Events permission popup.

## Kernel
- Kernel is `-mgeneral-regs-only`; user space gets FP/SIMD, saved per process.
- Threads created during driver start never ran; start them from init.
- A static syscall buffer shared across CPUs broke under SMP. No shared
  scratch buffers in syscalls.
- Lock ranks checked at runtime caught ordering bugs early.

## Tooling
- macOS Unix socket paths max out around 104 characters; long scratchpad
  paths are too long for QEMU monitor sockets.
- `pkill -f` over ssh kills the ssh itself; use `fuser -k PORT/tcp`.
- `make -j clean test` races; run clean separately.
- macOS has no `timeout` command.
- A mutant that doesn't compile proves nothing; check the build ran.
- Clang ignores `register double x asm("d8")` on locals outside inline asm.
- QEMU virt adds a default NIC when none is given; use `-nic none` in tests.
