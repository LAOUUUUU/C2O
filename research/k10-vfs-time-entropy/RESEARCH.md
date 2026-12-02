# Research: K10, file-system basics, wall clock and entropy

**Date:** 2026-12-01 · **Status:** design note for K10 (session `k10`),
written under the coordinator's brief; builds straight after (rule
"build when the spec is complete").

## Question
What must the VFS, the clock and a kernel random number generator give so
that the Windows track (KP6, KP10), the Mac track (K-e, K-g, the Darwin
path overlay), the system services (P1-P3) and the native apps (`disk`,
`logs`, file times) can be built on them, and how do we build that on
K6's VFS without breaking what runs today?

## Context (what exists on dev d8387d4)
- K6's VFS: one sleeping lock, vnodes + mount table (8 mounts), paths made
  canonical *lexically* first (`path_resolve`), 63-byte names, 256-byte
  paths, 32 fds, ramfs with a flat page array per file (64 MiB cap), no
  links, owners, modes or times, no rename.
- Kernel stacks are **16 KiB** (`STACK_SIZE`): 4 KiB paths can't live on
  them.
- Time: the generic timer only (`clock_ms`). No RTC driver.
- Randomness: none. Hardening's PAuth keys are SHA-512 of RNDR, the DTB's
  `/chosen/rng-seed` + `kaslr-seed` and the counters, "weak" when only the
  counter is there (decision 008). K8 places images and `mmap`s
  deterministically (docs/modules/exec.md).
- The virtio-mmio core (G2) and C++ driver registry exist.

## Findings
Measured here (QEMU 11.1 on the M3, `-machine virt,dumpdtb`):
- `pl031@9010000`, `compatible = "arm,pl031", "arm,primecell"`, SPI 2.
  RTCDR (offset 0) counts seconds; QEMU starts it from the host's UTC time.
- `/chosen/rng-seed` is **32 bytes** and `/chosen/kaslr-seed` 8 bytes, both
  fresh from the host on every boot, unless `-machine dtb-randomness=off`.
  This is QEMU's default for TCG and HVF alike, so every boot we test has
  256 bits from the host before any C runs.
- HVF on the M3 shows no FEAT_RNG (hardening's finding); `-cpu max` under
  TCG has it; `cortex-a76` doesn't.
- `-device virtio-rng-device` adds a virtio-mmio device with id 4; it
  works with any accelerator (the device model is QEMU's, not the CPU's).

External notes (web lookups, Haiku): `EXTERNAL-fold.md` (NTFS/APFS name
rules, WTF-8, Unicode case data), `EXTERNAL-entropy.md` (fast-key-erasure,
ChaCha20 vectors, getentropy semantics, FEAT_RNG, virtio-rng, SP 800-90B
health tests, timing jitter).

## Recommendation

### 1. Limits
- `C2O_NAME_MAX` 255 bytes, `C2O_PATH_MAX` 4096 bytes with the NUL,
  `C2O_FD_MAX` 256. `struct c2o_dirent` grows to a 256-byte name (an ABI
  change; every in-tree program is rebuilt with it).
- Path buffers are **one page from the page allocator** (`path_get` /
  `path_put`), never kernel stack arrays. `pack.c` keeps its own short
  limit (pack paths are bounded by the pack format anyway).
- Windows names can be 255 UTF-16 units (up to 765 UTF-8 bytes); 255 bytes
  refuses some long non-ASCII names. Recorded as an open item for the
  Windows track, not changed here.

### 2. Paths stay lexical; symlinks are spliced
- Keep K6's rule: a path is made canonical lexically, `..` included (like
  Win32 path normalisation and Plan 9; unlike POSIX's physical `..`). The
  working directory stays a canonical string.
- The walk goes component by component. A symlink met before the last
  component (or as the last, when the call follows it) is replaced by its
  target: an absolute target restarts at `/`, a relative one is joined to
  the link's directory, the rest of the path is appended, and the result is
  made canonical again. At most 40 links per lookup (`C2O_ELOOP`). Targets
  are up to 4095 bytes, anything but NUL; dangling links are allowed.
- Consequence (documented): `a/link/..` is `a`, not the target's parent;
  a process's working directory follows renames of its path string, not
  the directory (a rename above it makes later relative lookups fail
  with `ENOENT`, as a removed one already does).

### 3. The walker
- Mounts are checked at every step (by the canonical prefix walked so
  far), so a symlink into a mount works.
- **Overlay (read-only union) per personality.** A personality (by its
  `struct personality` pointer) may have up to 8 entries `prefix → target`
  (16 in all). While walking for a process of that personality, at a
  component whose canonical prefix equals an entry's prefix, the walker
  also opens the target and from then on looks every name up in both:
  the overlay's entry wins, two directories merge. `readdir` on a merged
  directory lists the overlay first, then the real entries it doesn't hide.
  Anything that would change an entry that comes from the overlay fails
  with `EROFS` (create over it, write, truncate, setattr, unlink, rename);
  creating a name the overlay doesn't have goes to the real tree. Paths and
  `getcwd` stay in the process's own (Darwin-side) namespace. Entries are
  added through the service table (`vfs_overlay_add`) and dropped when the
  personality is unregistered. Native processes and kernel threads have no
  overlay.

### 4. Case-insensitive, case-preserving mounts
- A mount flag (`VFS_MOUNT_FOLD`); `statfs` reports it. Names keep their
  bytes; lookups compare **folded** names; a create whose folded name
  exists is `EEXIST`; rename may change only the case of a name.
- **The fold rule (fixed once, tested):** decode the name as **WTF-8**
  (UTF-8 plus lone surrogates U+D800-DFFF as 3-byte sequences; a surrogate
  pair must use the 4-byte form; no overlongs, nothing above U+10FFFF);
  map every code point below U+10000 through one frozen table: the
  Unicode **simple uppercase** mapping, kept only where it stays in the
  BMP (per UTF-16 unit, NTFS's model: surrogates map to themselves, so
  code points above the BMP never fold); encode back as WTF-8 and compare
  bytes. No normalisation: NFC and NFD spellings are different names (as
  on NTFS; APFS would call them equal; the Mac track may add a
  normalising personality rule later).
- On a folding mount a name that isn't valid WTF-8 is refused with a new
  error `C2O_EILSEQ`. Case-sensitive mounts keep taking any bytes but `/`
  and NUL.
- The table is generated once by `tools/fold_table.py` from the Mac's ICU
  (`u_toupper`, the simple mapping) and committed with its Unicode version;
  the host test re-checks it against ICU, allowing only differences for
  characters ICU says are newer than the frozen version.

### 5. Owners, modes, times, attributes
- Every node has `mode` (the 12 permission bits), `uid`, `gid`, `flags`
  (C2O attributes: hidden, system, archive, read-only-for-Windows...) and
  four times in nanoseconds since 1970 UTC: access, modify, change, birth.
  New nodes get uid/gid 0 (no users until U1), mode from `open`'s new
  fourth argument (0 = 0644, or 0755 for directories).
- **No permission checks yet**: they come with credentials (sysplan U1,
  P6). The fields are stored and reported so `ls -l`, Windows attributes
  and installers work now and a disk file system can keep them.
- Times: birth at create; modify + change when data or a directory's
  entries change; change on metadata; access only when older than the
  modify time or a day old (cheap, enough for "recently opened").
- New calls: `statx`/`fstatx` (a new struct; `stat` keeps its old one, so
  personality modules built against it keep working), `setattr`/`fsetattr`
  (a mask: mode, uid, gid, flags, any time), `ftruncate`.

### 6. Rename, symlinks, big files, free space
- `rename(old, new, flags)`: same file system only (`C2O_EXDEV`); replaces
  a file with a file or an empty directory with a directory (POSIX rules),
  `C2O_RENAME_NOREPLACE` for "fail if it exists"; a directory can't move
  into itself (`EINVAL`); mount points are `EBUSY`; on a folding mount a
  case-only rename changes the stored name.
- `symlink(target, path)`, `readlink(path, buf, len)`; `open` gets
  `C2O_O_NOFOLLOW` (`ELOOP` on a link) and `statx`/`setattr` a NOFOLLOW
  flag (they act on the link itself).
- ramfs file data moves from a flat array to a **3-level radix tree** of
  page pointers: files up to 512 GiB logically, holes cost nothing, data
  still limited to half of RAM in all.
- `statfs(path, out)`: total, free and available bytes, block size, files,
  longest name, flags (folding, read-only), a file-system kind. Windows'
  installer free-space checks and `disk` use it.

### 7. Wall clock and nanoseconds
- A PL031 driver reads RTCDR once at boot; `clock_ns(REALTIME)` = those
  seconds + the counter's time since (128-bit scaling), `clock_ns(MONOTONIC)`
  = the counter since boot. No RTC: `REALTIME` gives `C2O_ENOENT` (callers
  know the time is unknown, rather than 1970).
- Setting the time waits for privileges (P2's `TIME`, with U1); EL0 reads
  of the counter (KP9) need `CNTKCTL_EL1.EL0VCTEN` in `start.S`: a Request
  to the arch owner, not done here.

### 8. The kernel CSPRNG
- **Generator:** ChaCha20 (RFC 8439) in fast-key-erasure mode: a 32-byte
  key makes keystream blocks; the first 32 bytes become the next key,
  the rest is output, and used keystream is wiped. Backtracking
  resistance comes from the key being replaced before output leaves.
- **Pool:** a SHA-512 accumulator of input events. A reseed hashes the
  pool with the current key into the new key. Reseeds happen when credited
  entropy arrives (first seeding, virtio-rng refills) and at least every
  5 minutes when RNDR is present.
- **Sources and trust:**
  | Source | When | Credited | Trust |
  |---|---|---|---|
  | `/chosen/rng-seed` (+ `kaslr-seed`) | before any C, at the PAuth key step | full (256 bits for 32 bytes) | whoever built the DTB: the hypervisor/firmware. QEMU fills it from the host's random source |
  | RNDR (FEAT_RNG) | early, and at each reseed | full | the CPU's TRNG (under TCG: the host) |
  | virtio-rng (device 4) | after the virtio probe | full | the host |
  | timer jitter | only when nothing above gave 256 bits | conservatively, by a health-tested estimate | our own measurement; last resort |
  | counters, MIDR/MPIDR, interrupt times | always | none | mixing only |
- **Seeded** = 256 bits credited. `getentropy(buf, len)` (len ≤ 256)
  blocks until seeded, interruptibly; `C2O_GRND_NONBLOCK` gives
  `C2O_EAGAIN` instead. Kernel users call `random_bytes` (never blocks;
  K10 seeds before the first process can run, so it is always seeded for
  them).
- **Jitter:** time a small, data-dependent memory walk with the counter,
  many times; keep the deltas' low bits; repetition-count and
  adaptive-proportion tests (SP 800-90B 4.4) on the deltas; credit at most
  1 bit per 8 samples of the estimated min-entropy, up to a time budget.
  Boot says which sources were used.
- **Lock:** one spinlock, rank 65 (inside the virtio queue lock 45, which
  hands it virtio-rng's bytes; nothing nests inside but the console).

### 9. Replacing the weak boot keys
- `pauth_make_keys` asks the CSPRNG's early stage (`random_early`) for the
  keys: SHA-512 of the DTB seeds, RNDR, counters and, **if neither seed
  nor RNDR gave 256 bits, timer jitter gathered right there**, so a
  counter-only key no longer exists. The early pool then seeds the full
  generator in `kmain`.
- Exec placement: relocatable images (static PIE, interpreters, DLLs moved
  by the kernel) get a random 64 KiB-aligned slide inside the free range,
  and `mmap` without an address starts its search at a random base per
  process (16 bits of 64 KiB steps), from the CSPRNG.
- Per-process EL0 keys (arm64e) stay for the Mac track's PAuth work.

### 10. What the persistent-disk lane should know
An on-disk file system plugs in through the same vnode ops: `lookup`
(folding done by the file system, so a folding disk volume stores its
folded keys), `create(type, mode)`, `symlink`, `readlink`, `rename`,
`setattr`, `statx`, `statfs`, `truncate`; times are ns since 1970 UTC
(`clock_realtime_ns`), owner/mode/flags are 32-bit fields. A volume should
record the fold table's version.

## Risks & unknowns
- Lexical `..` differs from POSIX through symlinks; a program that depends
  on physical `..` behaves differently (rare; shells are logical anyway).
- A frozen fold table can't follow new Unicode case pairs; that is the
  point (a name's meaning must never change on disk), but it is a choice.
- Jitter credit on a VM is an estimate; the DTB seed covers every
  configuration we test, so jitter only matters with
  `dtb-randomness=off` and no RNDR/virtio-rng.
- 255-byte names vs Windows' 255 UTF-16 units (above).

## Open items handed on (not K10)
- KP9: EL0 counter reads (arch, Request).
- KP10's console extras (raw tty mode, Ctrl-C notification) and P14 ptys.
- Setting the clock (needs privileges), a seed file in `/data` (needs the
  disk), permission checks (U1), folder-change notifications (apps).
