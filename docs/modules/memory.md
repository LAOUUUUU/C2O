# Physical memory (K3a)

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
  address, so two banks far apart waste metadata on the hole; no lock yet
  (K4), and no allocation from interrupt handlers.

## Boot setup (`kernel/mm/memory.c`)
- RAM: every node under `/` with `device_type = "memory"` or named exactly
  `memory` / `memory@...` (not `memory-controller`), unless its `status`
  says disabled; every `reg` entry. Up to 64 RAM and 64 reserved ranges.
- Reserved: the kernel image (`__kernel_start` to `__kernel_end`, .bss and
  boot stack included), the device tree blob, `/memreserve/` entries, and
  every `/reserved-memory` child's `reg` (a child without a readable `reg`
  is reported, not silently used). Not yet: `ranges` translation under
  /reserved-memory, and the initrd from `/chosen` (K6).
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
  `small-ram` case with 8 MiB of RAM.

## RAM budget
At boot on QEMU virt with 512 MiB: the kernel image is about 72 KiB
(including .bss and the 16 KiB boot stack) and page metadata 128 KiB. Both
count toward the 200 MiB base-system target.
