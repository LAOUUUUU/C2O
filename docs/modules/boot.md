# Boot (K1)

`kernel/arch/arm64/start.S` → `kmain` (`kernel/core/main.c`).

1. QEMU (or a bootloader) loads `c2o.img` at RAM + 0x200000 and jumps to it
   with x0 = device tree address.
2. `start.S` notes the entry EL and, if entered at EL2, gives every EL2
   register that affects EL1 a known value before the `eret`: HCR_EL2 (RW),
   VPIDR/VMPIDR (real CPU ids), CNTHCTL/CNTVOFF (timer untrapped), CPTR_EL2
   (FP/SVE/SME untrapped), MDCR_EL2 (no debug/PMU traps), ICC_SRE_EL2 (GICv3
   system registers for EL1), HCRX_EL2 when present, HSTR/VTTBR zero, and
   VBAR_EL2 = a stub that answers a stray HVC with PSCI NOT_SUPPORTED. Then,
   at EL1: SP_EL1, a known SCTLR_EL1, VBAR_EL1 = `el1_vectors`, load-address
   check, 16 KiB boot stack, `.bss` cleared. When the CPU has PAuth the
   drop also sets `HCR_EL2.APK`/`.API` (decision 008).
   After the MMU is on and before `kmain`: `pauth_make_keys` (the
   pointer-authentication keys) and `cpu_harden` (PAN on, the kernel's
   APIA key and `SCTLR_EL1.EnIA`); `kmain` prints what is on as
   `c2o: harden: ...`. See [hardening.md](hardening.md).
3. `kmain` checks the DTB pointer (non-NULL, 8-byte aligned, not inside the
   kernel, at most 2 MiB), runs C++ constructors (driver registration), opens the DTB,
   starts drivers (PL011 becomes the console), prints the banner, sets up
   memory, interrupts, the other CPUs and the devices, and starts `/bin/sh`
   as init ([files.md](files.md)). When that ends it powers off through PSCI
   (`/psci` method hvc or smc).

## Files
| File | What |
|---|---|
| `kernel/arch/arm64/start.S` | Image header, EL drop, stack, bss |
| `kernel/arch/arm64/linker.ld` | layout, `.init_array`, stack, `__image_size` |
| `kernel/core/main.c` | `kmain` |
| `kernel/core/console.c` | `kprintf`, `panic`, `early_panic` |
| `kernel/core/kfmt.c` | printf formatter (host-tested) |
| `kernel/core/fdt.c` | DTB reader (host-tested, fuzzed) |
| `kernel/core/psci.c` | PSCI calls: SYSTEM_OFF, and CPU_ON since K4 |
| `kernel/drivers/driver.cpp` | driver registry + C++ runtime stubs |
| `kernel/drivers/pl011.cpp` | PL011 console |
| `kernel/arch/arm64/vectors.S` | Exception vectors (at K1 they only reported a fault and stopped; interrupts came with K2, system calls with K5) |
| `kernel/core/exception.c` | `C2O EXCEPTION:` report with ESR/ELR/FAR/SPSR |
| `kernel/lib/string.c` | mem*/str* (the build checks they never call themselves). Copying and filling go in words, 32 bytes a step, at any alignment: normal memory only, never a device's (`test_kstring`). |

## Tests
- `make test-host`: `kfmt` (37 checks), `fdt` (43 checks + 3000 rounds of
  random damage under ASan/UBSan, against QEMU's own dumped DTB).
- `make test-boot`: QEMU cases `el1`, `el2-drop` (virtualization=on),
  `one-cpu`, `el2-max` (`-cpu max`: VHE, PAuth, SVE, SME, HCX present) and
  `fault-report` (`-append c2o.test=brk` must print a `C2O EXCEPTION`
  report). The others must power off by themselves and print no PANIC.
- Test hooks: `c2o.test=brk` on the kernel command line.
- QEMU resets EL2 registers to friendly values, so several EL2 fixes
  (VPIDR, CNTHCTL, ICC_SRE, HCRX) can't fail under QEMU; they matter on real
  firmware and are checked by review, not by a test.
- Every build: `tools/check_image.py` checks the Image header.
