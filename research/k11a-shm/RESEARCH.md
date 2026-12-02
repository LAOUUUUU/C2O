# K11a: shared-memory objects

**Date:** 2026-12-01 · **Status:** design note for K11a (decision 023)

## Question
How do two processes share pages? The desktop plan needs it first: G5
hands a process kernel-owned display buffers, and G9's clients draw into
shared buffers the window server composites (research/desktop/RESEARCH.md
sections 2.1, 2.2, 3). The Windows track later needs section objects
(`CreateFileMapping`/`MapViewOfFile`), the Mac track memory entries and
POSIX `shm_open` (Chromium/Electron).

## Context (what K8 and K9 left)
- One region list per process (`kernel/mm/uvm.c`, decision 010): `ANON`,
  `FILE` (a private copy), `RESERVED`, `GUARD`; pages on first touch;
  never W+X; break-before-make with `TLBI VALE1IS` + `DSB ISH` for every
  live unmap or protection change; exit invalidates the whole ASID before
  `uvm_destroy`.
- K9: `p->vm_lock` (a kmutex) covers the space, every fault and every
  user copy; the order is vm_lock, then vfs_lock.
- Descriptors are files on vnodes; a pipe end is a vnode outside any
  directory (`vfs_file_new`). spawnx's fd map (`C2O_SPAWNX_FDMAP`) copies
  chosen fds into a child. K11b's channels will carry files too.

External facts (official docs first): [EXTERNAL.md](EXTERNAL.md).

## Design

### 1. The object (`kernel/mm/shm.c`, host-tested)
- `struct shm`: a reference count, a unique id (never reused, shown as
  `ino` in fstat), a size in pages, the pid it is charged to, and its
  pages: one physical address per page, **all allocated and zeroed at
  create**. The page array never changes afterwards, so a fault only reads
  it: no lock on the fault path, and no fault can run out of memory (the
  compositor never dies of a lazy allocation).
- **The size is fixed at create** (the size is sealed from the start).
  Nothing can shrink a buffer under a reader, so the SIGBUS problem that
  seals solve elsewhere can't happen. A Darwin `ftruncate`-once maps onto
  creating the object at that moment; NT sections have a fixed size too.
- **References**: every handle (an open file's vnode), every region piece
  that maps it and every kernel holder. The last `shm_put` takes it out of
  the table and frees its pages. Mapping pieces hold references, so a page
  is never freed while any table can still reach it.
- **Driver-owned objects** (`shm_create_phys`): physically contiguous
  pages a driver already owns (G5's scanout, a carve-out); the object never
  frees them and calls the driver's release callback when the last
  reference goes. Normal cacheable memory only (same attributes as the
  kernel's linear map, so no mismatched aliases).
- **A table** of live objects (`SHM_MAX_OBJECTS` = 1,024 slots, one
  spinlock `LOCK_RANK_SHM` 42 that nests nothing: pages are allocated and
  freed outside it) for limits, accounting and the "every page came back"
  tests.
- **Limits**: one object at most `C2O_SHM_SIZE_MAX` (256 MiB); per pid at
  most `C2O_SHM_PROC_OBJECTS` (256) live objects and `C2O_SHM_PROC_BYTES`
  (512 MiB) charged; all processes together at most half the RAM, and 64
  of the 1,024 table slots only for the kernel (after the review). Over a limit: `C2O_EAGAIN`; out of pages:
  `C2O_ENOMEM` with nothing left behind. The charge stays with the creator
  (it moves nowhere when the fd is passed); a dead creator's objects still
  count in the system totals until their last reference goes.

### 2. Handles: files (`kernel/core/shmcall.c`)
- An object is reached through an fd. Each file has a small vnode of its
  own (`C2O_T_SHM`) that holds one object reference; closing the last file
  on it drops that reference. No read/write on the fd (mapping only);
  `fstat` gives type, size and id.
- **Read-only handles**: `shm_restrict(fd)` makes a new fd on the same
  object opened for reading only. A shared writable mapping needs an fd
  open for writing, so the window server can hand a client a read-only
  handle to a page it writes (the global state page), and a client can
  give the server a read-only view of its buffer.
- **Passing**: spawnx's fd map today (the fd is copied like any other);
  K11b's channels carry the file later. Nothing new is needed for either.

### 3. Mappings (`UVM_SHM` regions in `uvm.c`)
- `mmap(addr, len, prot, C2O_MAP_SHARED [| FIXED | NOREPLACE], fd, off)`:
  `off` page-aligned, `[off, off+len)` inside the object (mapping past the
  end is refused, as NT does, instead of faulting later), `prot` R or R|W.
  **Never executable**: `maxprot` is R|W for a writable fd and R for a
  read-only one, never X, so `mprotect` can't add it either (no
  writable-and-executable aliases between two mappings: the JIT trick stays
  refused, decision 010).
- A region of kind `UVM_SHM` keeps the object (`file` field) and the
  object offset of its start (`foff`). Splits take a new reference; pieces
  of one object at following offsets merge again (after the review:
  per-page protection round trips would otherwise use up the region cap).
- **Faults**: the page comes from the object's array (no allocation) and
  is mapped with the region's protection. Protection faults, `prot 0` and
  W on a read-only mapping are refused as for `ANON`.
- **Unmap / protect / exit**: the page-table entry is removed with the
  existing break-before-make + `TLBI VALE1IS` (the space's ASID) +
  `DSB ISH`, but **the page is not freed**: it belongs to the object. The
  region's reference is put only after that. At exit the whole ASID is
  invalidated first, then `uvm_destroy` unmaps shared pages before the
  tables are freed (`pt_free` frees leaves) and puts the references.
- **TLB and caches across CPUs**: every live change to a page of a shared
  object is invalidated in all CPUs (inner-shareable TLBI) before its
  reference goes, so no CPU can still reach a page once the object frees
  it. All mappings (EL0 views and the kernel's linear map) are Normal
  write-back inner-shareable memory, coherent between CPUs: no cache
  maintenance for data. Code never lives in shared memory (no X).
- **Kernel access** goes through the linear map (`phys_to_virt`) only,
  never through a user address, so PAN never needs to be lifted for it.
  Pages are zeroed before the object is published (a store barrier at
  the end of create), so no CPU sees stale bytes through a new mapping.
- Kernel copies (`uvm_poke`/`peek`, `read()` into a shared buffer) work on
  shared regions like on `ANON` ones.
- `FIXED|RESERVE` over a shared range (decommit) just unmaps it.
- The last close of an object's fd is put by a kernel thread, not under
  the VFS lock where vnodes are released (after the review).
- No private (copy-on-write) mappings of an object yet: `PAGE_WRITECOPY`
  and Darwin `MAP_PRIVATE` on a shm fd are refused (`C2O_EINVAL`) until a
  track needs them.

### 4. Accounting (for `resources`)
`vm_stats(pid, struct c2o_vmstats *)` (pid 0 = the caller): private pages
present, shared pages present in its tables, bytes of shared regions, the
objects and bytes charged to it, and its region count. The machine-wide
totals (objects, pages) come with it.

### 5. Calls and services
| Native | |
|---|---|
| 44 `shm_create(size, flags)` | a new object (size rounded up to pages, flags 0) and an fd open for reading and writing |
| 45 `shm_restrict(fd)` | a new read-only fd on the same object |
| 46 `vm_stats(pid, out)` | section 4 |
| 25 `mmap` + `C2O_MAP_SHARED` (0x20) | section 3 |

The service table (still version 1, grown, check `size`) gets
`shm_create`, `shm_restrict` and `vm_stats`; `vm_map` already takes the
new flag. The kernel API for drivers (`shm.h`): `shm_create`,
`shm_create_phys`, `shm_get/put`, `shm_page`, and `shm_file` (shmcall.c)
to turn an object into a file a devctl installs as an fd (G5).

## Rejected
- **Pages on first touch** (as `ANON`): a fault would allocate under two
  processes' locks, the page array would need a lock, and a buffer could
  fail to appear in the middle of a frame. Shared buffers are written in
  full anyway.
- **Resizable objects with seals** (memfd style): every mapping would
  need re-checking on shrink; a fixed size gives the same safety with no
  code. Revisit if a track needs `SetEndOfFile` on a pagefile section.
- **A separate handle table** for objects: fds already pass through
  spawnx, close on exit and will ride K11b's channels.
- **Executable shared memory**: two mappings of one page, one W and one
  X, is W+X by another name.

## Tests
- Host (`test_shm`): the object table against a model (create/put in
  random orders, ids never reused, limits, every page back, phys objects
  and their release), `test_uvm` grows `UVM_SHM` cases (two spaces see
  each other's bytes through one object, splits and references, unmap
  doesn't free object pages, destroy, W on a read-only mapping, never X).
- Boot (`tests/boot/cases.d/k11a.sh`, `user/shmtest.c`): two processes
  see each other's writes; a read-only mapping and a read-only fd fault on
  write (the child is killed with the fault status); bad maps refused;
  every page back after the processes exit (the machine's free page count
  and object count before and after); race stress with threads mapping,
  touching and unmapping one object while children do the same, on 1, 4
  and 8 CPUs; and under HVF on the M3.
