# 024: K10, file-system basics, wall clock, kernel random numbers

**Date:** 2026-12-01 · **Status:** accepted (K10; number and the call block
48-63 assigned by the coordinator). Design note:
[research/k10-vfs-time-entropy/RESEARCH.md](../../research/k10-vfs-time-entropy/RESEARCH.md).

## Decision

### Limits
- Names up to 255 bytes (`C2O_NAME_MAX`), paths up to 4,095 bytes plus the
  NUL (`C2O_PATH_MAX` 4096), 256 descriptors per process (`C2O_FD_MAX`).
  `struct c2o_dirent` carries a 256-byte name (an ABI change; everything in
  the tree is rebuilt with it).
- Kernel stacks are 16 KiB, so a path never lives there: `path_get` /
  `path_put` hand out one page per path. Pack code keeps its own 256-byte
  buffers (pack paths are bounded by the pack format).

- The working directory is a shared, counted heap string (no 4 KiB array
  per process slot); fd tables grow from 32 inline slots to 256 on demand.

### Paths stay lexical; links are spliced in
- K6's rule stays: a path is made canonical lexically first, `..`
  included (as Win32 path normalisation and Plan 9 do; unlike POSIX's
  physical `..`). The working directory stays a canonical string.
- The walk then goes component by component from `/`. A symbolic link met
  before the last component, or as the last when the call follows it, is
  replaced by its target: an absolute target from `/`, a relative one from
  the link's directory, the rest of the path appended, the result made
  canonical, the walk started again. At most 40 links (`C2O_ELOOP`).
- Mounts are entered at any step (the canonical prefix walked so far), so
  links into mounts work. 16 mounts.

### Case-insensitive, case-preserving file systems
- A property of the file-system instance (`ramfs_new_flags(RAMFS_FOLD)`,
  `vfs_mount_ram`), reported by `statfs` (`C2O_FS_FOLD`). The file system
  folds: names keep their bytes, lookups compare folded keys.
- **The fold rule, fixed once:** a name must be WTF-8 (UTF-8 plus lone
  surrogates as 3-byte sequences; a pair must be the 4-byte form);
  otherwise `C2O_EILSEQ`. Every code point below U+10000 maps through one
  table: the **Unicode 17.0 simple uppercase mapping** where it stays in
  the BMP (1,198 pairs); everything else maps to itself. No normalisation.
  The table is generated from ICU by `tools/fold_table.py`, which refuses
  any other Unicode version, and checked against ICU by `test_fold`.

### Overlays: a read-only union per personality
- `vfs_overlay_add(key, prefix, target)`: for processes whose personality
  is `key`, names under `prefix` are looked up in `target` first; the
  overlay's entry wins, two directories merge (listing the overlay's
  entries first). Anything that would change an entry from the overlay is
  `C2O_EROFS`; new names go to the real tree (or `EROFS` where the
  directory exists only in the overlay). Paths and `getcwd` stay in the
  process's own namespace. 8 per key, 16 in all; a target may not lie
  under a prefix. Entries go with their personality (`personality_unregister`)
  or with the module that added them (the module loader). Pack modules add
  them through the service table.

### Metadata
- Every node has a mode (12 permission bits), owner and group, C2O
  attribute flags (read-only, hidden, system, archive) and four times in
  nanoseconds since 1970 UTC: access, modify, change, birth. **Nothing
  checks owners or modes yet**: that comes with credentials (sysplan U1,
  P6). Access time is updated only when it is older than the modify time
  or a day old.
- New calls 48-58 (block 48-63 assigned; 59-63 kept for K10): `statx`, `fstatx`, `setattr`,
  `fsetattr`, `rename`, `symlink`, `readlink`, `statfs`, `ftruncate`,
  `clock_ns`, `getentropy`. `open` takes a mode in x3 (read only with
  CREATE) and `C2O_O_NOFOLLOW`. `stat`'s old struct stays, so modules built
  against it keep working.
- `rename` follows POSIX's replace rules, `C2O_RENAME_NOREPLACE`, same file
  system only (`C2O_EXDEV`), never under itself, a case-only rename on a
  folding file system changes the stored spelling.
- ramfs keeps file data in a three-level radix tree of page-sized nodes:
  files up to 512 GiB, holes free, all data and tree nodes still within
  half of RAM.

### Time
- A PL031 driver reads the seconds once at boot; the wall clock is those
  seconds plus the counter's time since. `clock_ns(REALTIME)` is
  `C2O_ENOENT` on a machine without one. `MONOTONIC` is the counter since
  boot. Setting the time waits for privileges; EL0 counter reads (KP9) are
  an arch Request.

### The random number generator
- A SHA-512 pool collects input; ChaCha20 (RFC 8439) in fast-key-erasure
  mode makes output; a reseed hashes the pool and the key into a new key,
  only once 256 new bits are credited.
- Sources and trust: the device tree's `/chosen/rng-seed` (credited: it
  comes from whoever built the tree, QEMU's host random source on every
  setup we test), RNDR (credited: the CPU; under TCG the host; HVF on the
  M3 has none), virtio-rng (credited: the host), timer jitter (a last
  resort: an SP 800-90B most-common-value estimate with a 99% bound, an
  eighth of it credited, repetition-count and adaptive-proportion tests at
  the 1-bit cut-offs), counters and CPU ids (mixed, never credited).
- The early stage runs where the PAuth keys are made, before `kmain`:
  seeds, RNDR, and jitter when those gave under 256 bits
  (`c2o.jitter=off` skips it). The generator's first key and the PAuth
  keys come from one digest under separate domain strings. A counter-only
  key can no longer happen without the boot saying so.
- `getentropy(buf, len ≤ 256, flags)` blocks until seeded (a signal ends
  the wait with `C2O_EINTR`; `C2O_GRND_NONBLOCK` gives `C2O_EAGAIN`).
  Kernel users call `random_bytes`, which never blocks.
- Placement: every address space gets a random top (2^16 steps of 64 KiB
  below the image area's top) under which unhinted `mmap`, moved images and
  exec-time maps are placed first.

## Why
- Both compatibility tracks need long names, deep paths, many descriptors,
  links, times and a case-insensitive volume (KP6, K-e, K-g); the desktop
  and system services need a clock and secure random numbers (P1-P3).
- Lexical `..` keeps the working directory a string and every lookup a
  single walk; with links spliced in, the walk is still easy to model and
  fuzz. Physical `..` would need parent pointers and a vnode as the working
  directory.
- NTFS's model (per UTF-16 unit, upper case, no normalisation) is the one
  Windows programs and installers expect; freezing the table means a
  name's meaning on a volume never changes.
- An overlay per personality lets Mac programs open Apple paths without
  dyld or libSystem rewriting them, and without letting them change the
  signed pack.
- Fast-key-erasure ChaCha20 is small, has public test vectors, and gives
  backtracking resistance without a separate state update; SHA-512 was
  already in the kernel.

## Review decisions (Sonnet review, 2026-12-01)
- **Jitter alone may seed the generator.** On a machine with no DTB seed,
  no RNDR and no virtio-rng the alternative is a `getentropy` that never
  returns. The estimate assumes the timing is not reproducible; under a
  deterministic emulator (icount, record/replay) it is, and the keys
  repeat. The boot line says "timer jitter only: weak if this machine's
  timing is deterministic" in that case.
- **An overlay is read-only only through its prefix.** Its target (a
  pack's files under `/packs/`) can still be changed by its real path,
  like any file, until users and permissions exist (sysplan U1); then the
  pack tree belongs to the system.
- **ramfs counts its heap use** (nodes, names, folded keys, link targets,
  at their real allocation sizes) in the same half-of-RAM quota as file
  data, so empty files and long links can't fill the kernel heap.
- One lookup holds `vfs_lock` for its whole walk (at most 40 link
  restarts of up to 2,048 components, directories searched linearly):
  K6's one-lock design, bounded but not cheap; finer locking or hashed
  directories when something shows contention.

## Consequences
- `a/link/..` is `a`, not the target's parent; a process's working
  directory follows renames of its path, not of the directory.
- NFC and NFD spellings are different names (as on NTFS, unlike APFS).
- Windows names of 255 UTF-16 units can exceed 255 UTF-8 bytes; such names
  are refused for now (open item for the Windows track).
- The wall clock is as good as the RTC (whole seconds at boot).
- Per-process EL0 PAuth keys and stack-top randomisation are left for later.
- Placement has 16 bits of 64 KiB steps; images aligned to 2 MiB or more
  get about 11, and `mmap`s are packed below the random top (their
  relative layout is predictable).
- A trailing `/` means "a directory" (POSIX): `open("f/")` on a file is
  `ENOTDIR`, creating `"new/"` as a file is `EISDIR`, a link there is
  followed.
