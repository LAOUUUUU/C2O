# Research: K7 loadable modules and signed `.c2pack` packs
**Date:** 2026-12-01
**Status:** Complete, waiting for Lao's approval
**Researcher:** Claude Code (session `k7`)

## Question
How should C2O load kernel modules and check signed support packs, so that
Windows/Mac/Linux support, translators, drivers and formats install from
getc2o.com as `.c2pack` files while the base OS stays small and nothing
unsigned ever runs in the kernel?

## Context
K7 in [../kernel-foundation/RESEARCH.md](../kernel-foundation/RESEARCH.md)
(section 7). K7 is split: **part 1** (this session) is everything that needs
no VFS: Ed25519 verify, the pack format and its checker, the ELF relocatable
loader, `tools/mkpack.py`, host tests. **Part 2** (after K6, A's VFS and
shell, lands on `dev`) loads packs from files, adds the syscalls, the `hub`
command, registry locks and unloading, boot cases and HVF runs.

Choices here are a promise to every future pack (the module interface and
the signature format), so they are expensive to change later.

## Findings

### Internal
- K5 gave the hooks packs plug into: `struct binfmt` (probe/load →
  `exec_image`) and `struct personality` (name, SVC gate, number register,
  dispatch) registries, 8 slots each, **no lock and no unregister**
  (decision 004 says K7 adds them).
- `elf.c` is the pattern to follow: explicit little-endian loads at checked
  offsets, a pure parser, host tests plus a 300,000-input fuzz under ASan.
- Kernel runs at `0xffff000040200000` (linear map, W^X). Module code needs
  its own executable mapping; the linear map is never writable+executable.
- `website-c2o/R2-LAYOUT.md`: indexes `index/*.json` get a detached Ed25519
  `.sig` made offline; "exact signature encoding not decided yet (K7
  defines pack signing)"; anti-rollback of the index is "not in schema 1
  yet, decide before the first release". So the pack scheme should define
  one signature block both can use.
- Files K7 may not touch until K6 lands: `Makefile`, every existing
  `kernel/include/*.h` (so no new lock rank in `spinlock.h`, no
  `*_unregister` prototypes in `binfmt.h`/`personality.h`), `process.c`,
  `syscall.c`. Registry locks need all of those, so they move to part 2
  (a Request to A goes on the board).
- Box: clang/lld 21.1.8, OpenSSL 3.5.5, Python 3.14 (box has the
  `cryptography` package, but we won't depend on it).

### External
Full notes: [EXTERNAL-ed25519.md](EXTERNAL-ed25519.md),
[EXTERNAL-aarch64-reloc.md](EXTERNAL-aarch64-reloc.md),
[EXTERNAL-signing.md](EXTERNAL-signing.md) (all read 2026-12-01).
- **Ed25519 verify:** RFC 8032 (2017) and FIPS 186-5 (2023) both require
  rejecting `S >= L`, non-canonical A and R (`y >= p`, or x = 0 with the sign
  bit set). Both allow the cofactored equation `[8][S]B = [8]R + [8][k]A`
  and call the cofactorless one "sufficient, but not required". The
  "Taming the many EdDSAs" paper (2020) recommends cofactored plus
  rejecting small-order keys for strong binding; its 12 edge-case vectors
  (`ed25519-speccheck`) tell verifier policies apart. No verified RFC 8032
  erratum changes decoding or the 5 vectors in section 7.1. RFC 8032
  section 8.5 advises plain Ed25519 over Ed25519ph/ctx for new protocols.
- **AArch64 relocations:** AAELF64 2026Q3 (3 Nov 2026) is current; it made
  PREL32/PREL16 ranges signed. `-mcmodel=small -fno-pic` code uses CALL26,
  JUMP26, ADRP (`ADR_PREL_PG_HI21`) with ADD/LDST `_LO12_NC`, ABS64 for
  pointers in data, and sometimes CONDBR19/TSTBR14/LD_PREL_LO19/
  ADR_PREL_LO21 and PREL32 (`.eh_frame`). Calls reach +/-128 MiB, ADRP
  +/-4 GiB. The spec allows veneers for calls to undefined symbols.
- **Signing designs:** minisign (key id + Ed25519, prehash default since
  0.10 for memory use), signify, TUF 1.0.37 (offline root, version numbers
  that never go down, expiry, root rotation signed by the old root), AVB
  (stored rollback index raised only after success), APK v2/v3 (signed
  digests of chunks, a rotation proof chain), Linux module signing at the
  idea level (signature appended, built-in keyring, refuse anything
  unparseable). Common pattern: sign a small manifest of per-file hashes,
  label every signed message with its type, check the key id first but
  compare the full key.

## Part 2 design (2026-12-01, after K6 landed on dev)
Follows the approved plan; the choices the plan left open:
- **Module window:** `MODULE_VBASE = 0xffff600000000000`, 256 MiB, page
  granular, not part of the linear map (which can reach any RAM address up
  to 112 TiB, so "near the kernel" isn't safe on every board). Modules are
  therefore more than 4 GiB from the kernel: **exports are functions
  only**, reached through veneers; a module that needs kernel state gets it
  from an accessor function. Pages are mapped RW, linked in place, then
  text is remapped R-X and rodata R (data stays RW), D-cache cleaned to the
  PoU and the I-cache invalidated on every CPU.
- **Registries:** one spinlock (new rank 25, between the process table and
  the VM lock). Each entry records its owner module (set while that
  module's `init` runs) and a use count: `personality_get`/`_put` around a
  process's life, `binfmt_find`/`_put` around a load. A module unloads
  only when none of its entries is in use (`EBUSY` otherwise); leftovers
  its `exit` forgot are dropped.
- **Packs:** `install(path)` reads the file (v1: up to `kmalloc_max()`,
  4 MiB; streaming later), checks it with the built-in keyring, refuses a
  serial not above the highest seen for that name, needs its dependencies
  installed, writes its files under `/packs/<name>/` (the Mac plan's
  layout), then loads its module (whose descriptor name and API version
  must equal the pack's). `remove(name)` unloads the module (`EBUSY` while
  used, or while another installed pack depends on it) and deletes the
  tree. The highest-serial table lives in RAM until C2O has a disk.
- **Syscalls** (registry: next free 20): 20 `pack_install(path, len)`,
  21 `pack_remove(name, len)`, 22 `pack_list(buf, max)`; new errors
  `C2O_EBADPACK`, `C2O_ESIG`, `C2O_ESTALE`. No permission check yet (no
  users exist); added with users.
- **Keyring:** release keys compiled in (none yet: Lao makes one offline),
  plus a build key: `keys/dev.key` if present, else `build/keys/dev.key`
  made once per build folder. The build signs its test packs with it.
  Never committed.
- **`hub`:** `/bin/hub list | install FILE | remove NAME`; downloads from
  getc2o.com come with networking.
- **Not in K7** (from the Mac and Windows plans): path overlay,
  case-insensitive mounts, personality start-up blocks and exec hooks,
  post-map fixups. The module API is versioned (`MODULE_API_VERSION`) so
  v2 can add personality hooks without breaking v1 modules.

## Sources
| Source | URL | Key takeaway |
|---|---|---|
| RFC 8032 (2017) | https://www.rfc-editor.org/rfc/rfc8032.txt | Ed25519, decoding 5.1.3, verify 5.1.7, vectors 7.1 |
| RFC 8032 errata | https://errata.rfc-editor.org/rfc8032 | nothing changes decoding or vectors |
| FIPS 186-5 (2023) | https://nvlpubs.nist.gov/nistpubs/FIPS/NIST.FIPS.186-5.pdf | 7.3 decoding, 7.7 cofactored verify |
| Taming the many EdDSAs (2020) | https://eprint.iacr.org/2020/1244 | cofactored, reject small-order A |
| ed25519-speccheck | https://github.com/novifinancial/ed25519-speccheck | 12 edge-case vectors |
| C2SP CCTV | https://pkg.go.dev/c2sp.org/CCTV/ed25519 | non-canonical rules, common practice |
| AAELF64 2026Q3 | https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst | relocation formulas and ranges |
| abi-aa releases | https://github.com/ARM-software/abi-aa/releases | 2026Q3 changes (signed PREL) |
| gABI ch. 3 | https://gabi.xinuos.com/elf/03-sheader.html | sections, RELA, SHN_* |
| LLVM jump-table tests | https://llvm.googlesource.com/llvm/+/refs/heads/master/test/CodeGen/AArch64/jump-table.ll | what clang emits |
| minisign | https://jedisct1.github.io/minisign/ | key id + signature layout |
| TUF 1.0.37 | https://theupdateframework.github.io/specification/latest/ | versions, expiry, root rotation |
| AVB | https://android.googlesource.com/platform/external/avb/+/refs/heads/main/README.md | rollback index |
| APK v3 | https://source.android.com/docs/security/features/apksigning/v3 | key rotation proof |
| Linux module signing (idea only) | https://docs.kernel.org/admin-guide/module-signing.html | built-in keyring, appended signature |

## Recommendation

### 1. Signatures: one scheme for packs and indexes
- **Pure Ed25519 (RFC 8032)**, not Ed25519ph. The kernel only ever signs a
  small thing: a pack's header + manifest (a few KiB), which lists a
  **SHA-512** hash of every payload file. Payloads are checked by hash as
  they are read, so a 200 MB pack never has to sit in memory twice.
- **Domain separation:** the signed bytes are a context string, then the
  object: `"C2O-SIG-1 pack\0" || header || manifest` and
  `"C2O-SIG-1 index\0" || index.json`. A pack signature can never pass as an
  index signature or the other way round.
- **One 80-byte signature block** for both: magic `C2OSIG\0\1` (8), key id
  (8 = first 8 bytes of SHA-512(`"C2O-KEYID-1\0"` || public key)), signature
  (64). The key id only picks the key; the verifier uses the full key from
  its own keyring. The index's `.sig` file is exactly that block; a pack
  carries it at the end.
- **Verification is strict** (FIPS 186-5 + Taming): S < L; A and R must be
  canonical (y < p, no x = 0 with the sign bit); A and R must not be
  small-order; the **cofactored** equation `[8]([S]B - [k]A - R) = 0`.
  Our own signer always produces signatures that pass, so strictness
  costs nothing. Tests: RFC 8032 7.1 plus the 12 speccheck cases with the
  expected answer for this policy.
- **Trust:** a keyring compiled into the kernel (and the Hub): the
  **release key** (offline, Lao's; only its public half is ever committed)
  and, in dev builds only, a **dev key** whose private half lives in a
  gitignored `keys/` file. Rotation = the next kernel ships the new public
  key next to the old one; a key is dropped (revoked) by a kernel update.
  Tests use throw-away keys made per run.

### 2. The `.c2pack` container (little-endian, version 1)
```
header   64 B   magic "C2OPACK\0", format 1, sizes of manifest and payload
manifest        fixed-size records, no JSON in the kernel:
                name (32), version string (16), serial (u64), arch,
                module API version it needs, up to 8 dependencies (name +
                minimum serial), then N file entries:
                kind (module | library | file), path (128), offset, size,
                SHA-512, mode
payload         the files, each 16-byte aligned
signature 80 B  the block above, over header + manifest
```
- Every offset and size is bounds-checked; entries may not overlap, paths
  may not contain `..`, a leading `/`, `//` or control bytes (same rules as
  R2 keys); at most one module per pack.
- **Anti-rollback:** `serial` only goes up for a given pack name. Part 2
  stores the highest serial seen per name and refuses a lower one (a valid
  but old, vulnerable pack can't be re-installed). The same idea fixes R2
  rule 4: the index should get a `serial` (and an `expires` date, checked
  by the Hub, TUF-style) in schema 2, for the site session to add. Packs
  get no expiry: the kernel has no trusted clock.

### 3. Kernel modules: ELF64 relocatable objects (`ET_REL`)
- Built with `clang --target=aarch64-none-elf -ffreestanding -fno-pic
  -mcmodel=small -mgeneral-regs-only -fno-common
  -fno-asynchronous-unwind-tables -ffixed-x18` (the kernel's own flags), so
  the loader sees only the small relocation set below.
- A module defines one symbol, `c2o_module`: magic, **module API version**,
  name, `init()` and `exit()`. `init` registers its binfmt/personality/
  driver; `exit` unregisters. A module whose API version the kernel doesn't
  speak is refused.
- Loader (pure, like `elf.c`): checks headers; groups `SHF_ALLOC` sections
  into three regions: text (R-X), rodata (R), data+bss (RW); refuses a
  section that is both W and X, `SHN_COMMON`, `SHT_REL`, unknown
  relocations; resolves undefined symbols **only** against a kernel export
  table (a short, explicit list in `kernel/module/exports.c`, the module
  API; nothing else in the kernel is reachable); applies relocations with
  every range check the AArch64 ELF spec asks for; relocations aimed at
  debug sections are skipped.
- `CALL26/JUMP26` reach only +/-128 MiB, so a call to a kernel function out
  of range goes through a 16-byte **veneer** in the module's text
  (`ldr x16, 8; br x16; .quad target`, x16 is the AAPCS64 scratch register
  for exactly this). `ADRP` reaches +/-4 GiB: part 2 puts the module window
  within that of the kernel; anything out of range is refused, never
  truncated.
- The caller hands the loader memory to write and the run address of each
  region separately, so part 2 can write through the linear map and map
  the pages R-X / R / RW (W^X kept), then sync the I-cache.

### 4. Registry locks and unloading (part 2, needs A's files)
- Each registry gets a lock (new rank) plus `*_unregister`; entries carry
  their owner module; a process holds a reference to its personality's
  module, so `unload` fails with "busy" while a process uses it (the K7
  check in the kernel brief).

## Test plan sketch
- [ ] SHA-512: FIPS 180-4 examples, then every length 0-300 and some MB
      against Python's `hashlib` (independent oracle) on the box.
- [ ] Ed25519: RFC 8032 section 7.1 vectors pass; flipping any bit of
      signature, key or message fails; S >= L, non-canonical R/A,
      small-order A refused; 1,000 random signatures from OpenSSL verify
      and 1,000 corrupted ones don't.
- [ ] `.c2pack`: a good pack from `mkpack.py` verifies; unsigned, wrong key,
      tampered header/manifest/payload byte, truncated at every length,
      overlapping or out-of-file entries, bad paths, wrong format version
      all refused; 300,000-input fuzz under ASan/UBSan.
- [ ] Module loader: each relocation type on hand-made objects (including
      every overflow edge); **real clang-built modules linked by our loader
      byte-for-byte equal to the same object linked by `ld.lld`** at the
      same addresses (an independent oracle); veneers for far calls;
      unresolved/non-exported symbol, COMMON, W+X refused; fuzz under ASan.
- [ ] `mkpack.py`: keygen, build, sign, verify round-trip; refuses a key
      file readable by others.

## Risks & unknowns
- A module runs with full kernel rights: the signature is the only guard.
  Keep modules small (registration glue), the bulk in user space.
- The module API version is a promise: old packs must keep loading, so the
  export table only grows within one API version.
- Pure-Python signing in `mkpack.py` is not constant-time. Fine for an
  offline machine; for the release key, signing can be done with
  `openssl pkeyutl` instead (the tool supports both).
- Where the highest-serial table lives (needs a disk) and how the Hub gets
  the keyring (shared C code compiled for user space) are part 2.
- Module-to-module symbols (the x86-64 translator pack exporting to the
  Windows pack) are left for later; part 1 modules import kernel symbols only.

## Next steps
- [ ] Lao approves or changes this brief.
- [ ] Part 1 with `/tdd-cycle`: SHA-512, Ed25519 verify, `.c2pack`,
      module loader, `mkpack.py`; host tests via a new `mk/k7.mk`.
- [ ] Request to A: the one `include mk/k7.mk` line, and the registry
      lock/unregister changes (or wait for K6 on `dev`).
- [ ] Decision 006, `docs/modules/modules-packs.md`, folder READMEs.
