# Memory: page allocator and MMU (K3a, K3b)

## Page allocator (`kernel/mm/pmm.c`, `kernel/include/pmm.h`)
A buddy allocator over 4 KiB pages. A block is 2^order pages (order 0-10,
4 KiB to 4 MiB) and is aligned to its own size.

- **Metadata:** one byte per page (0.02% of RAM: 128 KiB for 512 MiB), carved
  at init from the first free run of RAM. `0x80|order` = head of a free
  block, `0x40|order` = head of an allocated block, `0` = inside a block,
  `0xff` = not usable (hole, reserved, or the metadata itself).
- **Free lists:** one doubly linked list per order, stored inside the free
  pages, so they cost no extra memory. RAM must be directly addressable
  (identity now; the kernel's linear map after K3b).
- **Buddies:** page numbers count from a 4 MiB-aligned base, so a block's
  buddy is `page ^ (1 << order)`. Freeing merges with free buddies up to
  order 10.
- **Checks:** `pmm_free` refuses an address that isn't the head of an
  allocated block of exactly that order (double frees, middles of blocks,
  reserved pages, wrong order, outside RAM) and changes nothing.
- **Safety:** range ends saturate instead of wrapping past 2^64 (a reserved
  "rest of memory" size of ~0 reserves the rest); page 0 is never handed
  out, because 0 means "none" and ends the free lists; `pmm_alloc` checks a
  list head's metadata before trusting it.
- **Limits:** metadata covers one span from the lowest to the highest RAM
  address, so two banks far apart waste metadata on the hole.
- **Locking (K4):** in the kernel build `pmm_alloc`, `pmm_free` and
  `pmm_release_held` take the `pmm` spinlock (IRQs masked), so any CPU and
  interrupt handlers may call them.

## Boot setup (`kernel/mm/memory.c`)
- RAM: every node under `/` with `device_type = "memory"` or named exactly
  `memory` / `memory@...` (not `memory-controller`), unless its `status`
  says disabled; every `reg` entry. Up to 64 RAM and 64 reserved ranges.
- Reserved: the kernel image (`__kernel_start` to `__kernel_end`, .bss and
  boot stack included), the device tree blob, `/memreserve/` entries, and
  every `/reserved-memory` child's `reg` (a child without a readable `reg`
  is reported, not silently used). Every `reg` goes through `fdt_reg`, which
  translates through the buses' `ranges` since the hardening work
  (decision 008). `/reserved-memory` must have an empty `ranges`; for a
  non-conforming tree without one (K8), its children are reserved with
  `fdt_reg_raw` (untranslated: reserving too much is safe) and a `no-map`
  child stops the boot, since mapping it by a guessed address could map
  secure memory cacheable (`tests/boot/cases.d/k8-memory.sh`). An initrd named
  in `/chosen` is not read: the initfs is built into the kernel.
- Prints `c2o: memory: N MiB RAM, N MiB free; kernel N KiB, page metadata
  N KiB`, then a self-test allocates one block of every order, writes both
  ends, checks them, frees them and requires the free count to come back
  (orders larger than free memory allows are skipped on small machines).

## Tests
- Host `test_pmm` (56,293 checks): exact free counts with reserved pieces
  (one not page-aligned), alignment of every order, exhausting RAM one page
  at a time (every page distinct, none reserved), merging back to 4 MiB
  blocks, bad frees refused, 20,000 random alloc/free operations with block
  contents checked, two RAM ranges with a hole and unaligned edges, and
  nothing-usable cases.
- Host `test_fdt`: `/memreserve/` (none on QEMU virt, one in a hand-built
  blob, a block running off the end is refused) and child lookup.
- Host also covers ranges wrapping past 2^64, a reserved size of ~0, and
  metadata skipping a free run too small for it; random stress uses every
  order.
- Boot: `c2o: memory: 512 MiB RAM` and `c2o: pmm ok` in the el1 case, and a
  `small-ram` case with 10 MiB of RAM.

## RAM budget
At boot on QEMU virt with 512 MiB: the kernel image is 100 KiB (page-
aligned sections, .bss, boot tables, guard page and the 16 KiB boot stack),
page metadata 128 KiB, and the kernel's page tables a few pages. Both
count toward the 200 MiB base-system target.

## Virtual memory (K3b): `kernel/mm/pgtable.c`, `kernel/mm/vm.c`
See [decision 002](../decisions/002-kernel-address-space.md) for the layout.
- `pgtable.c` builds and reads translation tables (4 KiB granule, 4 levels):
  `pt_map(va, pa, size, flags)` with `PT_R/W/X/DEVICE/BLOCKS`, refusing W+X,
  Device+X, unaligned requests and conflicting mappings (an identical one is
  fine); `pt_translate` walks them. Host-tested (`test_pgtable`, 46 checks, including raw descriptors checked
  against values worked out by hand and VA/PA pairs that differ modulo 1 GiB).
- `vm.c`: `ioremap(pa, size)` returns `DEVICE_VBASE + pa`, from the boot
  tables before `vm_init` (recorded) and on demand after it. `vm_init` maps
  the kernel by section, all other RAM with 2 MiB blocks where it can, and
  every recorded device; then switches TTBR1, turns TTBR0 walks off and
  flushes the TLB.
- The page allocator now takes a `va_offset` and touches pages through the
  linear map.
- Boot tests: `fault-null` (read 0), `wx-text` (write to kernel text),
  `wx-data` (run code in .data), `stack-guard` (touch the guard page) must
  each fault with the right report; every normal case requires
  `c2o: kernel at 0xffff000040200000` and `c2o: mmu: kernel tables on`.
- Boot tests also: `wx-rodata` (write to rodata) and `big-ram` (4 GiB: RAM
  above the boot map joins after `vm_init`).
- Checked under Apple's hypervisor on an M3: EL1, EL2, one CPU, and 4 GiB at
  EL1 and EL2 (`tools/run-mac.sh --hvf [--el2] [--mem 4G]`).
- Mutation checks caught: TTBR0 left on, guard page mapped, data executable,
  rodata writable.

## K4 additions
- `pt_unmap(va, size)`: removes 4 KiB page mappings (all or nothing; a
  range inside a block or with a hole is refused). The caller invalidates
  the TLB.
- Stack slots: the boot stack and the 8 per-CPU exception stacks live in
  `.stacks` (linker script), each the upper 16 KiB of a 32 KiB slot whose
  lower half `vm_init` leaves unmapped; thread stacks get the same shape at
  `STACK_VBASE` (`vm_stack_alloc`/`vm_stack_free`). See
  [smp.md](smp.md).
- `ioremap` after `vm_init` and the page tables take the `vm` lock.

**Pages given back** (2026-12-24): `pmm_give(base, size)` takes whole pages
that were reserved at init and lets them join the free ones, all or nothing;
it refuses pages the allocator already has and its own table. `vfs_init` uses
it for the initfs archive (section `.initfs`, linker.ld), about 2.6 MiB.
