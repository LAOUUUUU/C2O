# The mac pack: Mach-O and the Darwin personality (Mac track M1, M2)

M1 is the first step of the Mac track ([plan](../../research/mac-track/RESEARCH.md),
recommendation 10). A signed support pack, `mac`, carries a kernel module
that teaches the kernel one new binary format (Mach-O) and one new
personality (Darwin: `svc #0x80`, call number in x16). With it installed
through the hub, a static arm64 Mach-O program that makes raw Darwin system
calls runs on C2O. See [decision 012](../decisions/012-mach-o-and-darwin-personality.md)
for the choices.

M1 was **scaffolding**: nothing real ships static (macOS itself refuses to
run a static arm64 program), so M1 proved the parser, the gate and the call
table and the pack plumbing. **M2** adds what ordinary programs need from
the kernel: a dynamic program is mapped at a slide with our dyld as its
interpreter, gets XNU's start-up stack, and the M2 Darwin calls. dyld and
libSystem themselves are in [mac-dyld.md](mac-dyld.md) ([decision 019](../decisions/019-dyld-and-libsystem-v0.md)).

## Files
| File | What |
|---|---|
| `packs/mac/macho.c`, `macho.h` | The Mach-O parser: `macho_probe`, `macho_load` (to an `exec_image`), `macho_strerror`. Pure: no kernel calls. |
| `packs/mac/darwin_sys.c`, `darwin_sys.h` | The Darwin call layer: x16 decoding, indirect calls, errno translation (`darwin_errno`), and `darwin_result`, the carry convention in plain code for the host tests. Pure: the calls and the result come in through `struct darwin_ops`. |
| `packs/mac/darwin.c` | The kernel module (`mac`, module API 2): asks for the service table (`services.h`) in init, registers the `mach-o` format and the `darwin` personality (with `pers_ops`: `PERS_RET_CARRY`, `map_error = darwin_errno`, M2's `exec_setup` and `build_stack`), runs calls through `svc_native` and K8b's `vm_*`, reports results through `svc_result`, kills with `proc_kill(C2O_STATUS_BADSYS)`. |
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
Three kinds of file, thin or the one arm64 slice of a fat file:
- **a static program** (M1): `LC_UNIXTHREAD`, no dyld commands, not PIE;
  fixed placement, the personality's stack;
- **a dynamic program** (M2): `MH_EXECUTE`, `MH_PIE`, `LC_MAIN`,
  `LC_LOAD_DYLINKER` naming exactly `/usr/lib/dyld` (any other name is
  refused), libraries and fixups allowed (dyld's business): `IMG_RELOC` in
  16 KiB steps at `MACHO_MAIN_SLIDE` (64 MiB), entry = `__TEXT` +
  `LC_MAIN`'s offset (inside `__TEXT`), stack 8 MiB or `LC_MAIN`'s size
  if bigger, rounded to 16 KiB (at most 256 MiB);
- **our dyld** (M2): `MH_DYLINKER`, `MH_PIE`, `LC_ID_DYLINKER`, an entry
  (`LC_MAIN` or `LC_UNIXTHREAD`), no libraries and no `LC_LOAD_DYLINKER`:
  `IMG_RELOC`, slide 0 (the personality picks where it goes).

The common rules:
- **Fat files** (32- or 64-bit tables, big-endian): 1-16 slices, the table
  and every slice inside the file, each slice aligned as its entry says
  (at most 2^15; the arm64 slice on 16 KiB), no slice on the table or on another slice, every slice's
  own header agreeing with its entry (magic, CPU type, subtype). Exactly
  one arm64 (ALL or V8) slice is used; none: arm64e-only says "needs
  pointer authentication", x86-64-only "needs the x86-64 translator".
- **Header:** arm64, subtype ALL or V8 (capability bits ignored),
  `MH_EXECUTE` or `MH_DYLINKER`, the load commands inside the file, each
  `cmdsize` a multiple of 8, the sizes adding up to `sizeofcmds` exactly.
- **Commands:** `LC_SEGMENT_64` (size matching its sections),
  `LC_UNIXTHREAD` (`ARM_THREAD_STATE64`, 68 words; only `pc` is used),
  `LC_MAIN`, `LC_LOAD_DYLINKER`, `LC_ID_DYLINKER`, libraries and dyld info
  as the kinds above allow. Refused: libraries, fixups or `LC_MAIN` without
  `LC_LOAD_DYLINKER` ("needs dyld"), both entry kinds, `LC_THREAD`, unknown
  commands marked `LC_REQ_DYLD`, obsolete commands and a 32-bit
  `LC_SEGMENT`, `LC_ID_DYLIB`, `LC_ID_DYLINKER` in a program, a platform
  other than macOS (or two platform commands), a non-zero `cryptid`, a
  second copy of any command allowed once. Other unknown commands are
  skipped.
- **Segments** (every one with a size; empty ones are ignored): file bytes inside the slice and not more than the segment,
  vmaddr and fileoff 16 KiB aligned (a vmsize ending inside a page is
  rounded up: the segment owns the page; ld64.lld writes such a
  `__LINKEDIT`), inside `[USER_MIN, USER_IMAGE_TOP)`,
  no wrap, no overlaps, `initprot` within `maxprot`, never W+X, no
  `SG_PROTECTED_VERSION_1`, at most 16 segment commands and 256 MiB mapped
  in all, unique names. A segment with no access and no file bytes
  (`__PAGEZERO`) is a reservation (`SEG_RESERVE`): never mapped, nothing
  ever mapped there later, may start at 0. `__TEXT` starts at file offset
  0 and holds the header and commands, and no other segment maps file
  offset 0 (the header is unambiguous). The entry is a 4-byte-aligned
  address in an executable segment.
- **Code signature:** only its place is checked (inside `__LINKEDIT`'s
  bytes); its contents are never read.
- Sections, the symbol table and other command contents are not read by
  the kernel (they are dyld's and the tools' business).

The image keeps the segments in load-command order (reservations
included), offsets counted from the start of the file (so fat slices work),
`maxprot` as each segment's `maxflags` (the most `mprotect` may grant),
and names the personality `darwin`. The kernel
checks every image again (`exec_image_check`); the host tests run that same
check on every image the parser accepts.

## Starting a dynamic program (M2)
- `exec_setup`: a relocatable main image is a dynamic program (the parser
  lets nothing else move). Its header is read back from its mapped
  `__TEXT`: an `MH_DYLINKER` is refused ("is dyld, not a program").
  `exec_load_image("/packs/mac/usr/lib/dyld", hint)` maps our dyld, with
  the hint one of 16 places 16 MiB apart from 0x6000_0000_0000 (an atomic
  counter: a new place for each program); the interpreter must be an
  `MH_DYLINKER`. The thread starts at dyld's entry.
- `build_stack`: the strings (arguments, environment,
  `executable_path=<path as exec'd>`) at the top, then XNU's vector:
  `sp` → [the program's `mach_header`, dynamic only], `argc`, `argv[]`, 0,
  `envp[]`, 0, `apple[]`, 0. Every register is 0 for dyld; a static
  program also gets x0 = argc, x1 = argv, x2 = envp (M1's fixtures read x0).
- TPIDRRO_EL0 is the process's own value (0 at exec), set by the platform
  call.

## The Darwin calls (M1, M2)
| x16 (low 32 bits, signed) | What happens |
|---|---|
| 1 `exit`, 4 `write`, 20 `getpid` (low 16 bits) | Run on the native kernel. |
| M2: 3 `read`, 5 `open`, 6 `close`, 199 `lseek`, 153 `pread` | Native file calls. Darwin open flags translated (accmode, `O_CREAT`, `O_EXCL`, `O_TRUNC`, `O_APPEND`; `O_NOFOLLOW` kept; `O_CLOEXEC`/`O_NONBLOCK` ignored); the path's length found in user memory (< 256 bytes). read/write loop over `C2O_IO_MAX` chunks; `pread` seeks there and back (one thread). |
| M2: 197 `mmap`, 73 `munmap`, 74 `mprotect` | K8b's `vm_map`/`vm_unmap`/`vm_protect`. 16 KiB pages for Darwin: lengths round up, fixed addresses and ranges must be 16 KiB aligned; `mmap` of length 0 maps nothing and returns 0 (as XNU, measured; libSystem's C function says EINVAL like macOS's). Anonymous (the fd's VM tag ignored) or private file mappings (4 KiB-aligned offset); `MAP_JIT` and shared writable file mappings are `ENOTSUP`. |
| M2: 339 `fstat64` | The native stat, written as Darwin's 144-byte `struct stat` (mode, nlink, ino, size, blocks, blksize 4096). |
| M2: 274 `sysctlbyname(name, namelen, old, oldlenp, new, newlen)` | Read-only; `hw.pagesize` (64-bit 16384) only. Unknown names `ENOENT`, setting `EROFS`; as XNU (measured): a 4-byte buffer takes a 64-bit value that fits, any other short buffer is `ENOMEM` with `*oldlenp` = 0. |
| M2: 327 `issetugid`, 500 `getentropy` | 0; up to 256 bytes from the CPU's RNDR only. Without RNDR (most CPUs QEMU and Apple's hypervisor show) `EIO`, said once in the kernel log (the module does not use K10's CSPRNG yet): never guessable bytes. |
| 0 | Indirect: the number is x0's low 16 bits, arguments from x1. |
| any other BSD number | The process is killed: `c2o: darwin: process N killed: no Darwin system call ...`, status `C2O_STATUS_BADSYS` (-130). |
| 0x80000000 (platform call) | M2: x3 = 2 sets TPIDRRO_EL0 to x0, x3 = 3 returns it in x0; no carry convention, other registers kept; any other x3 kills. |
| -3, -89 (Mach traps, M2) | `mach_absolute_time` in nanoseconds (from the counter); `mach_timebase_info(x0)` writes 1/1 (or returns `KERN_INVALID_ADDRESS`). |
| other negative (Mach trap) | x0 = 4 (`KERN_INVALID_ARGUMENT`), nothing else changes. |

Results go out through the kernel's `svc_result` in the personality's
convention (`PERS_RET_CARRY`): success clears the carry flag with x0 =
value; failure sets it with x0 = `darwin_errno(error)`, a positive Darwin
errno. The call layer then sets x1 = 0. Every other register comes back
unchanged (the kernel puts back every SPSR bit but NZCV after a dispatch).
`write` takes the fd as a 32-bit int and refuses lengths over `INT_MAX`;
it runs through `svc_native` on a frame of its own, so x8 and the rest
stay the program's. `exit` passes the whole 32-bit value (`proc_exit`; the
status is its low 8 bits). The gate check is the kernel's: a Darwin program
using `svc #0xC2` and a native one using `svc #0x80` are both killed.

## The pack
`build/packs/mac.c2pack` (`make mac-pack`), version 0.2 (serial 2), signed
with the build's key: the module; `usr/lib/dyld`, `usr/lib/libSystem.B.dylib`
and `usr/lib/libSystem.tbd` (M2); the 24 Mach-O fixtures and the SDK-free
`m2-tbdhello` under `test/`; three native helpers (`natgate`, `macbusy`,
`macrun`); 32 files, about 1 MiB. `hub install` loads the
module; `hub remove mac` is refused while any process holds the Darwin
personality (until it is reaped). Development builds carry it in the
initfs as `/share/packs/mac.c2pack` (`INITFS_EXTRA_ARGS`); packs are module
API 2 (`--api 2`).

## Tests
- `make test-mac`: `test_macho` (the fixtures, every refusal made by
  editing a good file or by a small writer, every truncation of four good
  files, the reason strings, then 300,000 mutated files under ASan/UBSan
  whose accepted images are re-checked by separate code against the rules
  and by the kernel's own `exec_image_check`)
  and `test_macho_darwin` (the cases macOS showed, the errno table, 200,000
  random frames against the convention; M2: the platform call, traps -3
  and -89, the new BSD calls direct and indirect, open/mmap/range/prot
  translations, `struct stat`, sysctl, the nanosecond conversion against
  128-bit arithmetic). M2's own host tests (dyld, libSystem) are in
  [mac-dyld.md](mac-dyld.md). About 10 seconds in all.
- `tools/mac/macho_oracle.py`: every accepted fixture and 600 accepted
  mutants (more with `--accepted`) compared with `llvm-objdump --macho`;
  complaints about parts the kernel never reads (symbol and string tables,
  sections) are counted, not failures. Found: obsolete commands were
  skipped instead of refused.
- Boot: `tests/boot/cases.d/mac.sh`, part of `make test-boot` (run.sh
  sources it); `make test-mac-boot` runs only these. Through the shell
  over the serial line: M1's `mac-hello`, `mac-errors` (+ `-el2`, `-max`),
  `mac-faults`, `mac-unknown`, `mac-gate`, `mac-fat`, `mac-refused`,
  `mac-unload-refused`, and M2's `mac-m2-*` cases (listed in
  [mac-dyld.md](mac-dyld.md)). Every case also fails on `FAIL`, `PANIC`,
  `EXCEPTION` or K7's "exit left ... registrations" (the module forgot to
  unregister).
  `HVF=1 sh tools/mac/boot.sh build/c2o.img` runs them under Apple's
  hypervisor.
- `tools/mac/mutate.py SCRATCH` (run it from the checkout, pointing at the
  scratch copy): 164 mutants (M1's parser, call layer and module; M2's
  parser rules, translations, dyld's walker and trie reader, and module,
  dyld and libSystem changes checked on boots), 159 caught, 5 documented
  in the file (3 equivalent, 1 not reachable with our files, 1 is itself
  the check that catches another); it refuses a live checkout and deletes the test
  binaries and module objects before each mutant (make 3.81 compares
  times to the second, so a mutant written in the same second as the last
  build would otherwise run the old binary).

## Fixtures
Our own sources in `tests/fixtures/mac/src`, built by
`tools/mac/mkfixtures.sh` on a Mac with Apple's `ld -static` (ld64.lld
ignores `-static`) and committed with their sources. No Apple code is in
them; `lcmain.macho` only names libSystem. Static arm64 programs can't run
on macOS, so their expected output is written by hand; the call convention
they check (`errors.S`) was measured on macOS 27.2 with a dynamic probe.

## Known limits (M2)
- Untested on a boot: the platform-call kill (host tests only), x29/x30/sp
  kept across a call, carry after a Mach trap.
- The program's slide is fixed (64 MiB) and dyld's cycles through 16
  places: neither is random, and `getentropy` fails (EIO) without RNDR,
  because the module does not use K10's CSPRNG yet.
- `pread` is seek, read, seek back: fine with one thread, not with K9's
  threads (needs a native positioned read).
- No Darwin path overlay (the kernel has overlays since K10; the pack sets
  none up yet); `O_CLOEXEC` is ignored.
- The shell prints a BADSYS kill as `exited with -130`.
- The boot cases can't check that every page comes back (installed pack
  files stay in the RAM file system, and the module window's tables stay).
