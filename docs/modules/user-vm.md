# The user address space (K8 part b)

A process's memory: regions, pages on first touch, mmap/munmap/mprotect,
guard pages, private file mappings, and exec without the 4 MiB limit.
Decision [010](../decisions/010-user-vm.md); exec and the personality
hooks are in [exec.md](exec.md).

## Files
| File | What |
|---|---|
| `kernel/include/uvm.h`, `kernel/mm/uvm.c` | the region list, faults, unmap/protect/guard, the kernel's copies, TLB and cache maintenance |
| `kernel/core/vmcall.c` | mmap/munmap/mprotect/query for a process, the EL0 fault path, the uaccess hook, VFS files for `FILE` regions |
| `kernel/mm/uaccess.c` | `uaccess_fault`: absent pages come in through the user VM |
| `kernel/mm/pgtable.c` | `PT_UNONE` (no EL0 access, ASID-tagged), `pt_prealloc` |
| `kernel/mm/vm.c` | the file view window (`vm_view_alloc`/`vm_view_free`, 512 MiB, tables at boot) |
| `kernel/core/exec.c` | program files read into the view window (up to 256 MiB) |
| `kernel/fs/vfs.c` | `vfs_pread` |

## Regions
`struct uvm` holds the page tables (first member) and a sorted list of
`struct uvm_region { start, end, kind, prot, maxprot, flags, file, foff, fend }`:

| Kind | Pages | Notes |
|---|---|---|
| `UVM_ANON` | on first touch, zeroed | exec segments get their file bytes at exec |
| `UVM_FILE` | on first touch, read from the file (`foff`), zeros from `fend` | private: writes stay in the process; holds a file reference per piece |
| `UVM_RESERVED` | none | a later map may take it (commit) |
| `UVM_GUARD` | none, ever | can't be unmapped, protected or mapped over |
| `UVM_SHM` (K11a) | on first touch, the object's own | a `C2O_MAP_SHARED` map of a shm fd; never executable ([shm.md](shm.md)) |

`UVM_F_GUARDPG` on a committed region: present pages are mapped
`PT_UNONE`; the first user touch of a page clears its guard (the region is
split around it), counts `guard_hits`, and if it was the lowest page of a
guard sitting on a reserved range, that range's top page becomes the next
guard.

Unmap, protect and guard split regions at the range's edges (slots are
reserved first, so a failure changes nothing). Pointers into the array go
stale after any insert; the code looks regions up again after splitting.

## Faults
`user_fault` → `vm_user_fault` for data and instruction aborts from EL0
with a translation (0x04-0x07) or permission (0x0c-0x0f) fault code and a
valid FAR, with interrupts on: `uvm_fault(vm, far, READ/WRITE/EXEC)`.
Served faults return to EL0; anything else is reported and kills the
process as before. `uvm_fault` refuses addresses outside committed
regions, `prot 0`, writes to non-writable and execution of non-executable
regions; a new page in an executable region is cleaned and the I-caches
invalidated before it is mapped. Kernel copies (`uvm_poke/peek`, exec's
`exec_write`) use `UVM_KERNEL`: no protection check, no guard trips.

## Native calls (c2o_abi.h)
- `mmap(addr, len, prot, flags, fd, off)` → address. `len` rounds up to
  pages; `prot` any of R/W/X or 0, never W with X. Without `FIXED` or
  `NOREPLACE`, `addr` is a hint (taken if free and page-aligned), else the
  highest free 64 KiB-aligned range under `USER_IMAGE_TOP`. `FIXED`
  replaces what is there (not guard ranges), `NOREPLACE` fails with
  `C2O_EEXIST`. `RESERVE`: address space only; `FIXED|RESERVE` over memory
  gives its pages back (decommit). `GUARD`: the pages start as one-shot
  guards. Without `ANON`: a private copy of `fd` (open for reading, a
  regular file) from `off` (page-aligned). With `C2O_MAP_SHARED`, `fd` is a
  shared-memory object instead ([shm.md](shm.md)).
- `munmap(addr, len)`: page-aligned `addr`; holes are fine; guard ranges
  are refused (`C2O_EINVAL`).
- `mprotect(addr, len, prot)`: every page must be committed and allowed by
  `maxprot`; never W+X.

## Services (services.h, version 1, `size` grew)
`vm_map`, `vm_unmap`, `vm_protect` (as the native calls, on the calling
process) and `vm_query(va, struct c2o_vminfo *)` (the region or free gap
holding `va`: bounds, kind, prot, maxprot, guard).

## Tests
- Host: `test_uvm` (275,000+ checks: regions against a brute-force model,
  random map/reserve/unmap/protect/touch against a page model, unmap and
  protect splits, W^X, `maxprot`, guard pages and stack growth, file
  regions through fake file operations with short reads and reference
  counts, out-of-memory, the region cap), `test_uaccess` (the fault-in
  hook), `test_pgtable` (`PT_UNONE`, `pt_prealloc`).
- Boot: `user-vm` and `user-vm-1cpu` (`user/vmtest.c`: anonymous memory,
  holes, fixed/noreplace/hinted maps, RW↔RX 64 times running new code,
  reserve/commit/decommit, guard pages, no access, file mappings with
  offsets and private writes, `read()` into absent pages, the stack guard,
  six children that must be killed, 1 GiB mapped lazily in 512 MiB;
  `user/bigprog.c` run from a file of over 6 MiB the test writes to /tmp), and `k8-hooks` (reserve, commit, a
  guard page growing down, query and decommit through the service table).

## Limits
- K9: every thread of a process shares the space; `p->vm_lock` covers it
  (see [threads.md](threads.md)), and guard hits are reported to the
  personality's `fault` hook and to native programs that catch SEGV.
- File mappings are private copies: no shared file mappings, no page cache
  (only shared-memory objects map shared, [shm.md](shm.md)).
