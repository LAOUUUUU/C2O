# 006: Loadable modules, signed support packs and C2O signatures

**Date:** 2026-12-01 · **Status:** accepted (K7 part 1; brief approved by Lao)

Research: [research/k7-modules-packs/RESEARCH.md](../../research/k7-modules-packs/RESEARCH.md).

## Decision

### Signatures (one scheme for packs and the download indexes)
- **Ed25519 (RFC 8032), plain, not Ed25519ph.** Every signature covers a
  small thing: a pack's header and manifest, or an index file. Large files
  are covered by their **SHA-512** in the signed manifest.
- **Strict verification:** `S < L`; A and R must be canonical encodings
  (`y < p`, no `x = 0` with the sign bit set) and not of small order; the
  **cofactored** equation `[8]([S]B - [k]A - R) = 0` (FIPS 186-5 and "Taming
  the many EdDSAs"). Our own signer always meets this, so it costs nothing.
- **Signature block, 80 bytes:** magic `C2OSIG\0\1` (8), key id (8), the
  signature (64). The key id is the first 8 bytes of
  `SHA-512("C2O-KEYID-1\0" || public key)`; it only picks which trusted key
  to try, the check always uses the full key from the keyring.
- **Domain separation:** the signed message is a domain string with its
  NUL, then the object: `"C2O-SIG-1 pack\0" || header || manifest`,
  `"C2O-SIG-1 index\0" || index bytes`. A signature for one kind of object
  never passes as another.
- An index's detached `.sig` file (`website-c2o/R2-LAYOUT.md`) is exactly
  one signature block.
- **Trust:** a keyring of public keys compiled in (array of
  `struct c2sig_key`): the release key (made offline by Lao, only the
  public half is ever committed) and, in development builds only, a dev
  key whose secret lives in a gitignored `keys/` file. Rotation: a new
  kernel ships the new key next to the old one; dropping a key from the
  keyring revokes it. Tests use throw-away keys.

### The `.c2pack` container, format 1 (little-endian)
| Part | Size | Contents |
|---|---|---|
| header | 64 | magic `C2OPACK\0`, format 1 (u16), header size 64 (u16), manifest size (u32), payload offset (u64), payload size (u64), total size (u64), flags 0 (u32), 20 reserved zero bytes |
| manifest | 72 + 48 d + 216 f | name (32, `[a-z0-9-]`, 1-31), version (16, `[A-Za-z0-9.+_~-]`, 1-15, not starting with `.`), serial (u64), arch (u16, 1 = arm64), file count, dependency count, reserved, module API version (u32, 0 = no module), reserved; then d dependencies (name 32, minimum serial u64, reserved u64); then f files (kind u16: 1 module, 2 library, 3 file; mode u16 ≤ 0777; reserved u32; offset u64; size u64; SHA-512 64; path 128) |
| gap | to 16 | zero |
| payload | | the files back to back, each at the 16-byte-aligned end of the one before, padding zero |
| signature | 80 | the block above, over header + manifest |

- Every size must add up exactly; trailing bytes, set reserved bytes, a
  non-zero gap or padding are refused. 1-1024 files, 0-8 dependencies, at
  most one module, and a module API version exactly when there is a module.
- Paths are relative: `[A-Za-z0-9._+-/]`, no leading or trailing `/`, no
  empty, `.` or `..` component. No two paths may collide when installed:
  equal apart from letter case, or one a directory of the other (`a` and
  `a/b`). Dependencies have valid names, no repeats, not the pack itself.
- **Order of checks:** the header (cheap, gives the sizes), then the
  signature over header + manifest, then the manifest's rules (the
  quadratic path checks only ever see signed input), then payload hashes
  on request. A file's data pointer is handed out only after its own
  hash and padding have passed (`c2pack_check_file`, or
  `c2pack_check_payload` for all).
- The pack and module buffers must be private and unchanging while they
  are checked and used (kernel memory, never a mapping someone else can
  write): checks and use read the same bytes.
- **Anti-rollback:** `serial` only goes up for a given name. Part 2 keeps
  the highest serial seen per name and refuses a lower one. Packs have no
  expiry (the kernel has no trusted clock); the Hub checks index expiry.

### Kernel modules
- A module is an **AArch64 ELF64 relocatable object** (`ET_REL`) built with
  the kernel's flags plus `-fno-common -fno-asynchronous-unwind-tables
  -fno-unwind-tables`.
- It defines one global `c2o_module` (`struct c2o_module`: magic `C2OM`,
  module API version, name, `init`, `exit`), 56 bytes, in `.data` or
  `.rodata`. `init` registers its binary format, personality or driver;
  `exit` undoes it. Both are required and must point into the module's
  own code (an `exit` may do nothing). Another API version is refused (`MODULE_API_VERSION`
  1; within a version the export table only grows).
- **Regions:** `SHF_ALLOC` sections go, in section order at their own
  alignment, into text (executable), rodata, or data (writable, `.bss`
  zeroed). W+X, TLS, constructor arrays, alignment over 4096 and over
  64 MiB in all are refused. The caller gives the loader a write address
  and a run address per region, so part 2 can write through the linear map
  and then map text R-X, rodata R, data RW (W^X).
- **Imports:** every undefined symbol must be in the kernel's export table
  (`struct ksym`), used or not; nothing else in the kernel is reachable.
  `COMMON` symbols are refused.
- **Relocations:** only `SHT_RELA`; the 28 AAELF64 (2026Q3) relocations
  that `-mcmodel=small`/`large` non-PIC code uses: NONE, ABS64/32/16,
  PREL64/32/16, MOVW_UABS_G0-G3 (and `_NC`), LD_PREL_LO19, ADR_PREL_LO21,
  ADR_PREL_PG_HI21(_NC), ADD_ABS_LO12_NC, LDST8/16/32/64/128_ABS_LO12_NC,
  TSTBR14, CONDBR19, JUMP26, CALL26, each with the spec's range check and
  the alignment its instruction needs. GOT, TLS, PAuth and dynamic
  relocations are refused. Relocations aimed at sections that aren't
  loaded (debug info) are skipped.
- **Veneers:** one 16-byte slot per import after the text
  (`ldr x16, #8; br x16; .quad target`). A CALL26/JUMP26 to an import that
  is out of the +/-128 MiB reach goes through it (a second far call to the
  same import with another addend would need its own slot and is refused) (the spec allows veneers
  for undefined targets; x16 is the AAPCS64 scratch register for this). An
  out-of-reach call inside the module is an error. ADRP reaches +/-4 GiB:
  part 2 puts the module window within that of the kernel.

### What waits for part 2 (needs K6's files)
Locks and `*_unregister` for the binfmt and personality registries (a new
lock rank in `spinlock.h`), an owner module on each entry, a process
holding a reference to its personality's module (unload refused while
busy), the export table, the module window and mapping, loading packs
from the VFS, syscalls, the `hub` command, the dev keyring in the build.
Tie the module to its pack: the descriptor's name and API version must
equal the pack's name and `module_api`; enforce `serial` and `deps`.

## Why
- Signing a small manifest of hashes, with a per-type domain label, is
  what TUF, APK v2 and minisign's trusted comments do; it keeps big
  packs streamable and makes cross-type replay impossible.
- One block format for packs and indexes means the Hub and the kernel
  check both with the same code and the same keys, and it settles the
  open "signature encoding" item in `R2-LAYOUT.md`.
- Fixed binary records instead of JSON keep the kernel parser small and
  easy to bound-check and fuzz.
- `ET_REL` objects need no new toolchain: the same clang the kernel uses
  makes them, and `ld.lld` serves as an independent test oracle.
- Strict signature checks and refusing everything unknown cost nothing for
  packs we sign ourselves and remove whole classes of edge cases.

## Limits
- A module runs with full kernel rights: the signature is the only guard.
  Keep modules small (registration glue), the bulk in user space.
- Modules import only kernel symbols; module-to-module exports (the x86-64
  translator pack serving the Windows pack) come later.
- `mkpack.py`'s Python Ed25519 is not constant-time; it is meant for your
  own machine, and `--openssl` signs with `openssl pkeyutl` instead.
- No BTI landing pads in veneers yet (PAuth/BTI are off kernel-wide).
