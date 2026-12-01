# Modules, support packs and signatures (K7)

See [decision 006](../decisions/006-modules-and-packs.md) for the formats
and the why, and the [research brief](../../research/k7-modules-packs/RESEARCH.md).
**Part 1** (this page) is the pure code: signature checks, the pack
checker, the module loader, the tool that makes packs, and their tests. It
is built and tested on the host but not yet linked into the kernel image.
**Part 2** (after K6) loads packs from files, maps modules, adds the
registry locks, syscalls and the `hub` command.

## Files
| File | What |
|---|---|
| `kernel/lib/crypto/sha512.c`, `kernel/include/sha512.h` | SHA-512 (FIPS 180-4), streaming. |
| `kernel/lib/crypto/ed25519.c`, `kernel/include/ed25519.h` | Ed25519 verify only (RFC 8032) with the strict policy; a message may come in pieces. |
| `kernel/module/c2sig.c`, `kernel/include/c2sig.h` | The 80-byte signature block, key ids, domain strings, the keyring check. |
| `kernel/module/c2pack.c`, `kernel/include/c2pack.h` | `.c2pack` format 1: `c2pack_open` (structure, then signature), `c2pack_file`, `c2pack_dep`, `c2pack_check_file`, `c2pack_check_payload`. |
| `kernel/module/modload.c`, `kernel/include/module.h` | The `ET_REL` loader: `mod_layout`, `mod_link`, `mod_section_place`; `struct c2o_module`, `struct ksym`. |
| `tools/mkpack.py` | Make keys and packs, show and check a pack, sign an index. |
| `mk/k7.mk` | Host tests, the ld.lld oracle and the aarch64 compile check. |
| `tests/host/test_{sha512,ed25519,c2pack,module}.c`, `tests/host/k7/` | Tests, vector generator, oracle, sample module. |

## How a pack is checked
1. `c2pack_open(p, buf, len, keys, nkeys)`: the header (magic, format,
   sizes adding up exactly to `len`, reserved bytes zero, the gap after
   the manifest zero), then the signature block at the end over
   `"C2O-SIG-1 pack\0" || header || manifest`, then the manifest (name,
   version, arch, counts, kinds, modes, dependencies, paths and their
   collisions, files back to back). On any refusal `*p` is wiped, so
   nothing half-checked can be used.
2. `c2pack_check_file(p, i)` (or `c2pack_check_payload(p)` for all):
   the file's SHA-512 and its padding. Only then does `c2pack_file` give
   its `data` pointer (0 before, and again after a failed check).
   The buffer must stay private and unchanged meanwhile.
3. Part 2: compare `p->serial` with the highest seen for `p->name`.

## How a module is loaded
1. `mod_layout(obj, len, &lay)`: checks the object and returns each
   region's size and alignment (text includes one veneer slot per import).
2. The caller gets memory for each region: a write address and a run
   address (aligned to `lay.align[r]`).
3. `mod_link(obj, len, &lay, &mem, exports, n, &lk)`: zeroes the regions,
   copies the sections, checks every import is exported, applies the
   relocations against the run addresses, then finds and checks the
   `c2o_module` descriptor (magic, API version, name, `init`/`exit` inside
   the module's code). `lk` says where the descriptor is and gives `init`
   and `exit`.
4. Part 2: map text R-X, rodata R, data RW; clean the D-cache to the PoU
   and invalidate the I-cache (the HVF lesson); call `init`.

Error codes are in `module.h` (`MOD_E*`) and `c2pack.h` (`C2PACK_E*`).

## Making packs: `tools/mkpack.py`
```sh
python3 tools/mkpack.py keygen keys/dev.key           # mode 600, never overwrites
python3 tools/mkpack.py pubkey --c keys/dev.key       # a keyring line for the kernel
python3 tools/mkpack.py build --key keys/dev.key --name windows-support \
    --version 1.0.0 --serial 7 --module mod.o --api 1 \
    --lib build/libc2win.so:lib/libc2win.so --exec build/winver:bin/winver \
    --dep x86-translator:3 -o windows-support-1.0.0-arm64.c2pack
python3 tools/mkpack.py show pack.c2pack --pub <public key hex>
python3 tools/mkpack.py sign-index --key keys/release.key packs.json   # writes packs.json.sig
```
`--openssl` signs with `openssl pkeyutl` instead of the Python code (same
bytes: Ed25519 is deterministic). A key file anyone else can read is
refused. `keys/` and `*.key` are in `.gitignore`.

## Tests (`tools/box.sh -f mk/k7.mk test-k7`, about a minute on the box)
- `test_sha512`: hashlib's digests for every length 0-299 and up to 1 MiB,
  whole and in random pieces; FIPS "abc".
- `test_ed25519`: RFC 8032 TEST 1, 2, 3 and SHA(abc) (2, 3 and SHA(abc)
  also re-made with OpenSSL on the box); every bit of signature, key and
  message flipped; S + L; refused keys (identity, order 2, `x = 0` with the
  sign bit, `y >= p`, off the curve); 120 OpenSSL signatures (and the same 120
  with another message); edge cases from the Python Ed25519: mixed-order A
  and R accepted (cofactored), all 8 small-order points as A and as R
  refused, non-canonical R, S = L, S with the top bit, another key.
- `test_field`: the field arithmetic inside `ed25519.c` (included, so its
  static functions are reachable) against Python's big integers: multiply,
  square, add, subtract, invert, canonical encoding, inputs at or above p.
- `test_c2pack`: 65 packs signed by `mkpack.py`, good and broken
  behind a valid signature, each with its expected code; the contents of a
  good pack; payload, padding and gap damage; keyrings (none, other, both,
  duplicated); unsigned and re-keyed blocks; every bit of the signed region;
  truncation at every length and one byte too many; the index signature
  (and its domain); 300,000 mutated packs under ASan/UBSan, of which only
  unchanged copies may be accepted.
- `test_module`: hand-built objects: layout, copying, `.bss`, the
  descriptor, all 28 relocations with their encodings and both range
  edges, veneers (and their addend), refusals (W+X, TLS, constructors,
  alignment, size, COMMON, unknown import, bad symbols, relocations out of
  their section, REL, wrong table links, every descriptor rule, header
  fields, every truncation); 300,000 mutated hand-built objects and
  300,000 mutated clang-built ones under ASan/UBSan.
- `lld_oracle.py`: `tests/host/k7/mods/sample.c` (kernel calls, jump
  tables, function-pointer tables, strings, `.bss`, a personality) built
  six ways (`-O2`, `-O0`, `-Os`, function/data sections, `-mcmodel=large`,
  `-O1 -g`), linked by our loader and by `ld.lld -O0` at the same addresses:
  every region byte-identical, `init`/`exit` equal to lld's symbols.
- `test_mkpack.py`: the command line end to end.
- `kcheck.py`: the five objects built with the kernel's flags call nothing
  but `mem*`/`strcmp` and each other.

## Traps
- **ADR/ADRP immediates:** mask each part to its width before shifting. A
  negative offset's sign bits otherwise land in the other field (immlo),
  which the first version did; the negative-edge tests caught it.
- **`ld.lld` merges strings** in `SHF_MERGE` sections (and moves them) at
  its default `-O1`; the oracle links with `-O0` so the comparison is like
  for like. Our loader copies such sections as they are, which is correct.
- **lld linker scripts:** inside an output section `.` is an absolute
  address, and file patterns match the path as given (`*(...)` is safer).
- **LeakSanitizer exits before stdout is flushed:** a host tool that leaks
  prints nothing and fails; free everything.
- **Read only the field a relocation writes.** The first version read the
  32-bit instruction word for every relocation, so a 2-byte one in the last
  two bytes of a region read past it (the Sonnet review found it, ASan
  confirmed it; a data abort in the kernel if the region ends a page).
- **One veneer per import, one target per veneer:** two far calls to the
  same import with different addends would share a slot; the second is
  now refused instead of silently redirecting the first.
- **Mutation-check survivors** and why: see `docs/state.md`.
