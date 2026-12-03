# tests/fixtures/mac/

Mach-O fixtures for the Mac track (M1, M2), built from our own sources in
[src/](src/) by [tools/mac/mkfixtures.sh](../../../tools/mac/mkfixtures.sh)
on a Mac (Apple's `ld -static` is the only linker that writes static
`LC_UNIXTHREAD` files) and committed, so the box and Linux never need
Apple's tools. No Apple code is linked into any of them. They go into the
`mac` pack under `test/` and feed the host tests and the oracle.

| File | Built from | What it is for |
|---|---|---|
| `hello.macho` | `src/hello.S` | Static arm64: checks its data and zero-fill, getpid, write; exits 0. |
| `errors.macho` | `src/errors.S` | The Darwin call convention, checks a-i (carry, errno, x16 spellings, indirect calls, kept registers, a Mach trap). |
| `unknown.macho` | `src/unknown.S` | Calls BSD 9999: must be killed. |
| `gate.macho` | `src/gate.S` | Uses the native gate `svc #0xC2`: must be killed. |
| `fault.macho` | `src/fault.S` | By argument count: reads page zero, writes its own `__TEXT`, or exits 7. |
| `intel.macho` | `src/intel.S` | Static x86-64: refused ("x86-64 translator"). |
| `hello-arm64e.macho` | `src/hello.S` | arm64e: refused ("pointer authentication"). |
| `hello-signed.macho` | `hello.macho` | Ad-hoc signed (`codesign -s -`): accepted. |
| `hello-fat.macho`, `hello-fat64.macho` | `intel` + `hello` | Fat files (32- and 64-bit tables): the arm64 slice runs. |
| `intel-arm64e-fat.macho` | `intel` + `hello-arm64e` | Fat with no usable slice: refused (arm64e). |
| `lcmain.macho` | `src/lcmain.c` | An ordinary dynamic program: refused in M1, runs in M2. |
| `m2-hello`, `m2-printf`, `m2-malloc`, `m2-file`, `m2-tables`, `m2-raw`, `m2-badptr`, `m2-args` (`.macho`) | `src/m2/*.c` | M2: ordinary programs built by Xcode clang (macOS 13 target, chained fixups). Their stdout and exit status on macOS are in `expected/` (the oracle); on C2O they must match. `tables` has rebases, an addend bind, the stack guard, fortify calls, ctype macros and a `___chkstk_darwin` frame; `raw` makes its own `svc #0x80` calls; `badptr` checks the calls' error paths with raw calls (bad pointers, descriptors, arguments; macOS hangs on a bad `oldlenp` for sysctlbyname, so that one isn't there); `args` runs with a fixed environment (`macrun` on C2O). |
| `m2-missfn`, `m2-missdata`, `m2-weak`, `m2-needlib`, `m2-old` (`.macho`) | `src/m2/*.c` | M2 refusals: a missing function (stub), a missing data symbol, a missing weak import (NULL), a missing library (`-lz`), a macOS 11 target (opcode tables). Expected lines written by hand in the boot cases. |

`src/natgate.c`, `src/macbusy.c` and `src/macrun.c` (runs a program with
an environment) are native C2O programs (built by `mk/mac.mk`) for the
boot cases. `src/m2/tbdhello.c` is built by `mk/mac.mk` with clang +
ld64.lld against our own `libSystem.tbd` (no SDK), not committed. `src/darwin.inc` holds the
assembly helpers.
