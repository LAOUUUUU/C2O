# The mac pack: Mach-O and the Darwin personality (Mac track M1)

M1 is the first step of the Mac track ([plan](../../research/mac-track/RESEARCH.md),
recommendation 10). A signed support pack, `mac`, carries a kernel module
that teaches the kernel one new binary format (Mach-O) and one new
personality (Darwin: `svc #0x80`, call number in x16). With it installed
through the hub, a static arm64 Mach-O program that makes raw Darwin system
calls runs on C2O. See [decision 008](../decisions/008-mach-o-and-darwin-personality.md)
for the choices.

M1 is **scaffolding**: nothing real ships static (macOS itself refuses to
run a static arm64 program), so M1 proves the parser, the gate and the call
table and the pack plumbing. Ordinary programs (`LC_MAIN`, dyld,
libSystem) are refused cleanly ("needs dyld") until M2.

## Files
| File | What |
|---|---|
| `packs/mac/macho.c`, `macho.h` | The Mach-O parser: `macho_probe`, `macho_load` (to an `exec_image`), `macho_strerror`. Pure: no kernel calls. |
| `packs/mac/darwin_sys.c`, `darwin_sys.h` | The Darwin call layer: x16 decoding, indirect calls, the carry-flag return, errno translation. Pure: the calls come in through `struct darwin_ops`. |
| `packs/mac/darwin.c` | The kernel module (`mac`): registers the `mach-o` format and the `darwin` personality, runs write/getpid on the native kernel, kills on unknown calls. |
| `mk/mac.mk` | Host tests, the module (three objects linked with `ld.lld -r`), the native helpers, the signed pack, `test-mac-boot`. |
| `tests/host/test_macho.c` | Parser tests and the 300,000-input fuzzer. |
| `tests/host/test_macho_darwin.c` | Call-layer tests and 200,000 random frames. |
| `tests/fixtures/mac/` | Committed Mach-O fixtures and their sources. |
| `tests/boot/cases.d/mac.sh` | The boot cases. |
| `tools/mac/mkfixtures.sh` | Rebuilds the fixtures (on a Mac; Apple's `ld` writes static files). |
| `tools/mac/macho_oracle.py` | Compares the parser with `llvm-objdump` (and `otool` when llvm prints no thread state). |
| `tools/mac/boot.sh` | Runs the boot cases (`HVF=1` under Apple's hypervisor). |
| `tools/mac/mutate.py` | Mutation checks, in a scratch copy only. |

## What the parser accepts
A static arm64 `MH_EXECUTE`, thin or the one arm64 slice of a fat file:
- **Fat files** (32- or 64-bit tables, big-endian): 1-16 slices, the table
  and every slice inside the file, each slice aligned as its entry says
  (at most 2^15; the arm64 slice on 16 KiB), no slice on the table or on another slice, every slice's
  own header agreeing with its entry (magic, CPU type, subtype). Exactly
  one arm64 (ALL or V8) slice is used; none: arm64e-only says "needs
  pointer authentication", x86-64-only "needs the x86-64 translator".
- **Header:** arm64, subtype ALL or V8 (capability bits ignored),
  `MH_EXECUTE`, the load commands inside the file, each `cmdsize` a
  multiple of 8, the sizes adding up to `sizeofcmds` exactly. No `MH_PIE`
  (nothing would relocate it).
- **Commands:** `LC_SEGMENT_64` (size matching its sections), exactly one
  `LC_UNIXTHREAD` (`ARM_THREAD_STATE64`, 68 words; only `pc` is used).
  Refused: `LC_MAIN`, `LC_LOAD_DYLINKER`, libraries, dyld info and chained
  fixups ("needs dyld"), both entry kinds, `LC_THREAD`, unknown commands
  marked `LC_REQ_DYLD`, obsolete commands and a 32-bit `LC_SEGMENT`,
  `LC_ID_DYLIB`/`LC_ID_DYLINKER`, a platform other than macOS (or two
  platform commands), a non-zero `cryptid`, a second copy of any command
  allowed once. Other unknown commands are skipped.
- **Segments** (every one with a size; empty ones are ignored): file bytes inside the slice and not more than the segment,
  vmaddr/vmsize/fileoff 16 KiB aligned, inside `[USER_MIN, USER_IMAGE_TOP)`,
  no wrap, no overlaps, `initprot` within `maxprot`, never W+X, no
  `SG_PROTECTED_VERSION_1`, at most 8 mapped and 256 MiB in all, unique
  names. A segment with no access and no file bytes (`__PAGEZERO`) is a
  reservation: never mapped, may start at 0. `__TEXT` starts at file offset
  0 and holds the header and commands. The entry is a 4-byte-aligned
  address in an executable segment.
- **Code signature:** only its place is checked (inside `__LINKEDIT`'s
  bytes); its contents are never read.
- Sections, the symbol table and other command contents are not read by
  the kernel (they are dyld's and the tools' business).

The image keeps the mapped segments in load-command order, offsets counted from the
start of the file (so fat slices work), and names the personality `darwin`.

## The Darwin calls (M1)
| x16 (low 32 bits, signed) | What happens |
|---|---|
| 1 `exit`, 4 `write`, 20 `getpid` (low 16 bits) | Run on the native kernel. |
| 0 | Indirect: the number is x0's low 16 bits, arguments from x1. |
| any other BSD number | The process is killed: `c2o: darwin: process N killed: no Darwin system call ...`, status -130 (`C2O_STATUS_BADSYS`, requested from k8). |
| 0x80000000 (platform call) | Killed in M1 (thread pointer calls arrive in M2). |
| negative (Mach trap) | x0 = 4 (`KERN_INVALID_ARGUMENT`), nothing else changes. |

Results: success clears the carry flag, x0 = value, x1 = 0; failure sets
the carry flag with a positive Darwin errno in x0 and x1 = 0. Every other
register comes back unchanged. `write` takes the fd as a 32-bit int and
refuses lengths over `INT_MAX`. Calls run on a frame of their own through
`syscall_native_dispatch`, so x8 and the rest stay the program's. The gate
check is the kernel's: a Darwin program using `svc #0xC2` and a native one
using `svc #0x80` are both killed.

## The pack
`build/packs/mac.c2pack` (`make mac-pack`), signed with the build's key:
the module, the twelve fixtures under `test/` and two native helpers
(`natgate`, `macbusy`), 15 files, about 400 KiB. `hub install` loads the
module; `hub remove mac` is refused while any process holds the Darwin
personality (until it is reaped). With `C2O_MAC_PACK=1` the development
initfs carries it as `/share/packs/mac.c2pack`; it is off by default until
the `el1` boot case stops pinning the initfs entry count (asked of k8).

## Tests
- `make test-mac`: `test_macho` (the fixtures, every refusal made by
  editing a good file or by a small writer, every truncation of four good
  files, the reason strings, then 300,000 mutated files under ASan/UBSan
  whose accepted images are re-checked by separate code against the rules)
  and `test_macho_darwin` (the cases macOS showed, the errno table, 200,000
  random frames against the convention). About 2 seconds.
- `tools/mac/macho_oracle.py`: every accepted fixture and 600 accepted
  mutants (more with `--accepted`) compared with `llvm-objdump --macho`;
  complaints about parts the kernel never reads (symbol and string tables,
  sections) are counted, not failures. Found: obsolete commands were
  skipped instead of refused.
- `make test-mac-boot`: builds an image with the pack in its initfs (in
  `build/mac-tree`, a tree of links, since the kernel embeds
  `build/initfs.img` by that path) and runs 10 cases through the shell over
  the serial line: `mac-hello`, `mac-errors` (+ `-el2`, `-max`),
  `mac-faults`, `mac-unknown`, `mac-gate`, `mac-fat`, `mac-refused`,
  `mac-unload-refused`. Every case also fails on `FAIL`, `PANIC`,
  `EXCEPTION` or K7's "exit left ... registrations" (the module forgot to
  unregister).
  `HVF=1 sh tools/mac/boot.sh IMG` runs them under Apple's hypervisor.
- `tools/mac/mutate.py SCRATCH`: 67 mutants (parser, call layer, module);
  it refuses a live checkout.

## Fixtures
Our own sources in `tests/fixtures/mac/src`, built by
`tools/mac/mkfixtures.sh` on a Mac with Apple's `ld -static` (ld64.lld
ignores `-static`) and committed with their sources. No Apple code is in
them; `lcmain.macho` only names libSystem. Static arm64 programs can't run
on macOS, so their expected output is written by hand; the call convention
they check (`errors.S`) was measured on macOS 27.2 with a dynamic probe.

## Known limits (M1)
- The start state is C2O's: x0 = argc, x1 = argv, sp at argv[]. XNU's
  static `_start` finds argc at [sp], then argv, envp and `apple[]`; M2's
  stack builder must lay that out (the fixtures read only x0).
- Untested on a boot: the platform-call kill (host tests only), x29/x30/sp
  kept across a call, carry after a Mach trap.
- Make doesn't notice a flipped `C2O_MAC_PACK` in one build folder (remove
  `build/initfs.img`); `test-mac-boot` builds in `build/mac-tree`.
- Static programs only; no dyld, no `mmap`, no thread pointer.
- Mach traps all answer `KERN_INVALID_ARGUMENT`; the platform call kills.
- The carry flag is written into the saved SPSR by the module itself and
  the kill status is the proposed -130, until k8's result hook and
  `C2O_STATUS_BADSYS` exist (STATUS.md Requests).
- The shell prints a BADSYS kill as `exited with -130` until it knows the
  status.
- The boot cases can't check that every page comes back (installed pack
  files stay in the RAM file system, and the module window's tables stay).
