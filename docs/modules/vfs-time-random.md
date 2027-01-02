# File-system basics, wall clock, random numbers (K10)

See [decision 024](../decisions/024-vfs-time-random.md) for the why and the
design note in [research/k10-vfs-time-entropy](../../research/k10-vfs-time-entropy/RESEARCH.md).
K6's page ([files.md](files.md)) still describes the VFS's shape; this page
covers what K10 changed and added.

## What K10 adds
- **Limits:** 255-byte names, 4 KiB paths, 256 descriptors per process.
- **The walk** goes component by component: mounts entered at any step,
  symbolic links spliced in lexically (40 at most), overlays for
  personalities.
- **Symbolic links, rename, owners/modes/flags, four times, ftruncate,
  statfs**, sparse files up to 512 GiB in ramfs.
- **Case-insensitive, case-preserving file systems** with one frozen fold
  rule (WTF-8, Unicode 17.0 simple uppercase per UTF-16 unit).
- **Path overlays**: a read-only union per personality (the Darwin root
  overlay of the Mac track).
- **The wall clock** from the PL031 RTC and nanosecond clocks.
- **A kernel CSPRNG** (ChaCha20 fast-key-erasure over a SHA-512 pool) fed by
  the DTB seed, RNDR, virtio-rng and timer jitter; `getentropy`; the PAuth
  keys and exec placement come from it.

## Files
| File | What |
|---|---|
| `kernel/fs/path.c`, `include/path.h` | `path_resolve` (now 255/4095), `path_split`, `path_get`/`path_put` (one page per path). |
| `kernel/fs/vfs.c`, `include/vfs.h` | The walker (`resolve_in`: mounts per step, link splicing, overlay pairs), overlays (`vfs_overlay_add[_owned]`, `_drop`, `_drop_owner`), `vfs_open_mode`, `vfs_statx/fstatx/setattr/fsetattr/rename/symlink/readlink/statfs/ftruncate`, `vfs_mount_ram`, merged-directory `readdir`. |
| `kernel/fs/ramfs.c` | Radix-tree file data, heap names and folded keys, links, metadata, `rename` (parent pointers stop a directory moving under itself), `statfs`, `ramfs_new_flags(RAMFS_FOLD)`. |
| `kernel/lib/fold.c`, `fold_table.h`, `include/fold.h` | WTF-8 checks, `fold_unit`, `fold_name`, `fold_equal`; the generated table. |
| `tools/fold_table.py` | Writes `fold_table.h` from the Mac's ICU; refuses anything but Unicode 17.0. |
| `kernel/core/clock.c`, `include/clock.h` | `clock_monotonic_ns`, `clock_realtime`, `clock_file_ns`, `clock_set_wall`, `clock_ticks_to_ns` (no 128-bit division). |
| `kernel/drivers/pl031.cpp` | The PL031 RTC: part number and "running" checked, read once. |
| `kernel/lib/crypto/chacha20.c`, `include/chacha20.h` | RFC 8439 block function. |
| `kernel/core/random.c`, `include/random.h` | Pool, generator, early stage (`random_early`), sources, jitter and its health tests, `getentropy`'s wait, the boot line. Lock rank 65. |
| `kernel/drivers/virtio_rng.cpp` | virtio entropy device (id 4): 64-byte requests, credited in full. |
| `kernel/core/harden.c` | `pauth_make_keys` takes the keys from `random_early`. |
| `kernel/core/exec.c`, `vmcall.c`, `include/uvm.h` | `uvm.top`: a random top per address space for kernel-picked places. |
| `kernel/core/syscall.c` | Calls 48-58; `open`'s mode; user paths in page buffers. |
| `kernel/core/services.c`, `include/services.h` | `vfs_overlay_add`, `vfs_mount_ram`, `random_bytes`, `clock_monotonic_ns`, `clock_realtime` (appended; table still version 1). |
| `kernel/core/ktest_k10.c`, `user/k10test.c` | Boot tests (below). |

## Native system calls added in K10 (`svc #0xC2`, number in x8)
| # | Call | Result |
|---|---|---|
| 8 | `open(path, len, flags, mode)` | K10: `mode` (x3, with CREATE; 0 = 0644), `C2O_O_NOFOLLOW` |
| 48 | `statx(path, len, flags, st)` | `struct c2o_statx`; flags `C2O_AT_NOFOLLOW` |
| 49 | `fstatx(fd, st)` | the same for an open file |
| 50 | `setattr(path, len, flags, a)` | `struct c2o_setattr` (mask `C2O_SET_*`); `EROFS` on an overlay entry |
| 51 | `fsetattr(fd, a)` | the same for an open file |
| 52 | `rename(old, olen, new, nlen, flags)` | `C2O_RENAME_NOREPLACE`; `EXDEV`, `EBUSY` (mount points), `EINVAL` (under itself) |
| 53 | `symlink(target, tlen, path, plen)` | any target but empty or with a NUL |
| 54 | `readlink(path, len, buf, cap)` | the target's length; at most `cap` bytes copied, no NUL |
| 55 | `statfs(path, len, st)` | `struct c2o_statfs`: bytes total/free/available, files, block size, longest name, `C2O_FS_FOLD`/`RDONLY`, kind, dev |
| 56 | `ftruncate(fd, size)` | grow (zeros) or shrink |
| 57 | `clock_ns(clock)` | `C2O_CLOCK_MONOTONIC` (since boot) or `REALTIME` (since 1970 UTC; `ENOENT` without an RTC) |
| 58 | `getentropy(buf, len, flags)` | 0; `len` ≤ 256; waits until seeded (`EINTR`), `C2O_GRND_NONBLOCK` → `EAGAIN` |
New errors: `C2O_ELOOP` -28, `C2O_EXDEV` -29, `C2O_EILSEQ` -30. New type
`C2O_T_LINK` 6.

## How a lookup goes
1. `path_resolve(cwd, path)`: canonical, lexical.
2. From the `/` mount's root, each component is looked up on the real side
   and, once an overlay has started, on the overlay side. A mount at the
   prefix walked so far replaces the real side's result; an overlay whose
   prefix equals it starts the overlay side at its target.
3. The overlay's result wins; if both are directories, both are kept.
4. A link in the way (or last, when following) is read; the path becomes
   (directory before it) + target + (rest), made canonical, and the walk
   starts again.
5. With `R_PARENT` the last component may be missing: callers get the
   directory on each side and the name.

## Randomness: boot lines
```
c2o: harden: pauth on (level 5, fpac), keys from the random generator; EL0 has its own key
c2o: random: seeded from dtb-seed rndr (768 bits); pauth keys and placement come from it
```
Other possibilities: `jitter: N batches ...`, `1 virtio-rng device, 64 bytes
from the host`, `now seeded (512 bits)` (seeded after the PAuth step: the
line then says the keys are weak), `not seeded yet ...: getentropy waits`.
Option `c2o.jitter=off` turns jitter off (tests use it to see each source
alone).

## Tests
- Host: `test_path` (new limits, 300,000 fuzzed paths against a model),
  `test_fold` (the table's shape, known answers incl. ı/ſ/ß/Kelvin/ɐ,
  every BMP unit idempotent, the table against ICU, WTF-8 edges, 300,000
  strings against a reference decoder and fold), `test_vfs` (K6's suite on
  the new walker; sparse files to 512 GiB), `test_vfs_k10` (limits, links
  incl. loops and chains of 40/41, rename, metadata and times with a fake
  clock, ftruncate, statfs, folding edges, overlays, then 100,000 random
  operations with rename on a plain mount and 100,000 with random-case
  spellings on a folding one, against a model), `test_rng` (RFC 8439
  vectors, the key-erasure layout, 1 MiB of output, reseeding, the
  estimate against floating point, both health tests at their cut-offs),
  `test_clock` (tick conversion against 128-bit maths, the wall clock).
- Boot (`tests/boot/cases.d/k10.sh`): `k10-all` (4 CPUs, 1 CPU, EL2):
  `k10test fs/time/random` and 8 placements; `k10-rndr`, `k10-jitter`,
  `k10-virtio-rng`, `k10-virtio-rng-only`, `k10-unseeded`: each entropy
  source alone, and none.
- Mutation checks (`tests/boot/k10_mutate.py`, 84 mutants): 78 caught (one, `rfs-rename-parent`, by timeout), 4 equivalent (`fold-bmp-only`, `walk-notdir`, `clock-sat`, `sys-open-mode`: each returns the same answer by another route, see docs/state.md), 2 not observable (`random-chunks`: lock hold time only; `early-carry`: needs a 8-31 byte DTB seed, which QEMU always overwrites). The first run left 17 survivors; 11 got tests (limits, fold length, exclusive create, truncation, quota, mode masks, an overlay file hiding a directory (it also holds nothing of it), EXDEV, the getentropy buffer check, and `k10-jitter` now requires that early jitter made the PAuth keys).

## Review findings fixed
- A write that stored nothing (bad buffer, quota full) no longer grows the
  file when it was aimed past the end.
- The 5-minute RNDR reseed in `random_bytes` now marks the generator seeded
  and wakes `getentropy`'s waiters (one crediting path, `credit_locked`,
  for every source); credit from the early stage short of 256 bits is
  carried forward.
- ramfs charges its heap use to the quota; `kmalloc_footprint(n)` gives
  the real size of an allocation (a 4,095-byte link target takes 8 KiB).
- Trailing slashes follow POSIX; `random_bytes` works in 256-byte pieces;
  the credited DTB seed is wiped after use; `c2o.jitter=off` must be a
  whole word; `clock_ticks_to_ns` is exact at any frequency (long
  division); the never-called virtio-rng refill is gone.

## Memory (fitting the `small-ram` machine)
- A process's working directory is a shared, counted string on the heap
  (`struct cwd`, `process_cwd_get`/`cwd_put`): a child shares its parent's
  until one of them changes it; `chdir` swaps the pointer under the fd
  table's lock, so a sibling thread never reads a half-written path.
- Descriptor tables keep fds 0-31 inline; the block for 32-255 is made on
  first need and freed by `fd_close_all`.
- ramfs keeps a file's first 16 pages in its node: files up to 64 KiB
  need no tree page.
- With M2/W2 the initfs is about 2 MiB; it lived twice (in the image and
  unpacked), so the `small-ram` case moved from 8 to 9 MiB, and to 10 MiB
  with G7 T6. Since 2026-12-24 the archive's pages are given back after
  unpacking ([memory.md](memory.md)).

## Jitter on Apple's hypervisor
HVF gives the guest a 24 MHz counter and the M3 has a 128 KiB L1 cache:
a walk over a small buffer took the same one or two ticks every time, and
nearly every batch failed the health tests (seeding only after the 2 s
late pass, so the PAuth keys were weak). Now the walk reads across the
kernel's text and read-only data (megabytes, past the caches) and its
length is sized once so a sample spans about 64 ticks: under HVF the
early stage seeds in a few batches (some still refused by the health
tests, as they should be). The boot line names the step count.

## Traps
- A 4 KiB buffer on a 16 KiB kernel stack: clang's `-Wframe-larger-than`
  caught `initfs_unpack`; every path now comes from `path_get`.
- The kernel has no compiler runtime: 128-bit *division* links
  `__udivti3`. `clock.c` and the estimator use 64-bit arithmetic that is
  exact for counters up to 18 GHz (tested against 128-bit maths).
- `random.h` is included from C++ drivers: it needs `extern "C"`.
- The adaptive-proportion test can never fire if its cut-off comes from
  the same batch's estimate; the health tests use the 1-bit cut-offs and
  the estimate only decides the credit.
- A struct with a 256-byte name (`c2o_dirent`) inside a recursive test
  helper made `static` breaks the recursion: keep such buffers on the heap.
- QEMU's `neoverse-v1` has RNDR; use `cortex-a76` to see virtio-rng alone.
