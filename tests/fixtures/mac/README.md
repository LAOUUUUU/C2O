# tests/fixtures/mac/

Mach-O fixtures for the Mac track (M1), built from our own sources in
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
| `lcmain.macho` | `src/lcmain.c` | An ordinary dynamic program: refused ("needs dyld") until M2. |

`src/natgate.c` and `src/macbusy.c` are native C2O programs (built by
`mk/mac.mk`) for the gate and unload boot cases. `src/darwin.inc` holds the
assembly helpers.
