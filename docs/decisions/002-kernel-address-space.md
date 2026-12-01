# 002: Kernel address space and MMU bring-up

**Date:** 2026-12-01 · **Status:** accepted (K3b)

## Decision
- 4 KiB granule, 48-bit virtual addresses, four levels, for both halves.
- **TTBR1 (kernel):** physical RAM appears at `KERNEL_VBASE + pa`
  (`0xffff000000000000`), the linear map. The kernel image is linked inside
  it, at `0xffff000040200000`, so kernel addresses and the linear map are
  one and the same; `phys_to_virt`/`virt_to_phys` are an add and a subtract.
  Devices appear at `DEVICE_VBASE + pa` (`0xffff800000000000`), mapped on
  demand by `ioremap`.
- **TTBR0 (low half):** unused by the kernel. After `vm_init`, TCR.EPD0 turns
  low-address walks off, so address 0 and anything low faults. User space
  (K5) will bring its own TTBR0 tables per process.
- **W^X:** text RX, rodata (with `.init_array`) R, data and .bss RW and never
  executable, other RAM RW and never executable. `pt_map` refuses W+X and
  Device+X. Sections are page-aligned in the linker script.
- **Boot tables** (in .bss, built by `start.S` with the MMU off): one L0
  shared by TTBR0 (identity, for the jump) and TTBR1; 1 GiB blocks: devices
  0-1 GiB, RAM 1-2 GiB (where QEMU virt loads the kernel and device tree),
  and the device window 0-1 GiB. The image and .bss are cleaned and
  invalidated from the data cache before anything is written (dirty lines
  left by firmware can't be written back over our writes), and .bss again
  after (Apple's hypervisor uses real caches); the I-cache is emptied before
  it is turned on. IPS is capped at 48 bits.
- RAM above the boot tables' 2 GiB is held back by the page allocator
  (`pmm_init(..., usable_below)`) and released by `memory_finish` once the
  full linear map exists.
- **Switching TTBR1 (break-before-make):** old and new tables map the kernel
  with different block sizes and permissions, so `vm_switch_ttbr1` runs at
  its physical address through the identity map (TTBR0), turns TTBR1 walks
  off (TCR.EPD1), empties the TLB, installs the new TTBR1, turns walks back
  on and returns to the high address. Only then is TTBR0 turned off.
- `/reserved-memory` regions marked `no-map` stay out of the linear map; RAM
  ranges are sorted and merged first. `pt_map` refuses non-canonical virtual
  addresses and physical ones beyond 48 bits.
- SCTLR: M, C, I and SA (stack alignment check).
- An unmapped guard page sits under the 16 KiB boot stack.
- `-mstrict-align` is gone: all C code runs with the MMU on, where RAM is
  Normal memory.

## Why
A fixed-offset linear map is the simplest layout that lets the kernel reach
any physical page (page tables, the allocator's free lists) without
temporary mappings, and keeps the low half free for user space.

## Limits
- The device tree and kernel must sit in RAM between 1 and 2 GiB at boot
  (true for QEMU virt and UTM).
- (Fixed in K4, decision 003: stack overflows are caught at vector entry
  and reported from a per-CPU exception stack; the boot guard is 16 KiB;
  thread stacks live at `STACK_VBASE` = `0xffff700000000000`, so RAM above
  112 TiB physical isn't linearly mapped; freeing stack pages uses
  inner-shareable TLB invalidation.)
- Before `vm_init`, low addresses still go through the boot tables, so a
  null access that early doesn't fault.
