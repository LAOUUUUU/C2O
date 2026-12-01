# kernel/mm/

Memory management: finding RAM from the device tree, the physical page allocator, page-table building and the kernel's final address space. Details and tests are in [../../docs/modules/memory.md](../../docs/modules/memory.md) and [decision 002](../../docs/decisions/002-kernel-address-space.md).

## Files
| File | What |
|---|---|
| [pmm.c](pmm.c) | Buddy allocator over 4 KiB pages, orders 0 to 10 (4 KiB to 4 MiB), one metadata byte per page carved from free RAM. `pmm_init`, `pmm_alloc`, `pmm_free`, `pmm_release_held`, counters. `pmm_free` refuses anything that is not the head of an allocated block of that order. Page 0 is never handed out. In the kernel build every entry point takes the `pmm` lock (`LOCK_RANK_PMM`); the host tests build it without the lock. |
| [memory.c](memory.c) | Boot setup. `memory_init` collects RAM from `/memory` nodes and reserved ranges (kernel image, DTB, `/memreserve/`, `/reserved-memory`) and starts the allocator, holding back RAM above 2 GiB until the linear map exists. `memory_selftest` allocates and frees one block of every order. `memory_finish` hands the held RAM over after `vm_init`. Up to 64 RAM and 64 reserved ranges; no-map regions are listed for `vm.c`. |
| [pgtable.c](pgtable.c) | Builds and reads AArch64 stage 1 tables (4 KiB granule, 48-bit, four levels): `pt_init`, `pt_map`, `pt_unmap`, `pt_translate`, `pt_descriptor`, `pt_free` (a whole address space, optionally with its pages). `PT_U` makes EL0 pages (AP[1], nG, PXN, UXN unless executable). Refuses W+X, Device+X, unaligned requests and conflicting mappings; uses 2 MiB blocks where allowed. Pure table code with an allocator callback, so it is host-tested. Switching tables is `vm.c`'s job. |
| [uaccess.c](uaccess.c) | User memory access for system calls: `uaccess_check` (every page mapped as a user page in the process's own tables, writable for writes, below `USER_TOP`, no wrap), `copy_from_user`, `copy_to_user` (through the kernel's linear map, never the user address; nothing copied if the range is bad). Host-tested. |
| [vm.c](vm.c) | The kernel address space. `vm_init` maps the kernel by section (text RX, rodata R, data RW), all RAM in the linear map, recorded devices, leaves guard pages unmapped, switches TTBR1 and turns TTBR0 walks off. `ioremap` (device registers at `DEVICE_VBASE + pa`, before and after `vm_init`), `vm_stack_alloc` and `vm_stack_free` (32 KiB thread stack slots at `STACK_VBASE`, freed with a TLB invalidate on every CPU). Takes the `vm` lock. |

Rules: W^X is refused in `pt_map`, not only avoided; devices are mapped only through `ioremap`.
