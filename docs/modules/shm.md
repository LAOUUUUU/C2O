# Shared-memory objects (K11a)

Pages that several processes map at once: the window server's client
buffers and scanout (G5, G9), later NT sections and Mach/POSIX shared
memory. Decision [023](../decisions/023-shared-memory-objects.md); design
note [research/k11a-shm/RESEARCH.md](../../research/k11a-shm/RESEARCH.md).
Mappings live in the user address space ([user-vm.md](user-vm.md)).

## Files
| File | What |
|---|---|
| `kernel/include/shm.h`, `kernel/mm/shm.c` | the object: pages, references, the table of live objects, limits, driver-owned objects; host-tested |
| `kernel/core/shmcall.c` | objects as files (a vnode per file), `shm_file`, `shm_of_file`, the calls `shm_create`, `shm_restrict`, `vm_stats` |
| `kernel/mm/uvm.c`, `kernel/include/uvm.h` | `UVM_SHM` regions: `uvm_map_shm`, faults from the object's pages, unmap/protect/destroy that never free them |
| `kernel/core/vmcall.c` | `mmap(..., C2O_MAP_SHARED, fd, off)` |
| `kernel/core/ktest_k11a.c` | boot tests `c2o.test=shm-objects`, `shm-stress`, `k11a-all` |
| `user/shmtest.c` | the user side of the boot tests |
| `tests/host/test_shm.c`, `tests/host/test_uvm.c` | host tests |
| `tests/boot/cases.d/k11a.sh`, `tests/boot/k11a_mutate.py` | boot cases, mutation checks |

## The object
`struct shm` (private to `shm.c`): a reference count, an id (never
reused; `fstat`'s `ino`), the pid it is charged to, its size in pages and
one physical address per page. `shm_create(size, owner, &o)` takes a slot
and checks the owner's limits under the table lock, then allocates and
zeroes every page outside it; on any error nothing is left behind. A
`dsb ishst` at the end puts the zeros before any mapping. The page array
never changes after that, so `shm_page(o, i)` needs no lock.

`shm_create_phys(pa, npages, release, arg, &o)`: contiguous pages a driver
owns (Normal memory); never freed by the object, `release(arg)` runs once
when the last reference goes. Charged to the kernel (owner 0).

References: `shm_get`/`shm_put` (atomic). Every open file's vnode holds
one, every `UVM_SHM` region piece holds one, kernel holders hold theirs.
The last put takes the object out of the table, then frees its pages (or
calls `release`).

A vnode's release runs under the VFS lock, so closing the last file on an
object doesn't put it there: the node goes on a lock-free list and the
`shm-free` kernel thread puts it (freeing 65,536 pages or calling a
driver's `release` with the VFS lock held would stall every file
operation, or deadlock a `release` that uses the VFS). `shm_flush()` does
the queued puts at once and returns when they are done; `vm_stats`, every
`shm_create` (so just-closed objects don't count against the limits) and
the boot tests call it, so counts are exact. A driver's `release` runs in
whichever thread put last: never under the VFS lock, maybe under a
process's `vm_lock` (its munmap or exit).

| Limit | Value | Over it |
|---|---|---|
| one object | `C2O_SHM_SIZE_MAX` 256 MiB | `C2O_EINVAL` |
| live objects per creating pid | `C2O_SHM_PROC_OBJECTS` 256 | `C2O_EAGAIN` |
| bytes per creating pid | `C2O_SHM_PROC_BYTES` 512 MiB | `C2O_EAGAIN` |
| all processes' objects together | half the machine's RAM | `C2O_EAGAIN` |
| processes' objects in the table | `SHM_MAX_OBJECTS` - `SHM_KERNEL_SLOTS` = 960 | `C2O_EAGAIN` |
| live objects in the machine | `SHM_MAX_OBJECTS` 1,024 | `C2O_EAGAIN` |

The charge stays with the creator (it doesn't move when the fd is passed).
The kernel (owner 0: drivers' buffers, the scanout) has none of the
per-process limits and 64 table slots nobody else can take, so processes
can't starve a driver out. A create counts in `shm_usage`/`shm_totals`
from the moment it takes its slot, while its pages are still coming.

## Files and calls
- `shm_create(size, flags)` (call 44): flags 0; a new object charged to
  the caller and an fd open for reading and writing.
- `shm_restrict(fd)` (45): a new fd on the same object, open for reading
  only (any shm fd, read-only ones too). `C2O_EINVAL` for other files.
- The fd can't be read (`C2O_EINVAL`) or written (`C2O_EROFS`); `fstat` gives
  `C2O_T_SHM`, the size in bytes and the id.
- `mmap(addr, len, prot, C2O_MAP_SHARED [| FIXED | NOREPLACE], fd, off)`:
  `off` page-aligned, `[off, off+len)` inside the object (`C2O_EINVAL`
  otherwise), `prot` 0, R or R|W (X: `C2O_EINVAL`; W from a read-only fd:
  `C2O_EBADF`), not with `ANON`, `RESERVE` or `GUARD`. A non-shared map of
  a shm fd (a private copy) is refused.
- `mprotect` works within `maxprot`: R|W for a writable fd, R for a
  read-only one, never X.
- `vm_stats(pid, struct c2o_vmstats *)` (46): pid 0 = the caller; another
  program's figures need the right to control it (as `kill`: the same user
  and no privilege the caller lacks, or `C2O_PRIV_PROC_ANY`; else
  `C2O_EPRIV`, [permissions.md](permissions.md)). It gives the
  process's own pages, shared pages present, shared bytes mapped, regions,
  the objects and bytes charged to it, and the machine's live objects and
  their pages. `C2O_ESRCH` for no such process.
- Passing: spawnx's fd map (`C2O_SPAWNX_FDMAP`) copies the fd into the
  child; channels (K11b) carry it too.
- Services (version 1, grown; check `size`): `shm_create`, `shm_restrict`,
  `vm_stats`; `vm_map` takes `C2O_MAP_SHARED`.
- Kernel (G5's devctl): `shm_create`/`shm_create_phys`, then
  `shm_file(o, flags, &file)` and `fd_install`; `shm_of_file` finds the
  object behind a file.

## Mappings (`UVM_SHM`)
A region keeps the object (`file`) and the object offset of its start
(`foff`). Splits take a reference for the new piece; neighbouring pieces
of the same object at following offsets with the same protection join
again (one reference), so per-page `mprotect` round trips don't use up the
4,096-region cap. A fault maps the object's page with the region's flags
(nothing allocated). Guard pages are refused on shared regions.

Kernel copies: `read()` into shared memory goes through uaccess, which
honours the page's write permission. `uvm_poke` (`UVM_KERNEL`) ignores
EL0 permissions by design (exec builds read-only code with it), so it
also writes a read-only shared view: don't use it on a live space for
anything a program asked for.

Lifetimes and the TLB: unmap, protect and FIXED maps drop entries with
break-before-make + `TLBI VALE1IS` (the ASID) per page and one `DSB ISH`
for the region (shared pages are never freed there), and only then put
the region's reference; exit invalidates the whole ASID before
`uvm_destroy`, which takes shared pages out of the tables before
`pt_free` frees the leaves, then puts the references. So no CPU can reach
a page after its object freed it. Every mapping (EL0 views and the
kernel's linear map) is Normal write-back inner-shareable memory: no data
cache maintenance between CPUs, and never code in shared pages. The kernel
touches object pages only through the linear map, never a user address
(PAN stays on).

`struct uvm` counts `shm_pages` (present) and `shm_bytes` (mapped) apart
from `pages` (its own).

## Tests
- Host: `test_shm` (create/put against a model, ids never reused, zeroed
  pages, every limit, out of memory leaving nothing, driver objects and
  their release, the full table); `test_uvm` grew two spaces sharing an
  object (each sees the other's bytes, read-only views, protect splits,
  unmap never frees object pages, the object outliving one space), and a
  random model of shared and anonymous regions in two spaces over two
  objects (every present page is the right object page, counters match).
- Boot (`cases.d/k11a.sh`): `k11a-shm` (refusals, views, read-only fds,
  `vm_stats` of itself and of a child, a child seeing the parent's writes
  and the other way, a read-only fd and a read-only mapping each killed on
  write, an object outliving its creator's hold (a pipe says when the
  child may map it), a partial unmap, FIXED over shared pages, a full fd
  table (`C2O_EMFILE`, no object left), exec with shared mappings live,
  4 threads racing creates up to exactly the per-process limit, a driver
  object released once and never under the VFS lock, every page and
  object back) and `k11a-shm-1cpu` (one CPU: the `shm-free` thread can't
  run ahead, so the counts really need `shm_flush`); `k11a-stress` on 4, `-1cpu` and `-8cpu` (5 processes x 4
  threads mapping, writing, protecting and unmapping one object at random
  offsets, counting with atomics in it, one process killed in the middle);
  `k11a-all-el2`.

Mutation checks: `tests/boot/k11a_mutate.py`, 49 mutants, 47 caught; the
2 survivors are equivalent (the explicit X refusal in `uvm_map_shm`,
already covered by `maxprot`; a non-shm file in a shared map, already
refused by the range check).

## Limits
- No copy-on-write mappings of an object, no resizing, no names (user
  space names objects over K11b).
- One object = one fd per open; `C2O_FD_MAX` (256) bounds what one process
  holds open, not what it maps.
- The page array is one `kmalloc` (8 bytes a page): a 256 MiB object needs
  a 1 MiB contiguous block, which a fragmented machine may not have
  (`C2O_ENOMEM`); window buffers (16 MiB: 32 KiB) are far from that.
- No shared futexes yet: K9's futex waits are private to a process, so
  two processes can't wait on a word in shared memory (they can signal
  each other over a channel, K11b; shared futexes are a later step).
- Driver objects must be Normal memory (no device or non-cacheable
  attributes yet).
