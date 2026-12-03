# 023: Shared-memory objects (K11a)

**Date:** 2026-12-01 · **Status:** accepted (K11a; the desktop plan's
client buffers and scanout, later NT sections and Mach/POSIX shared memory)

Design note: [research/k11a-shm/RESEARCH.md](../../research/k11a-shm/RESEARCH.md).
Module page: [docs/modules/shm.md](../modules/shm.md). Builds on
[010](010-user-vm.md) (the region list) and [018](018-threads-signals-pipes.md)
(the address-space lock, fds passed through spawn).

## Decision
- **An object is a fixed number of pages, all allocated and zeroed when it
  is made.** The size never changes (it is sealed from the start); the
  page array never changes either, so faults read it without a lock and
  can't run out of memory.
- **Reached through file descriptors.** Each open file has its own small
  vnode (`C2O_T_SHM`) holding one object reference. Passing an object is
  passing an fd (spawnx's fd map now, K11b's channels later).
- **Read-only handles:** `shm_restrict(fd)` gives a read-only fd on the
  same object; a writable shared mapping needs an fd open for writing, and
  a read-only fd's mappings have `maxprot` R, so `mprotect` can't widen
  them.
- **Never executable.** A shared region's `maxprot` never has X: two
  mappings of one page, one writable and one executable, would be W+X.
- **`UVM_SHM` regions** in the existing region list; pages come from the
  object on first touch; unmap, protect, exec and exit drop the page-table
  entries with the usual break-before-make and inner-shareable TLBI, but
  never free the pages: the object does, when its last reference (handles,
  region pieces, kernel holders) goes. Pieces of one object at following
  offsets join again.
- **Driver-owned objects** (`shm_create_phys`) over contiguous pages a
  driver keeps (G5's scanout); a release callback instead of freeing.
- **Limits:** 256 MiB per object, 256 live objects and 512 MiB charged per
  creating process, half the RAM for all processes' objects together,
  1,024 objects in the machine of which 64 only the kernel (drivers) may
  take; over them `C2O_EAGAIN`. The charge stays with the creator.
- **The last close doesn't free under the VFS lock:** a released vnode is
  queued and a `shm-free` kernel thread puts it; `shm_flush()` makes the
  counts exact where they must be (`vm_stats`, `shm_create`, tests).
- **Calls** 44 `shm_create(size, flags)`, 45 `shm_restrict(fd)`,
  46 `vm_stats(pid, out)`, and `mmap(..., C2O_MAP_SHARED, fd, off)` with
  `[off, off+len)` inside the object. Services `shm_create`,
  `shm_restrict`, `vm_stats` (table version 1, grown). Lock rank 42
  (`LOCK_RANK_SHM`, nests nothing).

## Why
- Eager pages: a compositor must not fault on an allocation in the middle
  of a frame, and buffers are written in full anyway; the page array
  needing no lock keeps the fault path as simple as an anonymous page.
- A fixed size gives what seals give elsewhere (no buffer shrinking under
  a reader) with no extra code; NT sections and Darwin's one-time
  `ftruncate` fit it.
- Files already close at exit, pass through spawn and will pass through
  channels; a separate handle table would duplicate all of that.

## Rejected
- Lazy pages (a lock in the fault path, out-of-memory mid-frame).
- Resizable objects with seals.
- Copy-on-write (private) mappings of an object: refused until a track
  needs `PAGE_WRITECOPY` or Darwin `MAP_PRIVATE` on shared memory.
- Executable shared memory (JIT double mapping).
- Named objects in the kernel: naming belongs to user space (the window
  server, a Mach bootstrap, NT's object manager in ntdll) over K11b.

## Consequences
- `struct uvm` counts `shm_pages` (present) and `shm_bytes` (mapped)
  apart from its own `pages`; `vm_stats` reports both and the objects a
  process created (for `resources`).
- `uvm_destroy` takes shared pages out of the tables before `pt_free`
  frees the leaves.
- G5 makes its devctl buffers with `shm_create`/`shm_create_phys` and
  hands them out with `shm_file` + `fd_install`.
