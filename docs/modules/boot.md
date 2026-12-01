# Boot (K1)

`kernel/arch/arm64/start.S` → `kmain` (`kernel/core/main.c`).

1. QEMU (or a bootloader) loads `c2o.img` at RAM + 0x200000 and jumps to it
   with x0 = device tree address.
2. `start.S` notes the entry EL, drops EL2 → EL1 if needed (HCR_EL2.RW, timer
   access for EL1, SCTLR_EL1 safe value, `eret`), checks the load address,
   sets the 16 KiB boot stack and clears `.bss`.
3. `kmain` runs C++ constructors (driver registration), opens the DTB,
   starts drivers (PL011 becomes the console), prints the banner, reads
   `/memory`, and powers off through PSCI (`/psci` method hvc or smc).

## Files
| File | What |
|---|---|
| `kernel/arch/arm64/start.S` | Image header, EL drop, stack, bss |
| `kernel/arch/arm64/linker.ld` | layout, `.init_array`, stack, `__image_size` |
| `kernel/core/main.c` | `kmain` |
| `kernel/core/console.c` | `kprintf`, `panic`, `early_panic` |
| `kernel/core/kfmt.c` | printf formatter (host-tested) |
| `kernel/core/fdt.c` | DTB reader (host-tested, fuzzed) |
| `kernel/core/psci.c` | PSCI SYSTEM_OFF |
| `kernel/drivers/driver.cpp` | driver registry + C++ runtime stubs |
| `kernel/drivers/pl011.cpp` | PL011 console |
| `kernel/lib/string.c` | mem*/str* |

## Tests
- `make test-host`: `kfmt` (28 checks), `fdt` (34 checks + 3000 rounds of
  random damage under ASan/UBSan, against QEMU's own dumped DTB).
- `make test-boot`: QEMU cases `el1`, `el2-drop` (virtualization=on), `one-cpu`.
  Each must print its lines, power off by itself and print no PANIC.
- Every build: `tools/check_image.py` checks the Image header.
