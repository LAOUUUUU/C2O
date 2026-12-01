# kernel/arch/arm64/

Assembly and the linker script: everything that has to run before C can, or that touches registers C cannot. The Makefile picks up every `*.S` here.

## Files
| File | What |
|---|---|
| [linker.ld](linker.ld) | Kernel layout. Linked at `0xffff000040200000`, loaded at physical `0x40200000`. Sections are page-aligned so each gets its own permissions (W^X). Defines `__kernel_start/end`, `__text/rodata/data` bounds, `.init_array` (C++ constructors), `__image_size`, and the `.stacks` area in `.bss`: a boot stack plus 8 per-CPU exception stacks, each the upper 16 KiB of a 32 KiB slot with an unmapped 16 KiB guard below. |
| [start.S](start.S) | Entry `_start`: the 64-byte arm64 Image header (`text_offset 0x200000`, flags `0x2`, magic `ARM\x64`), then `real_start`. Keeps the DTB pointer, drops EL2 to EL1 (`drop_to_el1` gives every EL2 register that affects EL1 a known value, installs a small `el2_vectors` that answers a stray HVC with PSCI NOT_SUPPORTED), checks the load address, cleans the cache over the image, clears `.bss`, builds the boot translation tables (`boot_l0`, `boot_l1_ram`, `boot_l1_dev`), turns the MMU on and jumps to the high half, then calls `kmain`. Also `secondary_entry`, where CPUs started by PSCI CPU_ON arrive with the MMU off and a `struct smp_boot` in x0. Needs `-DC2O_EARLY_UART` for the early panic message. |
| [vectors.S](vectors.S) | The 16 EL1 exception vectors. Each saves a `struct trap_frame` (`trap.h`, 288 bytes), calls `trap_entry`, restores and returns. Kernel-mode entries first test bit 14 of the would-be frame address in x18: clear means the stack hit its guard, and the vector moves to the CPU's exception stack and calls `trap_overflow`. Also `vm_switch_ttbr1` (called at its physical address; switches TTBR1 with walks off) and three test helpers: `trap_frame_selftest`, `irq_frame_selftest`, `callee_saved_selftest`. |
| [switch.S](switch.S) | `cpu_switch(from, to)`: saves x19-x30 and sp into `from`, loads them from `to`, returns into it (layout is `struct context` in `thread.h`). `thread_entry` is where a new thread first runs; it calls `thread_start` with x19 = the thread. |

Rules: x18 is reserved for the vectors (kernel is built `-ffixed-x18`); all MMIO that C does goes through `mmio.h`, not here.
