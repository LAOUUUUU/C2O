# 010: The user address space (K8 part b)

**Date:** 2026-12-01 · **Status:** accepted (K8 part b; the Mac plan's K-a
and the Windows plan's KP1)

Design note: [research/k8-personality-services/RESEARCH.md](../../research/k8-personality-services/RESEARCH.md)
(part b sketch). Module page: [docs/modules/user-vm.md](../modules/user-vm.md).
Builds on [009](009-personality-services-v2.md).

## Decision
- **One region list per process** (`struct uvm`, `kernel/mm/uvm.c`):
  sorted, non-overlapping regions of four kinds: `ANON` (memory of its own),
  `FILE` (a private copy of a file's bytes), `RESERVED` (address space only)
  and `GUARD` (nothing, ever: the null guard, `__PAGEZERO`, the gap under a
  stack). Everything that maps user memory goes through it.
- **Pages on first touch.** Committed regions hold no pages until a fault
  (from EL0, or a kernel copy through uaccess) brings one in: zeroed for
  `ANON`, read with `vfs_pread` for `FILE` (zeros past the file part).
  Exec's segments get their file bytes at exec (the kernel writes them),
  their zero tails and the whole stack only when touched. Mapping 1 GiB in
  a 512 MiB machine costs nothing until it is used.
- **Never W+X**: `uvm.c` refuses it on map and on protect, whatever
  `maxprot` says, and `pt_map` refuses it again. A page becoming
  executable is cleaned to the point of unification through the kernel's
  alias and every CPU's instruction cache is invalidated (`IC IALLUIS`)
  before the executable mapping exists.
- **Live changes are break-before-make with `TLBI VALE1IS`** (the
  process's ASID, the page) and `DSB ISH`, for every unmap, protection
  change, guard change and guard hit, before a page is freed. A space being
  built has no ASID yet and needs none of it.
- **No access** (`prot 0`) maps present pages as `PT_UNONE`: user space,
  ASID-tagged (`nG`), no EL0 access, never executable. Never a kernel
  (global) mapping in the low half.
- **Guard pages are one-shot** (Windows `PAGE_GUARD`): the first touch of
  each clears it and counts a hit; a one-page guard right on top of a
  reserved range moves down a page when touched (a stack growing down, as
  Windows grows its stacks). The kernel's own copies don't trip guards.
  Telling the personality about a hit is K9's exception delivery.
- **Native calls** 25 `mmap(addr, len, prot, flags, fd, off)`, 26 `munmap`,
  27 `mprotect`; flags `ANON`, `FIXED` (replaces, never a guard range),
  `NOREPLACE` (`C2O_EEXIST`), `RESERVE` (address space only; with `FIXED`
  over memory: decommit), `GUARD`. Kernel-picked addresses are 64 KiB
  aligned (Windows' allocation granularity, a multiple of Darwin's 16 KiB)
  and below `USER_IMAGE_TOP` (under 2^47).
- **Services**: the table (version 1) grew `vm_map`, `vm_unmap`,
  `vm_protect`, `vm_query`; modules check `size` before using them.
- **Exec reads files into a kernel view window** (512 MiB of kernel address
  space, tables made at boot): fresh pages, contiguous for the format's
  loader, freed after the build. The 4 MiB heap-block limit is gone;
  program files may be up to 256 MiB.
- `vfs_pread`: file mappings read at an offset without moving the open
  file's shared offset.

## Why
- One list serves exec, mmap, the tracks' reserve/commit and queries, and
  keeps W^X and TLB maintenance in one file.
- Lazy pages make big stacks (Darwin's 8 MiB, Windows' 1 MiB reserve) and
  big reservations free until used.
- Keeping guard pages one-shot with stack growth in the kernel gives
  Windows its stack semantics before user exception delivery exists.

## Rejected
- Sharing file pages with the page cache (copy-on-write): ramfs has no page
  cache to share; private copies are simple and correct for now.
- Taking the view window's pages straight into the process (zero-copy
  exec): later, if exec time matters.
- A writable alias for code pages (JITs, K-h): still refused.

## Consequences
- `user_fault` returns when a fault was served; the program retries.
- uaccess calls a hook for absent pages; every `pgtable` handed to uaccess
  is the first member of a `struct uvm`.
- One thread per process still: nothing races a fault against an unmap.
  K9's threads need a lock per space here.
