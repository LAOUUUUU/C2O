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
- **Limits:** metadata covers one span from the lowest to the highest RAM
  address, so two banks far apart waste metadata on the hole; no lock yet
  (K4), and no allocation from interrupt handlers.

## Boot setup (`kernel/mm/memory.c`)
- RAM: every `memory*` node (or `device_type = "memory"`) under `/`, every
  `reg` entry.
- Reserved: the kernel image (`__kernel_start` to `__kernel_end`, .bss and
  boot stack included), the device tree blob, `/memreserve/` entries, and
  every `/reserved-memory` child's `reg`.
- Prints `c2o: memory: N MiB RAM, N MiB free; kernel N KiB, page metadata
  N KiB`, then a self-test allocates one block of every order, writes both
  ends, checks them, frees them and requires the free count to come back.

## Tests
- Host `test_pmm` (54,763 checks): exact free counts with reserved pieces
  (one not page-aligned), alignment of every order, exhausting RAM one page
  at a time (every page distinct, none reserved), merging back to 4 MiB
  blocks, bad frees refused, 20,000 random alloc/free operations with block
  contents checked, two RAM ranges with a hole and unaligned edges, and
  nothing-usable cases.
- Host `test_fdt`: `/memreserve/` (none on QEMU virt, one in a hand-built
  blob, a block running off the end is refused) and child lookup.
- Boot: `c2o: memory: 512 MiB RAM` and `c2o: pmm ok` in the el1 case.

## RAM budget
At boot on QEMU virt with 512 MiB: the kernel image is about 72 KiB
(including .bss and the 16 KiB boot stack) and page metadata 128 KiB. Both
count toward the 200 MiB base-system target.
